// Unit tests for the clock-drift feedback controller.

#include "audio/DriftController.h"

#include <cmath>
#include <cstdio>

namespace {

int g_failures = 0;

void Check(bool condition, const char* name)
{
    if (condition) {
        std::printf("[ OK ] %s\n", name);
    } else {
        ++g_failures;
        std::printf("[FAIL] %s\n", name);
    }
}

} // namespace

int main()
{
    using micmonitor::DriftController;

    DriftController controller;
    controller.Init(1920);

    Check(controller.TargetFrames() == 1920, "init stores the target level");
    Check(controller.Factor() == 1.0, "init leaves the factor neutral");
    Check(std::fabs(controller.Update(1920) - 1.0) < 1e-12,
          "level at target keeps the factor neutral");

    // Sustained overfill pushes the factor up and saturates at +0.1%.
    double factor = 1.0;
    for (int i = 0; i < 5000; ++i) {
        factor = controller.Update(3840);
    }
    Check(factor > 1.0, "overfilled ring increases the factor");
    Check(factor <= 1.001 + 1e-12, "correction never exceeds +0.1%");
    Check(std::fabs(factor - 1.001) < 1e-9, "positive correction saturates near the bound");

    // Sustained underfill pushes it down and saturates at -0.1%.
    controller.Init(1920);
    for (int i = 0; i < 5000; ++i) {
        factor = controller.Update(0);
    }
    Check(factor < 1.0, "empty ring decreases the factor");
    Check(factor >= 0.999 - 1e-12, "correction never goes below -0.1%");
    Check(std::fabs(factor - 0.999) < 1e-9, "negative correction saturates near the bound");

    // Returning to the target relaxes the correction back toward neutral.
    controller.Init(1000);
    for (int i = 0; i < 2000; ++i) {
        controller.Update(2000);
    }
    Check(controller.Factor() > 1.0, "large error raises the factor");
    for (int i = 0; i < 20000; ++i) {
        factor = controller.Update(1000);
    }
    Check(std::fabs(factor - 1.0) < 1e-4,
          "sustained target level converges back to neutral");

    // Extreme inputs stay bounded and finite.
    controller.Init(100);
    Check(controller.Update(1000000) <= 1.001 + 1e-12, "huge overfill is bounded");
    Check(controller.Update(0) >= 0.999 - 1e-12, "empty ring is bounded");
    Check(std::isfinite(controller.Update(1)), "output stays finite");

    controller.Reset();
    Check(controller.Factor() == 1.0, "reset returns to neutral");

    // Zero target is normalized so the error term cannot divide by zero.
    DriftController zeroTarget;
    zeroTarget.Init(0);
    Check(zeroTarget.TargetFrames() == 1, "zero target is normalized");
    Check(std::isfinite(zeroTarget.Update(0)), "zero target yields finite factor");

    if (g_failures == 0) {
        std::printf("\nAll drift controller tests passed.\n");
        return 0;
    }
    std::printf("\n%d drift controller test(s) failed.\n", g_failures);
    return 1;
}
