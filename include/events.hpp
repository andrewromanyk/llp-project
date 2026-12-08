#pragma once

#include <array>
#include <cstddef>
#include <optional>
#include <string>
#include <variant>

// Events sent between threads. Use an event for each queue even if its a single variable for ease of development
// and in case new data needs to be added to the event.

enum class CommandType {
    LoadOrFilter,
    Play,
    Pause,
    Toggle,
    Stop,
    Seek,
    Export
};

struct FilterSettings {
    float volume = 1.0f;
    float speed = 1.0f;
    float pitch = 1.0f;
    float low_pass_hz = 20000.0f;
    float high_pass_hz = 20.0f;
    // Fixed-center peaking bands: bass / mid / treble, in dB (-12..+12)
    float eq_low_db = 0.0f;
    float eq_mid_db = 0.0f;
    float eq_high_db = 0.0f;
};

struct LoadOrFilterData {
    std::optional<std::string> file_path = std::nullopt;
    FilterSettings filters{};
};

struct SeekData {
    double position_seconds = 0.0;
};

struct ExportData {
    std::string path;
};

struct CommandEvent {
    CommandType type{};
    std::variant<std::monostate, LoadOrFilterData, SeekData, ExportData> data{};
};

constexpr size_t AUDIO_BLOCK_FRAMES = 256;

struct AudioFrame {
    float left = 0.0f;
    float right = 0.0f;
};

// Queue 2: Audio stream block pushed by DSP thread, consumed by AudioDevice thread
struct AudioEvent {
    std::array<AudioFrame, AUDIO_BLOCK_FRAMES> frames{};
};

// Queue 3: Visualizer block pushed by AudioDevice thread, consumed by UI thread
struct VisualEvent {
    std::array<AudioFrame, AUDIO_BLOCK_FRAMES> frames{};
};
