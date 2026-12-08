#include "dsp.hpp"

#include "eq_filter.hpp"
#include "low_pass_filter.hpp"
#include "resampler.hpp"
#include "wav_decoder.hpp"
#include "wav_encoder.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <iostream>
#include <numbers>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace
{

    bool load_wav_file(const std::string &path, WavData &out)
    {
        return WavDecoder::load(path, out);
    }

} // namespace

struct DspEngine::Impl
{
    uint32_t output_sample_rate = 48000;
    std::atomic<bool> running{false};
    std::atomic<bool> playing{false};
    std::atomic<double> position_seconds{0.0};
    std::atomic<double> duration_seconds{0.0};
    std::thread thread;

    WavData source;
    double read_pos = 0.0;
    size_t source_frame_count = 0;
    size_t source_input_position = 0;
    uint32_t resampler_target_rate = 0;
    bool resampler_ready = false;
    Resampler resampler;
    FilterSettings filters{};

    LowPassFilter low_pass_filter;
    bool low_pass_enabled = false;
    AudioFrame hp_prev_in{};
    AudioFrame hp_prev_out{};
    float hp_alpha = 1.0f;

    // Fixed-center peaking EQ bands: bass / mid / treble
    static constexpr double kEqFrequenciesHz[3] = {60.0, 1000.0, 8000.0};
    static constexpr double kEqQ = 1.0;
    EqBand eq_bands[3];
    bool eq_enabled[3] = {false, false, false};

    // Smoothed gain actually applied to samples; chases filters.volume
    // to remove zipper noise on volume changes.
    float applied_volume = 1.0f;

    bool has_pending_block = false;
    bool finish_after_pending = false;
    AudioEvent pending_block{};
    size_t pending_block_frames = 0;

    // Offline export: renders the whole track with current settings without
    // touching the audio queue. Runs on the DSP worker thread; all other
    // commands are ignored while active.
    std::atomic<bool> exporting{false};
    std::atomic<float> export_progress{0.0f};
    std::atomic<DspEngine::ExportResult> export_result{DspEngine::ExportResult::None};
    std::string export_path;
    std::vector<AudioFrame> export_frames;
    size_t expected_export_frames = 0;
    double export_resume_position = 0.0;

    void reset_filter_state()
    {
        low_pass_filter.reset();
        hp_prev_in = {};
        hp_prev_out = {};
        for (auto &band : eq_bands)
        {
            band.reset();
        }
        applied_volume = std::max(0.0f, filters.volume);
    }

    void update_filter_coefficients()
    {
        const float fs = static_cast<float>(output_sample_rate);
        const float two_pi = 2.0f * std::numbers::pi_v<float>;

        low_pass_enabled = false;
        if (filters.low_pass_hz < 20000.0f && fs > 0.0f)
        {
            const float cutoff =
                std::clamp(filters.low_pass_hz, 20.0f, fs * 0.49f);
            low_pass_enabled =
                low_pass_filter.init(fs, static_cast<double>(cutoff));
            if (!low_pass_enabled)
            {
                std::cerr << "DSP: Failed to initialize low-pass filter.\n";
            }
        }
        else
        {
            low_pass_filter.reset();
        }

        // High-pass: alpha = RC / (RC + dt)
        const float hp_fc = std::clamp(filters.high_pass_hz, 1.0f, fs * 0.49f);
        const float hp_w = two_pi * hp_fc / fs;
        hp_alpha = (filters.high_pass_hz <= 20.0f) ? 1.0f : (1.0f / (1.0f + hp_w));

        const float eq_gains[3] = {filters.eq_low_db, filters.eq_mid_db,
                                   filters.eq_high_db};
        for (size_t band = 0; band < 3; ++band)
        {
            eq_enabled[band] =
                fs > 0.0f && eq_gains[band] != 0.0f &&
                eq_bands[band].init(fs, kEqFrequenciesHz[band],
                                    static_cast<double>(eq_gains[band]), kEqQ);
            if (!eq_enabled[band])
            {
                eq_bands[band].reset();
            }
        }
    }

    bool configure_resampler(double position_seconds)
    {
        if (source_frame_count == 0 || source.sample_rate == 0 ||
            output_sample_rate == 0)
        {
            resampler_ready = false;
            return false;
        }

        const double rate =
            std::clamp(static_cast<double>(filters.speed), 0.1, 4.0) *
            std::clamp(static_cast<double>(filters.pitch), 0.1, 4.0);
        const double target_rate = std::clamp(
            static_cast<double>(output_sample_rate) / rate, 1.0,
            static_cast<double>(UINT32_MAX));
        resampler_target_rate = static_cast<uint32_t>(std::round(target_rate));

        if (!resampler.init(source.sample_rate, resampler_target_rate,
                            InterpolationMode::Hermite))
        {
            std::cerr << "DSP: Failed to initialize resampler.\n";
            resampler_ready = false;
            return false;
        }

        const double duration =
            duration_seconds.load(std::memory_order_relaxed);
        const double clamped_position =
            std::clamp(position_seconds, 0.0, duration);
        source_input_position = std::min(
            static_cast<size_t>(clamped_position * source.sample_rate),
            source_frame_count);
        read_pos = static_cast<double>(source_input_position);
        resampler_ready = true;
        return true;
    }

    void process_command(const CommandEvent &cmd)
    {
        // An in-flight export owns the render state end to end; defer
        // everything else until it finishes.
        if (exporting.load(std::memory_order_relaxed))
        {
            return;
        }

        switch (cmd.type)
        {
        case CommandType::LoadOrFilter:
        {
            if (!std::holds_alternative<LoadOrFilterData>(cmd.data))
            {
                break;
            }
            const FilterSettings previous_filters = filters;
            const auto &data = std::get<LoadOrFilterData>(cmd.data);
            if (!std::isfinite(data.filters.volume) ||
                !std::isfinite(data.filters.speed) ||
                !std::isfinite(data.filters.pitch) ||
                !std::isfinite(data.filters.low_pass_hz) ||
                !std::isfinite(data.filters.high_pass_hz) ||
                !std::isfinite(data.filters.eq_low_db) ||
                !std::isfinite(data.filters.eq_mid_db) ||
                !std::isfinite(data.filters.eq_high_db))
            {
                std::cerr << "DSP: Filter settings must be finite values.\n";
                break;
            }
            filters = data.filters;
            update_filter_coefficients();

            if (data.file_path.has_value())
            {
                WavData loaded;
                if (load_wav_file(*data.file_path, loaded))
                {
                    if (loaded.frames.empty() || loaded.sample_rate == 0)
                    {
                        std::cerr << "DSP: WAV file contains no usable audio frames.\n";
                        break;
                    }
                    source = std::move(loaded);
                    source_frame_count = source.frames.size();
                    source.frames.resize(source_frame_count + 2);
                    read_pos = 0.0;
                    has_pending_block = false;
                    finish_after_pending = false;
                    reset_filter_state();

                    const double dur =
                        static_cast<double>(source_frame_count) / source.sample_rate;
                    duration_seconds.store(dur, std::memory_order_relaxed);
                    position_seconds.store(0.0, std::memory_order_relaxed);
                    resampler_ready = configure_resampler(0.0);
                    playing.store(resampler_ready, std::memory_order_relaxed);
                }
            }
            else if (previous_filters.speed != filters.speed ||
                     previous_filters.pitch != filters.pitch)
            {
                const double position =
                    source.sample_rate > 0
                        ? read_pos / static_cast<double>(source.sample_rate)
                        : 0.0;
                resampler_ready = configure_resampler(position);
                // Keep any generated-but-unpushed block: it was produced at a
                // consistent position, so dropping it would skip audio and click.
            }
            else
            {
                // Volume or cutoff change only: nothing to reconfigure, the
                // next generated block picks up the new settings.
            }
            break;
        }
        case CommandType::Play:
            if (source_frame_count > 0 && resampler_ready)
            {
                playing.store(resampler_ready, std::memory_order_relaxed);
            }
            break;
        case CommandType::Pause:
            playing.store(false, std::memory_order_relaxed);
            break;
        case CommandType::Toggle:
            if (source_frame_count > 0 && resampler_ready)
            {
                playing.store(!playing.load(std::memory_order_relaxed), std::memory_order_relaxed);
            }
            break;
        case CommandType::Stop:
            playing.store(false, std::memory_order_relaxed);
            read_pos = 0.0;
            has_pending_block = false;
            finish_after_pending = false;
            reset_filter_state();
            position_seconds.store(0.0, std::memory_order_relaxed);
            if (source_frame_count > 0)
            {
                resampler_ready = configure_resampler(0.0);
            }
            break;
        case CommandType::Seek:
        {
            if (!std::holds_alternative<SeekData>(cmd.data) ||
                source_frame_count == 0)
            {
                break;
            }
            const auto &data = std::get<SeekData>(cmd.data);
            if (!std::isfinite(data.position_seconds))
            {
                std::cerr << "DSP: Seek position must be finite.\n";
                break;
            }
            const double dur = duration_seconds.load(std::memory_order_relaxed);
            const double clamped_sec = std::clamp(data.position_seconds, 0.0, dur);
            if (configure_resampler(clamped_sec))
            {
                has_pending_block = false;
                finish_after_pending = false;
                reset_filter_state();
                position_seconds.store(
                    read_pos / static_cast<double>(source.sample_rate),
                    std::memory_order_relaxed);
            }
            break;
        }
        case CommandType::Export:
        {
            if (!std::holds_alternative<ExportData>(cmd.data) ||
                source_frame_count == 0)
            {
                break;
            }
            const auto &data = std::get<ExportData>(cmd.data);
            if (data.path.empty())
            {
                break;
            }

            playing.store(false, std::memory_order_relaxed);
            export_resume_position =
                source.sample_rate > 0
                    ? read_pos / static_cast<double>(source.sample_rate)
                    : 0.0;
            if (!configure_resampler(0.0))
            {
                playing.store(true, std::memory_order_relaxed);
                break;
            }
            export_path = data.path;
            export_frames.clear();
            const double rate =
                std::clamp(static_cast<double>(filters.speed), 0.1, 4.0) *
                std::clamp(static_cast<double>(filters.pitch), 0.1, 4.0);
            const double duration =
                duration_seconds.load(std::memory_order_relaxed);
            expected_export_frames = static_cast<size_t>(
                duration * output_sample_rate / rate);
            export_frames.reserve(expected_export_frames +
                                  AUDIO_BLOCK_FRAMES);
            reset_filter_state();
            export_progress.store(0.0f, std::memory_order_relaxed);
            export_result.store(DspEngine::ExportResult::None,
                                std::memory_order_relaxed);
            exporting.store(true, std::memory_order_release);
            break;
        }
        }
    }

    void generate_next_block()
    {
        pending_block = AudioEvent{};
        finish_after_pending = false;

        if (!resampler_ready || source_frame_count == 0)
        {
            playing.store(false, std::memory_order_relaxed);
            has_pending_block = true;
            pending_block_frames = 0;
            return;
        }

        const double step = static_cast<double>(source.sample_rate) /
                            static_cast<double>(resampler_target_rate);
        const float target_volume = std::max(0.0f, filters.volume);
        size_t output_position = 0;
        bool made_progress = false;

        while (output_position < AUDIO_BLOCK_FRAMES)
        {
            if (read_pos >= static_cast<double>(source_frame_count))
            {
                // Preserve the main engine's end-of-track reset and queue the final block.
                read_pos = 0.0;
                configure_resampler(0.0);
                reset_filter_state();
                finish_after_pending = true;
                break;
            }

            const size_t remaining_output = AUDIO_BLOCK_FRAMES - output_position;
            const double frames_until_end =
                std::ceil((static_cast<double>(source_frame_count) - read_pos) / step);
            const size_t output_capacity = std::min(
                remaining_output,
                static_cast<size_t>(std::max(1.0, frames_until_end)));

            const AudioFrame *input =
                source_input_position < source.frames.size()
                    ? source.frames.data() + source_input_position
                    : nullptr;
            const size_t input_frames =
                source.frames.size() - source_input_position;
            size_t input_consumed = 0;
            size_t output_produced = 0;
            if (!resampler.process(
                    input, input_frames, input_consumed,
                    pending_block.frames.data() + output_position,
                    output_capacity, output_produced))
            {
                std::cerr << "DSP: Resampler failed while generating audio.\n";
                playing.store(false, std::memory_order_relaxed);
                break;
            }

            source_input_position += input_consumed;
            made_progress = made_progress || input_consumed > 0 || output_produced > 0;

            for (size_t i = 0; i < output_produced; ++i)
            {
                AudioFrame &frame = pending_block.frames[output_position + i];
                float left = frame.left;
                float right = frame.right;

                if (low_pass_enabled)
                {
                    low_pass_filter.process(left, right);
                }

                // One-pole IIR high-pass: y[n] = a * (y[n-1] + x[n] - x[n-1])
                if (hp_alpha < 1.0f)
                {
                    const float hp_l =
                        hp_alpha * (hp_prev_out.left + left - hp_prev_in.left);
                    const float hp_r =
                        hp_alpha * (hp_prev_out.right + right - hp_prev_in.right);
                    hp_prev_in = AudioFrame{left, right};
                    hp_prev_out = AudioFrame{hp_l, hp_r};
                    left = hp_l;
                    right = hp_r;
                }

                for (size_t band = 0; band < 3; ++band)
                {
                    if (eq_enabled[band])
                    {
                        eq_bands[band].process(left, right);
                    }
                }

                // ~3 ms one-pole gain ramp at 48 kHz removes zipper noise.
                applied_volume += (target_volume - applied_volume) * 0.007f;

                frame = AudioFrame{left * applied_volume,
                                   right * applied_volume};
                read_pos += step;
            }
            output_position += output_produced;

            if (input_consumed == 0 && output_produced == 0)
            {
                break;
            }
        }

        if (!made_progress && playing.load(std::memory_order_relaxed) &&
            !finish_after_pending)
        {
            std::cerr << "DSP: Resampler made no progress.\n";
            playing.store(false, std::memory_order_relaxed);
        }

        const double pos_sec = source.sample_rate > 0
                                   ? read_pos / static_cast<double>(source.sample_rate)
                                   : 0.0;
        position_seconds.store(pos_sec, std::memory_order_relaxed);
        pending_block_frames = output_position;
        has_pending_block = true;
    }
};

DspEngine::DspEngine() : impl_(std::make_unique<Impl>()) {}

DspEngine::~DspEngine()
{
    stop();
}

void DspEngine::start(rigtorp::SPSCQueue<CommandEvent> &cmd_in_queue,
                      rigtorp::SPSCQueue<AudioEvent> &audio_out_queue,
                      uint32_t output_sample_rate)
{
    if (impl_->running.load(std::memory_order_relaxed))
    {
        return;
    }

    impl_->output_sample_rate = output_sample_rate;
    impl_->update_filter_coefficients();
    impl_->running.store(true, std::memory_order_release);

    impl_->thread = std::thread([this, &cmd_in_queue, &audio_out_queue]()
                                {
        while (impl_->running.load(std::memory_order_relaxed)) {
            // 1. Drain all pending UI commands first
            CommandEvent cmd;
            while (cmd_in_queue.try_pop(cmd)) {
                impl_->process_command(cmd);
            }

            // 2. Offline export: render blocks as fast as the CPU allows
            if (impl_->exporting.load(std::memory_order_relaxed)) {
                if (!impl_->has_pending_block) {
                    impl_->generate_next_block();
                }
                impl_->export_frames.insert(
                    impl_->export_frames.end(),
                    impl_->pending_block.frames.begin(),
                    impl_->pending_block.frames.begin() +
                        static_cast<long>(impl_->pending_block_frames));
                impl_->has_pending_block = false;

                if (impl_->expected_export_frames > 0) {
                    const float progress = std::min(
                        1.0f,
                        static_cast<float>(impl_->export_frames.size()) /
                            static_cast<float>(impl_->expected_export_frames));
                    impl_->export_progress.store(progress,
                                                 std::memory_order_relaxed);
                }

                // Zero-frame block without end-of-track: resampler stalled.
                const bool stalled = impl_->pending_block_frames == 0 &&
                                     !impl_->finish_after_pending;
                if (impl_->finish_after_pending || stalled) {
                    impl_->finish_after_pending = false;
                    const bool ok = !stalled && WavEncoder::write(
                        impl_->export_path, impl_->output_sample_rate,
                        impl_->export_frames);
                    if (!ok) {
                        std::cerr << "DSP: Failed to write exported WAV.\n";
                    }

                    // Restore playback state at the position we left off
                    impl_->configure_resampler(impl_->export_resume_position);
                    impl_->reset_filter_state();
                    impl_->position_seconds.store(
                        impl_->export_resume_position,
                        std::memory_order_relaxed);
                    impl_->export_frames.clear();
                    impl_->export_frames.shrink_to_fit();
                    impl_->export_result.store(
                        ok ? DspEngine::ExportResult::Success
                           : DspEngine::ExportResult::Failed,
                        std::memory_order_relaxed);
                    impl_->exporting.store(false, std::memory_order_release);
                }
                continue;
            }

            // 3. Produce and push audio blocks if playing
            if (impl_->playing.load(std::memory_order_relaxed)) {
                if (!impl_->has_pending_block) {
                    impl_->generate_next_block();
                }

                if (audio_out_queue.try_push(impl_->pending_block)) {
                    impl_->has_pending_block = false;
                    if (impl_->finish_after_pending) {
                        impl_->finish_after_pending = false;
                        impl_->playing.store(false, std::memory_order_relaxed);
                    }
                } else {
                    // Output queue is full; yield briefly without losing responsiveness
                    std::this_thread::sleep_for(std::chrono::milliseconds(1));
                }
            } else {
                std::this_thread::sleep_for(std::chrono::milliseconds(5));
            }
        } });
}

void DspEngine::stop()
{
    if (impl_->running.load(std::memory_order_relaxed))
    {
        impl_->running.store(false, std::memory_order_release);
        if (impl_->thread.joinable())
        {
            impl_->thread.join();
        }
    }
}

bool DspEngine::is_playing() const
{
    return impl_ && impl_->playing.load(std::memory_order_relaxed);
}

double DspEngine::get_position_seconds() const
{
    return impl_ ? impl_->position_seconds.load(std::memory_order_relaxed) : 0.0;
}

double DspEngine::get_duration_seconds() const
{
    return impl_ ? impl_->duration_seconds.load(std::memory_order_relaxed) : 0.0;
}

bool DspEngine::is_exporting() const
{
    return impl_ && impl_->exporting.load(std::memory_order_relaxed);
}

float DspEngine::get_export_progress() const
{
    return impl_ ? impl_->export_progress.load(std::memory_order_relaxed) : 0.0f;
}

DspEngine::ExportResult DspEngine::get_export_result() const
{
    return impl_ ? impl_->export_result.load(std::memory_order_relaxed)
                 : DspEngine::ExportResult::None;
}
