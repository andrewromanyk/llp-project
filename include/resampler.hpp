
#pragma once

#include "events.hpp"
#include "low_pass_filter.hpp"

#include <array>
#include <cstddef>
#include <cstdint>

enum class InterpolationMode { Linear, Hermite };

class Resampler {
public:
  static constexpr size_t BUFFER_CAPACITY = 16384;

  bool init(uint32_t source_rate, uint32_t target_rate,
            InterpolationMode mode = InterpolationMode::Hermite);

  void reset();

  bool process(const AudioFrame *input, size_t input_frames,
               size_t &input_consumed, AudioFrame *output,
               size_t output_capacity, size_t &output_produced);

private:
  std::array<AudioFrame, BUFFER_CAPACITY> buffer_{};

  size_t read_index_ = 0;
  size_t buffered_frames_ = 0;

  double source_position_ = 0.0;
  double source_step_ = 1.0;

  uint32_t source_rate_ = 0;
  uint32_t target_rate_ = 0;

  InterpolationMode mode_ = InterpolationMode::Hermite;

  LowPassFilter filter_;
  bool filter_enabled_ = false;
  bool initialized_ = false;

  bool push_frame(const AudioFrame &frame);
  AudioFrame get_frame(long long index) const;

  float interpolate_linear(double position, bool right) const;
  float interpolate_hermite(double position, bool right) const;

  void discard_old_frames();
};
