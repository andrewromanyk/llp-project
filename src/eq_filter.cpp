#include "eq_filter.hpp"

#include <cmath>
#include <numbers>

bool EqBand::init(double sample_rate, double center_hz, double gain_db, double q) {
  initialized_ = false;

  if (sample_rate <= 0.0 || center_hz <= 0.0 ||
      center_hz >= sample_rate * 0.5 || q <= 0.0 || gain_db == 0.0) {
    return false;
  }

  constexpr double pi = std::numbers::pi;
  const double omega = 2.0 * pi * center_hz / sample_rate;
  const double cosine = std::cos(omega);
  const double sine = std::sin(omega);
  const double amplitude = std::pow(10.0, gain_db / 40.0);
  const double alpha = sine / (2.0 * q);
  const double a0 = 1.0 + alpha / amplitude;

  b0_ = (1.0 + alpha * amplitude) / a0;
  b1_ = (-2.0 * cosine) / a0;
  b2_ = (1.0 - alpha * amplitude) / a0;
  a1_ = (-2.0 * cosine) / a0;
  a2_ = (1.0 - alpha / amplitude) / a0;

  // Filter state is deliberately preserved so coefficient changes
  // (e.g. dragging a gain slider) stay click-free.
  initialized_ = true;

  return true;
}

void EqBand::reset() {
  left_z1_ = 0.0;
  left_z2_ = 0.0;
  right_z1_ = 0.0;
  right_z2_ = 0.0;
}

void EqBand::process(float &left, float &right) {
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
