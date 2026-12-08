#include "ui.hpp"

#include <raylib.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace {

constexpr Color background{28, 30, 32, 255};
constexpr Color panel{34, 36, 39, 255};
constexpr Color plot_background{25, 28, 30, 255};
constexpr Color border{86, 90, 94, 255};
constexpr Color grid{57, 62, 66, 255};
constexpr Color muted{161, 166, 170, 255};
constexpr Color text{233, 235, 236, 255};
constexpr Color green{112, 199, 101, 255};
constexpr Color green_button{59, 119, 62, 255};

float text_width(const Font& font, const char* value, float size)
{
    return MeasureTextEx(font, value, size, size / 10).x;
}

void draw_text(const Font& font, const char* value, float x, float y, float size, Color color = text)
{
    DrawTextEx(font, value, {x, y}, size, size / 10, color);
}

bool draw_button(const Font& font, Rectangle bounds, const char* label,
                 bool primary = false, bool enabled = true)
{
    const bool highlighted = primary && enabled;
    const bool hovered = enabled && CheckCollisionPointRec(GetMousePosition(), bounds);
    const Color fill = highlighted ? green_button : panel;
    DrawRectangleRounded(bounds, 0.24f, 8, hovered ? ColorBrightness(fill, 0.14f) : fill);
    DrawRectangleRoundedLinesEx(bounds, 0.24f, 8, 1, highlighted ? fill : border);
    const float centered_x = bounds.x + (bounds.width - text_width(font, label, 17)) / 2;
    const float label_x = std::max(bounds.x + 8, centered_x);
    BeginScissorMode(static_cast<int>(bounds.x + 8), static_cast<int>(bounds.y),
                     static_cast<int>(bounds.width - 16), static_cast<int>(bounds.height));
    draw_text(font, label, label_x, bounds.y + (bounds.height - 17) / 2, 17, enabled ? text : muted);
    EndScissorMode();
    return hovered && IsMouseButtonPressed(MOUSE_BUTTON_LEFT);
}

enum class Slider { seek, volume, rate, low_pass, high_pass, eq_low, eq_mid, eq_high };

struct SliderEdit {
    float position;
    bool editing = false;
    bool released = false;
    bool reset_clicked = false;
};

SliderEdit draw_slider(float x, float y, float width, float position, Slider slider,
                       std::optional<Slider>& active, bool enabled, bool bypassed = false)
{
    SliderEdit edit{std::clamp(position, 0.0f, 1.0f)};
    const Vector2 mouse = GetMousePosition();
    const Rectangle hitbox{x - 8, y - 12, width + 16, 24};
    if (enabled && !active && IsMouseButtonPressed(MOUSE_BUTTON_LEFT) &&
        CheckCollisionPointRec(mouse, hitbox)) {
        active = slider;
    }
    if (active == slider) {
        if (enabled) {
            edit.position = std::clamp((mouse.x - x) / width, 0.0f, 1.0f);
            edit.editing = true;
            edit.released = IsMouseButtonReleased(MOUSE_BUTTON_LEFT);
        }
        if (!enabled || !IsMouseButtonDown(MOUSE_BUTTON_LEFT)) {
            active.reset();
        }
    }

    const float knob_x = x + width * edit.position;
    const bool highlighted = enabled && !bypassed;
    DrawLineEx({x, y}, {x + width, y}, 6, border);
    if (highlighted && knob_x > x) {
        DrawLineEx({x, y}, {knob_x, y}, 6, green);
    }
    DrawCircleV({knob_x, y}, 7, highlighted ? text : muted);
    return edit;
}

SliderEdit draw_control(const Font& font, Rectangle card, const char* label, const char* value,
                        float position, Slider slider, std::optional<Slider>& active,
                        bool enabled, bool bypassed = false,
                        bool show_reset = false, bool reset_enabled = false)
{
    DrawRectangleRounded(card, 0.14f, 8, panel);
    DrawRectangleRoundedLinesEx(card, 0.14f, 8, 1, border);
    constexpr float default_size = 16;
    const float text_span = text_width(font, label, default_size) + text_width(font, value, default_size);
    const float size = default_size * std::min(1.0f, (card.width - 34) / text_span);
    draw_text(font, label, card.x + 12, card.y + 11, size, bypassed ? muted : text);
    draw_text(font, value, card.x + card.width - 12 - text_width(font, value, size),
              card.y + 11, size, muted);

    constexpr float reset_width = 60;
    float slider_width = card.width - 34;
    if (show_reset) {
        slider_width -= reset_width + 6;
    }

    SliderEdit edit = draw_slider(card.x + 17, card.y + 47, slider_width, position, slider,
                                  active, enabled, bypassed);
    if (show_reset) {
        const Rectangle reset_bounds{card.x + card.width - 17 - reset_width,
                                     card.y + 36, reset_width, 22};
        edit.reset_clicked = draw_button(font, reset_bounds, "Reset", false,
                                         enabled && reset_enabled);
    }
    return edit;
}

struct LogScale {
    float minimum;
    float maximum;

    float position(float value) const
    {
        return std::log(value / minimum) / std::log(maximum / minimum);
    }

    float value(float position) const
    {
        if (position <= 0) {
            return minimum;
        }
        if (position >= 1) {
            return maximum;
        }
        return minimum * std::pow(maximum / minimum, position);
    }
};

constexpr LogScale rate_scale{0.1f, 4.0f};
constexpr LogScale cutoff_scale{20.0f, 20000.0f};

std::string format_time(double seconds)
{
    const auto total = static_cast<long long>(seconds + 0.001);
    return TextFormat("%lld:%02lld", total / 60, total % 60);
}

std::string format_cutoff(float hz, bool bypassed)
{
    if (bypassed) {
        return "Off";
    }
    return hz < 1000 ? TextFormat("%.0f Hz", hz) : TextFormat("%.1f kHz", hz / 1000);
}

struct ScopeBuffer {
    static constexpr size_t capacity = 4 * AUDIO_BLOCK_FRAMES;
    std::array<float, capacity> samples{};
    size_t next = 0;
    size_t count = 0;

    void add(const VisualEvent& event)
    {
        for (const auto& frame : event.frames) {
            const float mono = (frame.left + frame.right) * 0.5f;
            samples[next] = std::isfinite(mono) ? std::clamp(mono, -1.0f, 1.0f) : 0.0f;
            next = (next + 1) % capacity;
        }
        count = std::min(capacity, count + event.frames.size());
    }

    void clear()
    {
        count = 0;
    }

    float at(size_t index) const
    {
        return samples[(next + capacity - count + index) % capacity];
    }
};

void draw_scope(const Font& font, Rectangle bounds, const ScopeBuffer& scope)
{
    DrawRectangleRec(bounds, plot_background);
    DrawRectangleLinesEx(bounds, 1, border);
    for (int line = 1; line < 12; ++line) {
        const float x = bounds.x + bounds.width * line / 12;
        DrawLineV({x, bounds.y}, {x, bounds.y + bounds.height}, grid);
    }
    for (int line = 0; line <= 10; ++line) {
        const float y = bounds.y + bounds.height * line / 10;
        DrawLineV({bounds.x - 4, y}, {bounds.x + bounds.width, y}, line == 5 ? border : grid);
        const char* label = TextFormat("%.1f", (5 - line) / 5.0);
        draw_text(font, label, bounds.x - 9 - text_width(font, label, 13), y - 6, 13, muted);
    }

    if (scope.count < 2) {
        return;
    }
    const float step = bounds.width / static_cast<float>(scope.count - 1);
    Vector2 previous{bounds.x, bounds.y + bounds.height * (1 - scope.at(0)) / 2};
    for (size_t i = 1; i < scope.count; ++i) {
        const Vector2 point{bounds.x + step * static_cast<float>(i),
                            bounds.y + bounds.height * (1 - scope.at(i)) / 2};
        DrawLineEx(previous, point, 1.25f, green);
        previous = point;
    }
}

struct WavPickerState {
    bool open = false;
    int first_row = 0;
    std::vector<std::string> files;
};

void open_wav_picker(WavPickerState& picker)
{
    picker.files.clear();
    picker.first_row = 0;

    const FilePathList files = LoadDirectoryFilesEx("audios", ".wav;.WAV", false);
    for (unsigned int i = 0; i < files.count; ++i) {
        picker.files.emplace_back(files.paths[i]);
    }
    UnloadDirectoryFiles(files);
    std::sort(picker.files.begin(), picker.files.end());
    picker.open = true;
}

std::optional<std::string> draw_wav_picker(const Font& font, float width, float height,
                                           WavPickerState& picker)
{
    const Rectangle dialog{(width - 420) / 2, (height - 300) / 2, 420, 300};
    DrawRectangleRec({0, 0, width, height}, Fade(BLACK, 0.6f));
    DrawRectangleRec(dialog, panel);
    DrawRectangleLinesEx(dialog, 1, border);
    draw_text(font, "Choose a WAV file", dialog.x + 16, dialog.y + 16, 20);

    constexpr int visible_rows = 5;
    constexpr float row_step = 36;
    const Rectangle list{dialog.x + 16, dialog.y + 54, dialog.width - 32, row_step * visible_rows};
    const int file_count = static_cast<int>(picker.files.size());
    const int last_row = std::max(0, file_count - visible_rows);
    if (last_row > 0 && CheckCollisionPointRec(GetMousePosition(), list)) {
        const float wheel = GetMouseWheelMove();
        if (wheel < 0) {
            picker.first_row = std::min(picker.first_row + 1, last_row);
        } else if (wheel > 0) {
            picker.first_row = std::max(picker.first_row - 1, 0);
        }
    }

    if (picker.files.empty()) {
        draw_text(font, "No WAV files in audios.", list.x, list.y + 8, 16, muted);
    }
    const int rows = std::min(visible_rows, file_count - picker.first_row);
    for (int row = 0; row < rows; ++row) {
        const auto& path = picker.files[picker.first_row + row];
        const Rectangle bounds{list.x, list.y + row_step * row, list.width, 32};
        if (draw_button(font, bounds, GetFileName(path.c_str()))) {
            picker.open = false;
            return path;
        }
    }
    if (last_row > 0) {
        draw_text(font, "Scroll for more", list.x, dialog.y + 260, 15, muted);
    }
    if (draw_button(font, {dialog.x + dialog.width - 104, dialog.y + 251, 88, 32}, "Cancel")) {
        picker.open = false;
    }
    return std::nullopt;
}

} // namespace

struct AudioUi::Impl {
    enum class TrackState { ready_to_load, waiting_for_playback, loaded };

    const DspEngine& dsp;
    rigtorp::SPSCQueue<CommandEvent>& commands;
    rigtorp::SPSCQueue<VisualEvent>& visual_events;
    WavPickerState picker;
    ScopeBuffer scope;
    FilterSettings filters;
    std::optional<Slider> active_slider;
    std::string selected_path;
    TrackState track = TrackState::ready_to_load;
    float seek_position = 0;
    bool stopped = false;
    bool filters_dirty = false;
    bool command_delayed = false;
    bool exporting_prev = false;
    double export_finished_at = 0;
    int last_export_result = 0;
    std::string export_path;

    Impl(const DspEngine& engine, rigtorp::SPSCQueue<CommandEvent>& command_queue,
         rigtorp::SPSCQueue<VisualEvent>& visual_queue)
        : dsp(engine), commands(command_queue), visual_events(visual_queue)
    {
    }

    bool send(CommandEvent command)
    {
        command_delayed = !commands.try_push(std::move(command));
        return !command_delayed;
    }

    void select_file(std::string path)
    {
        if (track != TrackState::ready_to_load && !send({CommandType::Stop})) {
            return;
        }
        selected_path = std::move(path);
        track = TrackState::ready_to_load;
        scope.clear();
        seek_position = 0;
        stopped = false;
    }

    void handle_file_drop()
    {
        if (!IsFileDropped()) {
            return;
        }

        const FilePathList files = LoadDroppedFiles();
        for (unsigned int i = 0; i < files.count; ++i) {
            const char* path = files.paths[i];
            if (IsFileExtension(path, ".wav") && IsPathFile(path)) {
                select_file(path);
                picker.open = false;
                break;
            }
        }
        UnloadDroppedFiles(files);
    }

    void play_or_pause(bool playing)
    {
        if (track != TrackState::loaded) {
            // DSP starts playback as soon as the WAV loads
            if (send({CommandType::LoadOrFilter, LoadOrFilterData{selected_path, filters}})) {
                track = TrackState::waiting_for_playback;
                filters_dirty = false;
                stopped = false;
            }
        } else if (send({playing ? CommandType::Pause : CommandType::Play})) {
            stopped = false;
        }
    }

    void stop_playback()
    {
        if (track == TrackState::ready_to_load || send({CommandType::Stop})) {
            if (track == TrackState::waiting_for_playback) {
                track = TrackState::ready_to_load;
            }
            stopped = true;
            seek_position = 0;
            scope.clear();
        }
    }

    void start_export()
    {
        if (track != TrackState::loaded || dsp.is_exporting()) {
            return;
        }
        MakeDirectory("exported");
        export_path = std::string("exported/") +
                      GetFileNameWithoutExt(selected_path.c_str()) + ".wav";
        send({CommandType::Export, ExportData{export_path}});
    }

    void update_scope(bool playing)
    {
        VisualEvent event;
        // Drain queued samples on pause to discard stale frames
        for (size_t i = 0; i < visual_events.capacity() && visual_events.try_pop(event); ++i) {
            if (playing) {
                scope.add(event);
            }
        }
    }

    void set_filter(float& value, float next)
    {
        filters_dirty |= value != next;
        value = next;
    }

    void draw_filters(const Font& font, float width, float controls_top, bool enabled)
    {
        constexpr float gap = 11;
        constexpr float margin = 14;
        const float card_width = (width - 2 * margin - 3 * gap) / 4;
        const auto card = [&](int index) {
            return Rectangle{margin + (card_width + gap) * index, controls_top + 12, card_width, 65};
        };
        const auto volume = draw_control(font, card(0), "Volume", TextFormat("%.0f%%", filters.volume * 100),
                                         filters.volume, Slider::volume, active_slider, enabled);
        if (volume.editing) {
            set_filter(filters.volume, std::round(volume.position * 100) / 100);
        }

        // DSP links speed and pitch through resampling
        const bool rate_default = filters.speed == 1.0f && filters.pitch == 1.0f;
        const auto rate = draw_control(font, card(1), "Speed / Pitch", TextFormat("%.2f\xC3\x97", filters.speed),
                                       rate_scale.position(filters.speed), Slider::rate, active_slider, enabled,
                                       false, true, !rate_default);
        if (rate.reset_clicked) {
            set_filter(filters.speed, 1.0f);
            set_filter(filters.pitch, 1.0f);
        }
        if (rate.editing) {
            set_filter(filters.speed, std::round(rate_scale.value(rate.position) * 100) / 100);
        }

        const bool low_off = filters.low_pass_hz >= cutoff_scale.maximum;
        const auto low = draw_control(font, card(2), "Low-pass", format_cutoff(filters.low_pass_hz, low_off).c_str(),
                                      cutoff_scale.position(filters.low_pass_hz), Slider::low_pass,
                                      active_slider, enabled, low_off);
        if (low.editing) {
            set_filter(filters.low_pass_hz, cutoff_scale.value(low.position));
        }

        const bool high_off = filters.high_pass_hz <= cutoff_scale.minimum;
        const auto high = draw_control(font, card(3), "High-pass", format_cutoff(filters.high_pass_hz, high_off).c_str(),
                                       cutoff_scale.position(filters.high_pass_hz), Slider::high_pass,
                                       active_slider, enabled, high_off);
        if (high.editing) {
            set_filter(filters.high_pass_hz, cutoff_scale.value(high.position));
        }

        // Retry with the latest settings when the queue has space
        if (filters_dirty &&
            commands.try_push(CommandEvent{CommandType::LoadOrFilter, LoadOrFilterData{std::nullopt, filters}})) {
            filters_dirty = false;
        }
    }

    void draw_eq(const Font& font, float width, float top, bool enabled)
    {
        constexpr float gap = 11;
        constexpr float margin = 14;
        constexpr float range_db = 12;
        const float card_width = (width - 2 * margin - 2 * gap) / 3;
        const auto card = [&](int index) {
            return Rectangle{margin + (card_width + gap) * index, top + 12, card_width, 65};
        };

        const auto band = [&](int index, float& gain, Slider slider, const char* label) {
            const auto result = draw_control(font, card(index), label,
                                             TextFormat("%+.1f dB", gain),
                                             (std::clamp(gain, -range_db, range_db) + range_db) / (2 * range_db),
                                             slider, active_slider, enabled,
                                             false, true, gain != 0);
            if (result.reset_clicked) {
                set_filter(gain, 0);
            }
            if (result.editing) {
                // Snap to 0.5 dB steps
                set_filter(gain, std::round((result.position * 2 * range_db - range_db) * 2) / 2);
            }
        };

        band(0, filters.eq_low_db, Slider::eq_low, "Bass 60 Hz");
        band(1, filters.eq_mid_db, Slider::eq_mid, "Mid 1 kHz");
        band(2, filters.eq_high_db, Slider::eq_high, "Treble 8 kHz");
    }

    void draw_transport(const Font& font, float width, float y, bool playing, bool enabled)
    {
        if (draw_button(font, {18, y, 83, 33}, playing ? "Pause" : "Play", true, enabled)) {
            play_or_pause(playing);
        }
        if (draw_button(font, {110, y, 65, 33}, "Stop", false, enabled)) {
            stop_playback();
        }

        const double duration = track == TrackState::loaded ? dsp.get_duration_seconds() : 0;
        const double position = stopped ? 0 : std::clamp(dsp.get_position_seconds(), 0.0, duration);
        const auto total_time = format_time(duration);
        const float total_width = text_width(font, total_time.c_str(), 17);
        const float track_start = std::max(242.0f, 199 + total_width);
        const float track_end = width - 35 - total_width;
        const float progress = duration > 0 ? static_cast<float>(position / duration) : 0;
        const float slider_value = active_slider == Slider::seek ? seek_position : progress;
        const auto seek = draw_slider(track_start, y + 17, track_end - track_start, slider_value,
                                      Slider::seek, active_slider, enabled && duration > 0);

        if (seek.editing) {
            seek_position = seek.position;
        }
        const double target = seek.position * duration;
        // Seek on release to avoid repeated resampler resets
        if (seek.released && send({CommandType::Seek, SeekData{target}})) {
            stopped = false;
            scope.clear();
        }

        const auto current_time = format_time(seek.editing ? target : position);
        draw_text(font, current_time.c_str(), track_start - 14 - text_width(font, current_time.c_str(), 17),
                  y + 8, 17);
        draw_text(font, total_time.c_str(), width - 18 - total_width, y + 8, 17);
    }

    void draw(const Font& font)
    {
        const bool exporting = dsp.is_exporting();
        if (exporting_prev && !exporting) {
            export_finished_at = GetTime();
            last_export_result = static_cast<int>(dsp.get_export_result());
        }
        exporting_prev = exporting;

        if (!exporting) {
            handle_file_drop();
        }
        const bool dsp_playing = dsp.is_playing();
        if (track == TrackState::waiting_for_playback && dsp_playing) {
            track = TrackState::loaded;
        }
        const bool playing = track == TrackState::loaded && dsp_playing && !stopped;
        update_scope(playing);

        const float width = static_cast<float>(GetScreenWidth());
        const float height = static_cast<float>(GetScreenHeight());
        // Bottom row is the EQ; the filter row sits one card height above it
        const float controls_top = height - 90 - 77;
        const float eq_top = height - 90;
        const float transport_top = controls_top - 61;

        ClearBackground(background);
        DrawLineV({0, 58}, {width, 58}, border);
        DrawLineV({0, transport_top}, {width, transport_top}, border);
        DrawLineV({0, controls_top}, {width, controls_top}, border);

        const bool has_selection = !selected_path.empty();
        const char* filename = has_selection ? GetFileName(selected_path.c_str()) : "Drop a WAV file here";
        BeginScissorMode(20, 18, static_cast<int>(width - 260), 27);
        draw_text(font, filename, 20, 18, 22, has_selection ? text : muted);
        EndScissorMode();
        if (draw_button(font, {width - 225, 12, 78, 34}, "Export", false,
                        track == TrackState::loaded && !exporting && !picker.open)) {
            start_export();
        }
        if (draw_button(font, {width - 137, 12, 118, 34}, "Open WAV", false,
                        !picker.open && !exporting)) {
            open_wav_picker(picker);
        }

        draw_transport(font, width, transport_top + 15, playing,
                       has_selection && !picker.open && !exporting);
        draw_scope(font, {49, 79, width - 68, transport_top - 103}, scope);
        draw_filters(font, width, controls_top, !picker.open && !exporting);
        draw_eq(font, width, eq_top, !picker.open && !exporting);
        if (exporting) {
            const auto status = TextFormat("Exporting... %d%%",
                                           static_cast<int>(dsp.get_export_progress() * 100));
            draw_text(font, status, 52, transport_top - 42, 16, muted);
        } else if (GetTime() - export_finished_at < 5 && last_export_result != 0) {
            const char* status = last_export_result == static_cast<int>(DspEngine::ExportResult::Success)
                                     ? TextFormat("Exported to %s", export_path.c_str())
                                     : "Export failed";
            draw_text(font, status, 52, transport_top - 42, 16, muted);
        }
        if (command_delayed) {
            draw_text(font, "Audio engine busy. Try again.", 52, transport_top - 42, 16, muted);
        }

        if (picker.open) {
            if (auto path = draw_wav_picker(font, width, height, picker)) {
                select_file(std::move(*path));
            }
        }
    }
};

AudioUi::AudioUi(const DspEngine& dsp, rigtorp::SPSCQueue<CommandEvent>& commands,
                 rigtorp::SPSCQueue<VisualEvent>& visual_events)
    : impl_(std::make_unique<Impl>(dsp, commands, visual_events))
{
}

AudioUi::~AudioUi() = default;

void AudioUi::draw(const Font& font)
{
    impl_->draw(font);
}
