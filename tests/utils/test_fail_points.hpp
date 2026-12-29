#pragma once

#include <core/fail_point.hpp>
#include <string_view>

// Arms a fail point for the guard's scope. Disarms every point on exit.
class fail_point_guard
{
public:
    fail_point_guard(std::string_view point, int nth_call) { soundcoe::internal::arm_fail_point(point, nth_call); }

    ~fail_point_guard() { soundcoe::internal::disarm_fail_points(); }

    fail_point_guard(const fail_point_guard &) = delete;
    fail_point_guard &operator=(const fail_point_guard &) = delete;
};
