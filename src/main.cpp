
#include "audio_device.hpp"
#include "dsp.hpp"
#include "events.hpp"

#include <chrono>
#include <cstdint>
#include <iostream>
#include <string>
#include <thread>
#include <vector>

#ifdef _WIN32
int run_windows_audio_test();
#endif

struct DspTest
{
    std::string name;
    std::string file_path;

    float speed = 1.0f;
    float pitch = 1.0f;
    float volume = 1.0f;

    float low_pass_hz = 20000.0f;
    float high_pass_hz = 20.0f;
};

bool wait_for_playback(DspEngine &dsp,
                       rigtorp::SPSCQueue<AudioEvent> &audio_queue,
                       AudioDevice &audio_device,
                       int timeout_seconds = 15)
{
    using namespace std::chrono;

    const auto deadline =
        steady_clock::now() + seconds(timeout_seconds);

    // Wait until playback starts.
    while (!dsp.is_playing() &&
           steady_clock::now() < deadline)
    {
        std::this_thread::sleep_for(milliseconds(2));
    }

    if (!dsp.is_playing())
        return false;

    // Wait until the DSP engine finishes generating the track.
    while (dsp.is_playing() &&
           steady_clock::now() < deadline)
    {
        std::this_thread::sleep_for(milliseconds(5));
    }

    if (dsp.is_playing())
        return false;

    // Wait until the audio thread has consumed queued blocks.
    while (!audio_queue.empty() &&
           steady_clock::now() < deadline)
    {
        std::this_thread::sleep_for(milliseconds(2));
    }

    if (!audio_queue.empty())
        return false;

    // Allow the audio device some time to play its buffered audio.
    std::this_thread::sleep_for(milliseconds(150));

    return true;
}

bool run_test(
    const DspTest &test,
    rigtorp::SPSCQueue<CommandEvent> &command_queue,
    rigtorp::SPSCQueue<AudioEvent> &audio_queue,
    DspEngine &dsp,
    AudioDevice &audio_device)
{
    std::cout << "\n====================================\n";
    std::cout << "TEST: " << test.name << '\n';
    std::cout << "File: " << test.file_path << '\n';
    std::cout << "Speed: " << test.speed << '\n';
    std::cout << "Pitch: " << test.pitch << '\n';
    std::cout << "Volume: " << test.volume << '\n';
    std::cout << "Low-pass: " << test.low_pass_hz << " Hz\n";
    std::cout << "High-pass: " << test.high_pass_hz << " Hz\n";
    std::cout << "====================================\n";

    LoadOrFilterData load_data;

    load_data.file_path = test.file_path;

    load_data.filters.speed = test.speed;
    load_data.filters.pitch = test.pitch;
    load_data.filters.volume = test.volume;
    load_data.filters.low_pass_hz = test.low_pass_hz;
    load_data.filters.high_pass_hz = test.high_pass_hz;

    CommandEvent command{
        CommandType::LoadOrFilter,
        load_data};

    if (!command_queue.try_push(command))
    {
        std::cerr << "Failed to queue test command.\n";
        return false;
    }

    if (!wait_for_playback(dsp, audio_queue, audio_device))
    {
        std::cerr << "Test timed out or playback did not start.\n";
        return false;
    }

    std::cout << "Test completed successfully.\n";
    return true;
}

int main()
{
#ifdef _WIN32
    return run_windows_audio_test();
#else
    constexpr uint32_t OUTPUT_SAMPLE_RATE = 48000;

    rigtorp::SPSCQueue<CommandEvent> command_queue(8);
    rigtorp::SPSCQueue<AudioEvent> audio_queue(16);
    rigtorp::SPSCQueue<VisualEvent> visual_queue(16);

    AudioDevice audio_device;

    if (!audio_device.init(
            OUTPUT_SAMPLE_RATE,
            AUDIO_BLOCK_FRAMES))
    {
        std::cerr << "Failed to initialize audio device.\n";
        return 1;
    }

    DspEngine dsp;

    audio_device.start(audio_queue, visual_queue);

    dsp.start(
        command_queue,
        audio_queue,
        audio_device.get_sample_rate());

    // Each test uses a different source WAV or DSP setting.
    const std::vector<DspTest> tests = {

        {"44.1 kHz to 48 kHz - normal playback",
         "audios/sine-44100hz.wav",
         1.0f, 1.0f, 1.0f,
         20000.0f, 20.0f},

        {"48 kHz to 48 kHz - no sample-rate conversion",
         "audios/sine-48000hz.wav",
         1.0f, 1.0f, 1.0f,
         20000.0f, 20.0f},

        {"96 kHz to 48 kHz - downsampling",
         "audios/sine-96000hz.wav",
         1.0f, 1.0f, 1.0f,
         20000.0f, 20.0f},

        {"Normal playback speed",
         "audios/sine-44100hz.wav",
         1.0f, 1.0f, 1.0f,
         20000.0f, 20.0f},

        {"Double playback speed",
         "audios/sine-44100hz.wav",
         2.0f, 1.0f, 1.0f,
         20000.0f, 20.0f},

        {"Half playback speed",
         "audios/sine-44100hz.wav",
         0.5f, 1.0f, 1.0f,
         20000.0f, 20.0f},

        {"Pitch multiplier test",
         "audios/sine-44100hz.wav",
         1.0f, 1.5f, 1.0f,
         20000.0f, 20.0f},

        {"Low volume",
         "audios/sine-44100hz.wav",
         1.0f, 1.0f, 0.25f,
         20000.0f, 20.0f},

        {"Low-pass filter test - 2 kHz",
         "audios/sine-44100hz.wav",
         1.0f, 1.0f, 1.0f,
         2000.0f, 20.0f},

        {"High-pass filter test - 500 Hz",
         "audios/sine-44100hz.wav",
         1.0f, 1.0f, 1.0f,
         20000.0f, 500.0f},

        {"Combined low-pass and high-pass",
         "audios/sine-44100hz.wav",
         1.0f, 1.0f, 1.0f,
         5000.0f, 200.0f}};

    size_t passed = 0;
    size_t failed = 0;

    for (const auto &test : tests)
    {
        if (run_test(
                test,
                command_queue,
                audio_queue,
                dsp,
                audio_device))
        {
            ++passed;
        }
        else
        {
            ++failed;
        }
    }

    dsp.stop();
    audio_device.stop();

    std::cout << "\n====================================\n";
    std::cout << "DSP TEST RESULTS\n";
    std::cout << "Passed: " << passed << '\n';
    std::cout << "Failed: " << failed << '\n';
    std::cout << "Total:  " << passed + failed << '\n';
    std::cout << "====================================\n";

    return failed == 0 ? 0 : 1;
#endif
}
