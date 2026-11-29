#include "dsp.hpp"

#define DR_WAV_IMPLEMENTATION
#include "dr_wav.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <iostream>
#include <numbers>
#include <string>
#include <thread>
#include <vector>

namespace {

struct WavData {
    uint32_t sample_rate = 48000;
    std::vector<AudioFrame> frames;
};

bool load_wav_file(const std::string& path, WavData& out) {
    unsigned int channels = 0;
    unsigned int sample_rate = 0;
    drwav_uint64 total_frames = 0;

    float* raw = drwav_open_file_and_read_pcm_frames_f32(
        path.c_str(), &channels, &sample_rate, &total_frames, nullptr);
    if (!raw || channels == 0 || sample_rate == 0 || total_frames == 0) {
        std::cerr << "DSP: Failed to load WAV file: " << path << '\n';
        if (raw) {
            drwav_free(raw, nullptr);
        }
        return false;
    }

    out.sample_rate = sample_rate;
    out.frames.resize(static_cast<size_t>(total_frames));

    for (drwav_uint64 i = 0; i < total_frames; ++i) {
        const float left = raw[i * channels];
        const float right = (channels >= 2) ? raw[i * channels + 1] : left;
        out.frames[static_cast<size_t>(i)] = AudioFrame{left, right};
    }

    drwav_free(raw, nullptr);
    return true;
}

} // namespace

struct DspEngine::Impl {
    uint32_t output_sample_rate = 48000;
    std::atomic<bool> running{false};
    std::atomic<bool> playing{false};
    std::atomic<double> position_seconds{0.0};
    std::atomic<double> duration_seconds{0.0};
    std::thread thread;

    WavData source;
    double read_pos = 0.0;
    FilterSettings filters{};

    // One-pole IIR filter states (Left & Right)
    AudioFrame lp_prev{};
    AudioFrame hp_prev_in{};
    AudioFrame hp_prev_out{};
    float lp_alpha = 1.0f;
    float hp_alpha = 1.0f;

    bool has_pending_block = false;
    AudioEvent pending_block{};

    void reset_filter_state() {
        lp_prev = {};
        hp_prev_in = {};
        hp_prev_out = {};
    }

    void update_filter_coefficients() {
        const float fs = static_cast<float>(output_sample_rate);
        const float two_pi = 2.0f * std::numbers::pi_v<float>;

        // Low-pass: alpha = dt / (RC + dt)
        const float lp_fc = std::clamp(filters.low_pass_hz, 20.0f, fs * 0.49f);
        const float lp_w = two_pi * lp_fc / fs;
        lp_alpha = (filters.low_pass_hz >= 20000.0f) ? 1.0f : (lp_w / (1.0f + lp_w));

        // High-pass: alpha = RC / (RC + dt)
        const float hp_fc = std::clamp(filters.high_pass_hz, 1.0f, fs * 0.49f);
        const float hp_w = two_pi * hp_fc / fs;
        hp_alpha = (filters.high_pass_hz <= 20.0f) ? 1.0f : (1.0f / (1.0f + hp_w));
    }

    void process_command(const CommandEvent& cmd) {
        switch (cmd.type) {
            case CommandType::LoadOrFilter: {
                if (!std::holds_alternative<LoadOrFilterData>(cmd.data)) {
                    break;
                }
                const auto& data = std::get<LoadOrFilterData>(cmd.data);
                filters = data.filters;
                update_filter_coefficients();

                if (data.file_path.has_value()) {
                    WavData loaded;
                    if (load_wav_file(*data.file_path, loaded)) {
                        source = std::move(loaded);
                        read_pos = 0.0;
                        has_pending_block = false;
                        reset_filter_state();

                        const double dur = source.sample_rate > 0
                                               ? static_cast<double>(source.frames.size()) / source.sample_rate
                                               : 0.0;
                        duration_seconds.store(dur, std::memory_order_relaxed);
                        position_seconds.store(0.0, std::memory_order_relaxed);
                        playing.store(true, std::memory_order_relaxed);
                    }
                }
                break;
            }
            case CommandType::Play:
                if (!source.frames.empty()) {
                    playing.store(true, std::memory_order_relaxed);
                }
                break;
            case CommandType::Pause:
                playing.store(false, std::memory_order_relaxed);
                break;
            case CommandType::Toggle:
                if (!source.frames.empty()) {
                    playing.store(!playing.load(std::memory_order_relaxed), std::memory_order_relaxed);
                }
                break;
            case CommandType::Stop:
                playing.store(false, std::memory_order_relaxed);
                read_pos = 0.0;
                has_pending_block = false;
                reset_filter_state();
                position_seconds.store(0.0, std::memory_order_relaxed);
                break;
            case CommandType::Seek: {
                if (!std::holds_alternative<SeekData>(cmd.data) || source.frames.empty()) {
                    break;
                }
                const auto& data = std::get<SeekData>(cmd.data);
                const double dur = duration_seconds.load(std::memory_order_relaxed);
                const double clamped_sec = std::clamp(data.position_seconds, 0.0, dur);
                read_pos = clamped_sec * static_cast<double>(source.sample_rate);
                has_pending_block = false;
                reset_filter_state();
                position_seconds.store(clamped_sec, std::memory_order_relaxed);
                break;
            }
        }
    }

    void generate_next_block() {
        pending_block = AudioEvent{};

        if (source.frames.empty()) {
            playing.store(false, std::memory_order_relaxed);
            has_pending_block = true;
            return;
        }

        const double speed = std::clamp(static_cast<double>(filters.speed), 0.1, 4.0);
        const double pitch = std::clamp(static_cast<double>(filters.pitch), 0.1, 4.0);
        const double step = (static_cast<double>(source.sample_rate) /
                             static_cast<double>(output_sample_rate)) *
                            speed * pitch;

        const size_t total_frames = source.frames.size();
        const float volume = std::max(0.0f, filters.volume);

        for (size_t i = 0; i < AUDIO_BLOCK_FRAMES; ++i) {
            if (read_pos >= static_cast<double>(total_frames)) {
                // Reached end of track: remaining frames stay 0.0f (silence)
                playing.store(false, std::memory_order_relaxed);
                read_pos = 0.0;
                reset_filter_state();
                break;
            }

            // 1. Linear interpolation resampling
            const size_t idx0 = static_cast<size_t>(read_pos);
            const size_t idx1 = std::min(idx0 + 1, total_frames - 1);
            const float frac = static_cast<float>(read_pos - static_cast<double>(idx0));

            const AudioFrame& f0 = source.frames[idx0];
            const AudioFrame& f1 = source.frames[idx1];

            float left = f0.left + frac * (f1.left - f0.left);
            float right = f0.right + frac * (f1.right - f0.right);

            // 2. One-pole IIR Low-Pass Filter: y[n] = y[n-1] + a * (x[n] - y[n-1])
            if (lp_alpha < 1.0f) {
                left = lp_prev.left + lp_alpha * (left - lp_prev.left);
                right = lp_prev.right + lp_alpha * (right - lp_prev.right);
                lp_prev = AudioFrame{left, right};
            }

            // 3. One-pole IIR High-Pass Filter: y[n] = a * (y[n-1] + x[n] - x[n-1])
            if (hp_alpha < 1.0f) {
                const float hp_l = hp_alpha * (hp_prev_out.left + left - hp_prev_in.left);
                const float hp_r = hp_alpha * (hp_prev_out.right + right - hp_prev_in.right);
                hp_prev_in = AudioFrame{left, right};
                hp_prev_out = AudioFrame{hp_l, hp_r};
                left = hp_l;
                right = hp_r;
            }

            // 4. Volume gain
            pending_block.frames[i] = AudioFrame{left * volume, right * volume};

            read_pos += step;
        }

        const double pos_sec = source.sample_rate > 0
                                   ? read_pos / static_cast<double>(source.sample_rate)
                                   : 0.0;
        position_seconds.store(pos_sec, std::memory_order_relaxed);
        has_pending_block = true;
    }
};

DspEngine::DspEngine() : impl_(std::make_unique<Impl>()) {}

DspEngine::~DspEngine() {
    stop();
}

void DspEngine::start(rigtorp::SPSCQueue<CommandEvent>& cmd_in_queue,
                      rigtorp::SPSCQueue<AudioEvent>& audio_out_queue,
                      uint32_t output_sample_rate) {
    if (impl_->running.load(std::memory_order_relaxed)) {
        return;
    }

    impl_->output_sample_rate = output_sample_rate;
    impl_->update_filter_coefficients();
    impl_->running.store(true, std::memory_order_release);

    impl_->thread = std::thread([this, &cmd_in_queue, &audio_out_queue]() {
        while (impl_->running.load(std::memory_order_relaxed)) {
            // 1. Drain all pending UI commands first
            CommandEvent cmd;
            while (cmd_in_queue.try_pop(cmd)) {
                impl_->process_command(cmd);
            }

            // 2. Produce and push audio blocks if playing
            if (impl_->playing.load(std::memory_order_relaxed)) {
                if (!impl_->has_pending_block) {
                    impl_->generate_next_block();
                }

                if (audio_out_queue.try_push(impl_->pending_block)) {
                    impl_->has_pending_block = false;
                } else {
                    // Output queue is full; yield briefly without losing responsiveness
                    std::this_thread::sleep_for(std::chrono::milliseconds(1));
                }
            } else {
                std::this_thread::sleep_for(std::chrono::milliseconds(5));
            }
        }
    });
}

void DspEngine::stop() {
    if (impl_->running.load(std::memory_order_relaxed)) {
        impl_->running.store(false, std::memory_order_release);
        if (impl_->thread.joinable()) {
            impl_->thread.join();
        }
    }
}

bool DspEngine::is_playing() const {
    return impl_ && impl_->playing.load(std::memory_order_relaxed);
}

double DspEngine::get_position_seconds() const {
    return impl_ ? impl_->position_seconds.load(std::memory_order_relaxed) : 0.0;
}

double DspEngine::get_duration_seconds() const {
    return impl_ ? impl_->duration_seconds.load(std::memory_order_relaxed) : 0.0;
}
