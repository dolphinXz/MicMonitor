#include "audio/DriftController.h"

namespace micmonitor {

void DriftController::Init(size_t targetFrames) noexcept
{
    targetFrames_ = targetFrames > 0 ? targetFrames : 1;
    Reset();
}

void DriftController::Reset() noexcept
{
    factor_ = 1.0;
}

double DriftController::Update(size_t levelFrames) noexcept
{
    const double target = static_cast<double>(targetFrames_);
    const double error = static_cast<double>(levelFrames) - target;

    // Ring above target -> increase frames-per-output-frame (produce fewer
    // frames) so the consumer drains it; below target -> the opposite.
    double desired = 1.0 + config_.maxCorrection * (error / target);

    const double maxFactor = 1.0 + config_.maxCorrection;
    const double minFactor = 1.0 - config_.maxCorrection;
    if (desired > maxFactor) {
        desired = maxFactor;
    }
    if (desired < minFactor) {
        desired = minFactor;
    }

    factor_ += (desired - factor_) * config_.smoothing;
    if (factor_ > maxFactor) {
        factor_ = maxFactor;
    }
    if (factor_ < minFactor) {
        factor_ = minFactor;
    }
    return factor_;
}

} // namespace micmonitor
