#pragma once

#include "events.hpp"
#include "spsc.hpp"

#include <cstdint>
#include <memory>

class DspEngine {
public:
    // Result of the most recent export request, sticky until the next one.
    enum class ExportResult { None, Success, Failed };

    DspEngine();
    ~DspEngine();

    void start(rigtorp::SPSCQueue<CommandEvent>& cmd_in_queue,
               rigtorp::SPSCQueue<AudioEvent>& audio_out_queue,
               uint32_t output_sample_rate = 48000);
    void stop();

    bool is_playing() const;
    double get_position_seconds() const;
    double get_duration_seconds() const;

    // Export status, polled by the UI while an Export command is in flight.
    bool is_exporting() const;
    float get_export_progress() const;
    ExportResult get_export_result() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};