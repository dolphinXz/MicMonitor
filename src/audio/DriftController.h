#pragma once

#include <cstddef>

namespace micmonitor {

// Proportional feedback controller that nudges the capture-side resampling
// ratio to keep the ring buffer near its target fill level, compensating for
// clock drift between the capture and render endpoints.
//
// The correction is bounded to a pitch change small enough to be inaudible
// (<= 0.1% ~ 1.7 cents). Pure math, no Windows dependencies; unit tested.
class DriftController {
public:
    struct Config {
        double maxCorrection = 0.001; // ±0.1%
        double smoothing = 0.05;      // low-pass factor per update
    };

    void Init(size_t targetFrames) noexcept;
    void Reset() noexcept;

    // levelFrames: current buffered frames. Returns the multiplier applied to
    // the converter's source-frames-per-output-frame ratio (1.0 = neutral).
    double Update(size_t levelFrames) noexcept;

    double Factor() const noexcept { return factor_; }
    double Correction() const noexcept { return factor_ - 1.0; }
    size_t TargetFrames() const noexcept { return targetFrames_; }

private:
    Config config_{};
    size_t targetFrames_ = 1;
    double factor_ = 1.0;
};

} // namespace micmonitor
