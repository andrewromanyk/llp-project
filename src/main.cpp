#include "audio_device.hpp"
#include "dsp.hpp"
#include "events.hpp"
#include "ui.hpp"

#include <raylib.h>

#include <cstdint>
#include <cstring>
#include <iostream>

#ifdef _WIN32
int run_windows_audio_test();
#endif

namespace
{
constexpr uint32_t OUTPUT_SAMPLE_RATE = 48000;
constexpr int WINDOW_WIDTH = 960;
constexpr int WINDOW_HEIGHT = 540;

int run_app()
{
    SetConfigFlags(FLAG_WINDOW_RESIZABLE);
    InitWindow(WINDOW_WIDTH, WINDOW_HEIGHT, "Audio Tool");
    SetTargetFPS(60);

    // Queue 1: UI -> DSP commands. Queue 2: DSP -> AudioDevice blocks.
    // Queue 3: AudioDevice -> UI oscilloscope blocks.
    rigtorp::SPSCQueue<CommandEvent> command_queue(8);
    rigtorp::SPSCQueue<AudioEvent> audio_queue(16);
    rigtorp::SPSCQueue<VisualEvent> visual_queue(16);

    AudioDevice audio_device;

    if (!audio_device.init(OUTPUT_SAMPLE_RATE, AUDIO_BLOCK_FRAMES))
    {
        std::cerr << "Failed to initialize audio device.\n";
        CloseWindow();
        return 1;
    }

    DspEngine dsp;

    audio_device.start(audio_queue, visual_queue);
    dsp.start(command_queue, audio_queue, audio_device.get_sample_rate());

    // The DSP and queues must outlive the UI.
    AudioUi ui(dsp, command_queue, visual_queue);

    while (!WindowShouldClose())
    {
        BeginDrawing();
        ui.draw(GetFontDefault());
        EndDrawing();
    }

    dsp.stop();
    audio_device.stop();

    CloseWindow();
    return 0;
}
} // namespace

int main(int argc, char *argv[])
{
#ifdef _WIN32
    // Run the legacy WASAPI tone test instead of the UI.
    for (int i = 1; i < argc; ++i)
    {
        if (std::strcmp(argv[i], "--audio-test") == 0)
        {
            return run_windows_audio_test();
        }
    }
#endif
    return run_app();
}
