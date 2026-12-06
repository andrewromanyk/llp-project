
#include "low_pass_filter.hpp"

#include <cmath>
#include <numbers>

bool LowPassFilter::init(double sample_rate, double cutoff_hz, double q) {
  initialized_ = false;

  if (sample_rate <= 0.0 || cutoff_hz <= 0.0 ||
      cutoff_hz >= sample_rate * 0.5 || q <= 0.0) {
    return false;
  }

  constexpr double pi = std::numbers::pi;
  const double omega = 2.0 * pi * cutoff_hz / sample_rate;
  const double cosine = std::cos(omega);
  const double sine = std::sin(omega);
  const double alpha = sine / (2.0 * q);
  const double a0 = 1.0 + alpha;

  b0_ = ((1.0 - cosine) * 0.5) / a0;
  b1_ = (1.0 - cosine) / a0;
  b2_ = ((1.0 - cosine) * 0.5) / a0;
  a1_ = (-2.0 * cosine) / a0;
  a2_ = (1.0 - alpha) / a0;

  // Filter state is deliberately preserved so coefficient changes
  // (e.g. dragging the cutoff slider) stay click-free.
  // Callers that need a clean state call reset() themselves.
  initialized_ = true;

  return true;
}

void LowPassFilter::reset() {
  left_z1_ = 0.0;
  left_z2_ = 0.0;
  right_z1_ = 0.0;
  right_z2_ = 0.0;
}

void LowPassFilter::process(float &left, float &right) {
  if (!initialized_) {
    return;
  }

  const double left_input = left;
  const double left_output = b0_ * left_input + left_z1_;
  left_z1_ = b1_ * left_input - a1_ * left_output + left_z2_;
  left_z2_ = b2_ * left_input - a2_ * left_output;

  const double right_input = right;
  const double right_output = b0_ * right_input + right_z1_;
  right_z1_ = b1_ * right_input - a1_ * right_output + right_z2_;
  right_z2_ = b2_ * right_input - a2_ * right_output;

  left = static_cast<float>(left_output);
  right = static_cast<float>(right_output);
}
