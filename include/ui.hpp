#pragma once

#include "dsp.hpp"

#include <memory>

struct Font;

class AudioUi {
public:
    // The DSP and queues must outlive the UI
    AudioUi(const DspEngine& dsp, rigtorp::SPSCQueue<CommandEvent>& commands,
            rigtorp::SPSCQueue<VisualEvent>& visual_events);
    ~AudioUi();

    // Call between BeginDrawing() and EndDrawing()
    void draw(const Font& font);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
