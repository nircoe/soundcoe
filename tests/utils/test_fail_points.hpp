#pragma once

#include <soundcoe/core/fail_point.hpp>

// Arms a fail point for the guard's scope. Disarms every point on exit.
class fail_point_guard
{
public:
    fail_point_guard(soundcoe::internal::fail_point point, int nth_call)
    {
        soundcoe::internal::arm_fail_point(point, nth_call);
    }

    ~fail_point_guard() { soundcoe::internal::disarm_fail_points(); }

    fail_point_guard(const fail_point_guard &) = delete;
    fail_point_guard &operator=(const fail_point_guard &) = delete;
};

// Runs the scenario with the point armed for call 1, 2, 3 and so on until a run succeeds, meaning the
// point is not reached that many times. The scenario returns true when nothing failed. Returns how many
// runs failed.
template <typename scenario> [[nodiscard]] int sweep_fail_point(soundcoe::internal::fail_point point, scenario &&run)
{
    constexpr int MAX_CALLS = 200;

    int failed_runs = 0;
    for (int nth_call = 1; nth_call <= MAX_CALLS; ++nth_call)
    {
        soundcoe::internal::arm_fail_point(point, nth_call);
        const bool succeeded = run();
        soundcoe::internal::disarm_fail_points();

        if (succeeded) break;
        ++failed_runs;
    }
    return failed_runs;
}
