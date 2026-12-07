#pragma once

// One parametric EQ band: RBJ peaking biquad with fixed center frequency.
class EqBand {
public:
    bool init(double sample_rate, double center_hz, double gain_db, double q);
    void reset();

    void process(float &left, float &right);

private:
    double b0_ = 1.0;
    double b1_ = 0.0;
    double b2_ = 0.0;
    double a1_ = 0.0;
    double a2_ = 0.0;

    double left_z1_ = 0.0;
    double left_z2_ = 0.0;
    double right_z1_ = 0.0;
    double right_z2_ = 0.0;

    bool initialized_ = false;
};
