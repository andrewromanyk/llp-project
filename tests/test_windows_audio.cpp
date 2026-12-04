#include "audio_device.hpp"

#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <iostream>
#include <numbers>
#include <thread>

namespace {

constexpr std::uint32_t SAMPLE_RATE = 48000;
constexpr std::size_t TEST_DURATION_SECONDS = 2;
constexpr std::size_t TEST_BLOCK_COUNT =
    SAMPLE_RATE * TEST_DURATION_SECONDS / AUDIO_BLOCK_FRAMES;

void collect_visual_blocks(
    rigtorp::SPSCQueue<VisualEvent>& visual_queue,
    std::size_t& received_blocks,
    bool& received_audio
) {
    VisualEvent event;

    while (visual_queue.try_pop(event)) {
        ++received_blocks;

        for (const AudioFrame& frame : event.frames) {
            if (std::abs(frame.left) > 0.001f ||
                std::abs(frame.right) > 0.001f) {
                received_audio = true;
            }
        }
    }
}

} // namespace

int run_windows_audio_test() {
    rigtorp::SPSCQueue<AudioEvent> audio_queue(32);
    rigtorp::SPSCQueue<VisualEvent> visual_queue(TEST_BLOCK_COUNT + 8);

    AudioDevice audio_device;

    // Initialize the Windows audio device.
    if (!audio_device.init(SAMPLE_RATE, AUDIO_BLOCK_FRAMES)) {
        std::cerr << "Failed to initialize the Windows audio device.\n";
        return 1;
    }

    // Start the backend that reads audio blocks from audio_queue.
    audio_device.start(audio_queue, visual_queue);

    std::cout << "Playing a 440 Hz test tone for 2 seconds.\n";

    constexpr double PI = std::numbers::pi_v<double>;
    const double phase_step = 2.0 * PI * 440.0 / SAMPLE_RATE;
    double phase = 0.0;

    using Clock = std::chrono::steady_clock;
    const auto block_period = std::chrono::duration_cast<Clock::duration>(
        std::chrono::duration<double>(
            static_cast<double>(AUDIO_BLOCK_FRAMES) / SAMPLE_RATE
        )
    );

    auto next_block_time = Clock::now();
    std::size_t received_blocks = 0;
    bool received_audio = false;

    // Generate and submit test audio blocks at the device's sample rate.
    for (std::size_t block_index = 0;
         block_index < TEST_BLOCK_COUNT;
         ++block_index) {
        AudioEvent block{};

        for (AudioFrame& frame : block.frames) {
            const float sample =
                0.1f * static_cast<float>(std::sin(phase));

            frame.left = sample;
            frame.right = sample;

            phase += phase_step;
            if (phase >= 2.0 * PI) {
                phase -= 2.0 * PI;
            }
        }

        // Wait briefly if the audio thread has not freed a queue slot yet.
        const auto push_deadline = Clock::now() + std::chrono::seconds(5);
        while (!audio_queue.try_push(block)) {
            collect_visual_blocks(
                visual_queue,
                received_blocks,
                received_audio
            );

            if (Clock::now() >= push_deadline) {
                audio_device.stop();
                std::cerr << "The audio thread did not consume the queue.\n";
                return 1;
            }

            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }

        // Keep the producer close to real-time playback speed.
        next_block_time += block_period;
        std::this_thread::sleep_until(next_block_time);

        collect_visual_blocks(
            visual_queue,
            received_blocks,
            received_audio
        );
    }

    // Wait until the backend has consumed the last submitted block.
    const auto drain_deadline = Clock::now() + std::chrono::seconds(3);
    while (received_blocks < TEST_BLOCK_COUNT &&
           Clock::now() < drain_deadline) {
        collect_visual_blocks(
            visual_queue,
            received_blocks,
            received_audio
        );

        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }

    // Let the endpoint play the final samples before stopping it.
    std::this_thread::sleep_for(std::chrono::milliseconds(250));

    // Stop the audio thread and release the Windows audio resources.
    audio_device.stop();

    std::cout << "Processed blocks: " << received_blocks
              << " / " << TEST_BLOCK_COUNT << '\n';

    if (received_blocks != TEST_BLOCK_COUNT || !received_audio) {
        std::cerr << "Windows audio backend test failed.\n";
        return 1;
    }

    std::cout << "Backend workflow passed. Confirm that the tone was audible.\n";
    return 0;
}
