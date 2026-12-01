#include "audio_device.hpp"
#include "events.hpp"
#include "resampler.hpp"
#include "ui.hpp"
#include "wav_decoder.hpp"

#include <atomic>
#include <chrono>
#include <cstddef>
#include <iostream>
#include <print>
#include <string>
#include <thread>
#include <vector>

int main() {
  constexpr uint32_t OUTPUT_SAMPLE_RATE = 48000;

  WavData wav;

  if (!WavDecoder::load("audios/sine-44100hz.wav", wav)) {
    std::cerr << "Failed to load WAV file.\n";
    return 1;
  }

  std::cout << "WAV loaded successfully.\n";
  std::cout << "Sample rate: " << wav.sample_rate << '\n';
  std::cout << "Channels: " << wav.channels << '\n';
  std::cout << "Frames: " << wav.frames.size() << '\n';

  Resampler resampler;

  if (!resampler.init(wav.sample_rate, OUTPUT_SAMPLE_RATE,
                      InterpolationMode::Hermite)) {
    std::cerr << "Failed to initialize resampler.\n";
    return 1;
  }

  std::cout << "Resampler initialized.\n";

  rigtorp::SPSCQueue<AudioEvent> audio_queue(16);
  rigtorp::SPSCQueue<VisualEvent> visual_queue(16);

  AudioDevice audio_device;

  if (!audio_device.init(OUTPUT_SAMPLE_RATE, AUDIO_BLOCK_FRAMES)) {
    std::cerr << "Failed to initialize audio device.\n";
    return 1;
  }

  std::cout << "Audio device initialized.\n";

  audio_device.start(audio_queue, visual_queue);

  std::cout << "Audio playback started.\n";

  size_t input_position = 0;

  std::vector<AudioFrame> resampled_buffer(AUDIO_BLOCK_FRAMES);

  AudioEvent output_event;

  size_t event_fill = 0;

  while (input_position < wav.frames.size()) {

    size_t input_consumed = 0;
    size_t output_produced = 0;

    const size_t remaining_input = wav.frames.size() - input_position;

    if (!resampler.process(wav.frames.data() + input_position, remaining_input,
                           input_consumed, resampled_buffer.data(),
                           resampled_buffer.size(), output_produced)) {

      std::cerr << "Resampling failed.\n";
      break;
    }

    input_position += input_consumed;

    for (size_t i = 0; i < output_produced; ++i) {

      output_event.frames[event_fill] = resampled_buffer[i];

      ++event_fill;

      if (event_fill == AUDIO_BLOCK_FRAMES) {

        while (!audio_queue.try_push(output_event)) {
          std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }

        event_fill = 0;
      }
    }

    if (input_consumed == 0 && output_produced == 0) {
      std::cerr << "Resampler needs more input or cannot progress.\n";
      break;
    }
  }

  if (event_fill > 0) {

    for (size_t i = event_fill; i < AUDIO_BLOCK_FRAMES; ++i) {
      output_event.frames[i] = AudioFrame{};
    }

    while (!audio_queue.try_push(output_event)) {
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
  }

  const double duration_seconds = static_cast<double>(wav.frames.size()) /
                                  static_cast<double>(wav.sample_rate);

  std::this_thread::sleep_for(
      std::chrono::duration<double>(duration_seconds + 1.0));

  audio_device.stop();

  std::cout << "Playback finished.\n";

  return 0;
}
