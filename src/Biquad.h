#pragma once
#include <cmath>
#include <algorithm>

class Biquad {
public:
    float b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0;
    float z1 = 0, z2 = 0;

    void setPeaking(float freq, float gainDB, float Q, float sampleRate) {
        float A = std::pow(10.0f, gainDB / 40.0f);
        float w0 = 2.0f * 3.14159265f * freq / sampleRate;
        float alpha = std::sin(w0) / (2.0f * Q);

        float b0_ = 1 + alpha * A;
        float b1_ = -2 * std::cos(w0);
        float b2_ = 1 - alpha * A;
        float a0_ = 1 + alpha / A;
        float a1_ = -2 * std::cos(w0);
        float a2_ = 1 - alpha / A;

        b0 = b0_ / a0_; b1 = b1_ / a0_; b2 = b2_ / a0_;
        a1 = a1_ / a0_; a2 = a2_ / a0_;
    }

    void setLowShelf(float freq, float gainDB, float Q, float sampleRate) {
        float A = std::pow(10.0f, gainDB / 40.0f);
        float w0 = 2.0f * 3.14159265f * freq / sampleRate;
        float alpha = std::sin(w0) / (2.0f * Q);
        float cw = std::cos(w0);
        float beta = std::sqrt(A) / Q;

        float b0_ = A * ((A + 1) - (A - 1) * cw + beta * std::sqrt(A));
        float b1_ = 2 * A * ((A - 1) - (A + 1) * cw);
        float b2_ = A * ((A + 1) - (A - 1) * cw - beta * std::sqrt(A));
        float a0_ = (A + 1) + (A - 1) * cw + beta * std::sqrt(A);
        float a1_ = -2 * ((A - 1) + (A + 1) * cw);
        float a2_ = (A + 1) + (A - 1) * cw - beta * std::sqrt(A);

        b0 = b0_ / a0_; b1 = b1_ / a0_; b2 = b2_ / a0_;
        a1 = a1_ / a0_; a2 = a2_ / a0_;
    }

    void setHighShelf(float freq, float gainDB, float Q, float sampleRate) {
        float A = std::pow(10.0f, gainDB / 40.0f);
        float w0 = 2.0f * 3.14159265f * freq / sampleRate;
        float alpha = std::sin(w0) / (2.0f * Q);
        float cw = std::cos(w0);
        float beta = std::sqrt(A) / Q;

        float b0_ = A * ((A + 1) + (A - 1) * cw + beta * std::sqrt(A));
        float b1_ = -2 * A * ((A - 1) + (A + 1) * cw);
        float b2_ = A * ((A + 1) + (A - 1) * cw - beta * std::sqrt(A));
        float a0_ = (A + 1) - (A - 1) * cw + beta * std::sqrt(A);
        float a1_ = 2 * ((A - 1) - (A + 1) * cw);
        float a2_ = (A + 1) - (A - 1) * cw - beta * std::sqrt(A);

        b0 = b0_ / a0_; b1 = b1_ / a0_; b2 = b2_ / a0_;
        a1 = a1_ / a0_; a2 = a2_ / a0_;
    }

    float process(float in) {
        float out = b0 * in + z1;
        z1 = b1 * in - a1 * out + z2;
        z2 = b2 * in - a2 * out;
        return out;
    }

    void reset() { z1 = z2 = 0; }
};