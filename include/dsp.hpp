#pragma once

#include "spsc.hpp"
#include "events.hpp"
#include <cstdint>
#include <memory>

class DspEngine {
public:
    DspEngine();
    ~DspEngine();

    // Start DSP worker thread:
    // Consumes CommandEvent from 'cmd_in_queue', decodes/resamples/filters audio,
    // and pushes 48 kHz Stereo AudioEvent blocks to 'audio_out_queue'.
    void start(rigtorp::SPSCQueue<CommandEvent>& cmd_in_queue,
               rigtorp::SPSCQueue<AudioEvent>& audio_out_queue,
               uint32_t output_sample_rate = 48000);

    // Stop DSP worker thread
    void stop();

    bool is_playing() const;
    double get_position_seconds() const;
    double get_duration_seconds() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
