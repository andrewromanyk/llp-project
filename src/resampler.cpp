
#include "resampler.hpp"

#include <algorithm>
#include <cmath>

bool Resampler::init(uint32_t source_rate, uint32_t target_rate,
                     InterpolationMode mode) {
  initialized_ = false;

  if (source_rate == 0 || target_rate == 0) {
    return false;
  }

  source_rate_ = source_rate;
  target_rate_ = target_rate;
  mode_ = mode;

  source_step_ =
      static_cast<double>(source_rate_) / static_cast<double>(target_rate_);

  filter_enabled_ = source_rate_ > target_rate_;

  if (filter_enabled_) {
    const double cutoff = 0.45 * target_rate_;

    if (!filter_.init(source_rate_, cutoff)) {
      return false;
    }
  }

  reset();
  initialized_ = true;

  return true;
}

void Resampler::reset() {
  read_index_ = 0;
  buffered_frames_ = 0;
  source_position_ = 0.0;

  filter_.reset();
}

bool Resampler::push_frame(const AudioFrame &frame) {
  if (buffered_frames_ >= BUFFER_CAPACITY) {
    return false;
  }

  const size_t write_index = (read_index_ + buffered_frames_) % BUFFER_CAPACITY;

  buffer_[write_index] = frame;
  ++buffered_frames_;

  return true;
}

AudioFrame Resampler::get_frame(long long index) const {
  if (index < 0) {
    index = 0;
  }

  if (index >= static_cast<long long>(buffered_frames_)) {
    index = static_cast<long long>(buffered_frames_) - 1;
  }

  const size_t physical_index =
      (read_index_ + static_cast<size_t>(index)) % BUFFER_CAPACITY;

  return buffer_[physical_index];
}

float Resampler::interpolate_linear(double position, bool right) const {
  const auto a_index = static_cast<long long>(std::floor(position));

  const auto b_index = a_index + 1;

  const AudioFrame a = get_frame(a_index);
  const AudioFrame b = get_frame(b_index);

  const float a_value = right ? a.right : a.left;
  const float b_value = right ? b.right : b.left;

  const float t = static_cast<float>(position - static_cast<double>(a_index));

  return a_value * (1.0f - t) + b_value * t;
}

float Resampler::interpolate_hermite(double position, bool right) const {
  const auto b_index = static_cast<long long>(std::floor(position));

  const auto a_index = b_index - 1;
  const auto c_index = b_index + 1;
  const auto d_index = b_index + 2;

  const AudioFrame a_frame = get_frame(a_index);
  const AudioFrame b_frame = get_frame(b_index);
  const AudioFrame c_frame = get_frame(c_index);
  const AudioFrame d_frame = get_frame(d_index);

  const float a = right ? a_frame.right : a_frame.left;
  const float b = right ? b_frame.right : b_frame.left;
  const float c = right ? c_frame.right : c_frame.left;
  const float d = right ? d_frame.right : d_frame.left;

  const float t = static_cast<float>(position - static_cast<double>(b_index));

  const float c0 = b;
  const float c1 = (c - a) * 0.5f;
  const float c2 = a - (b * 2.5f) + (c * 2.0f) - (d * 0.5f);
  const float c3 = ((b - c) * 1.5f) + ((d - a) * 0.5f);

  return (((c3 * t + c2) * t + c1) * t) + c0;
}

void Resampler::discard_old_frames() {
  if (buffered_frames_ <= 2) {
    return;
  }

  long long discard_count =
      static_cast<long long>(std::floor(source_position_)) - 2;

  if (discard_count <= 0) {
    return;
  }

  discard_count =
      std::min(discard_count, static_cast<long long>(buffered_frames_ - 2));

  const size_t count = static_cast<size_t>(discard_count);

  read_index_ = (read_index_ + count) % BUFFER_CAPACITY;
  buffered_frames_ -= count;

  source_position_ -= static_cast<double>(count);
}

bool Resampler::process(const AudioFrame *input, size_t input_frames,
                        size_t &input_consumed, AudioFrame *output,
                        size_t output_capacity, size_t &output_produced) {
  input_consumed = 0;
  output_produced = 0;

  if (!initialized_) {
    return false;
  }

  if ((input_frames > 0 && input == nullptr) ||
      (output_capacity > 0 && output == nullptr)) {
    return false;
  }

  while (input_consumed < input_frames && buffered_frames_ < BUFFER_CAPACITY) {

    AudioFrame frame = input[input_consumed];

    if (filter_enabled_) {
      filter_.process(frame.left, frame.right);
    }

    if (!push_frame(frame)) {
      break;
    }

    ++input_consumed;
  }

  const long long lookahead = mode_ == InterpolationMode::Hermite ? 2 : 1;

  while (output_produced < output_capacity && buffered_frames_ > 0) {

    const auto base_index =
        static_cast<long long>(std::floor(source_position_));

    if (base_index < 0 ||
        base_index + lookahead >= static_cast<long long>(buffered_frames_)) {
      break;
    }

    AudioFrame frame{};

    if (mode_ == InterpolationMode::Linear) {
      frame.left = interpolate_linear(source_position_, false);

      frame.right = interpolate_linear(source_position_, true);
    } else {
      frame.left = interpolate_hermite(source_position_, false);

      frame.right = interpolate_hermite(source_position_, true);
    }

    output[output_produced] = frame;
    ++output_produced;

    source_position_ += source_step_;
  }

  discard_old_frames();

  return true;
}
