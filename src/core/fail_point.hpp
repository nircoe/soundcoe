#pragma once

#include <soundcoe_config.hpp>
#include <string_view>

namespace soundcoe
{
    namespace internal
    {
#if SOUNDCOE_FAIL_POINTS
        [[nodiscard]] bool should_fail(std::string_view point);
        // Fails the nth call to should_fail(point) from now, once.
        void arm_fail_point(std::string_view point, int nth_call);
        // True while the point still has a failure to fire.
        [[nodiscard]] bool is_armed(std::string_view point);
        void disarm_fail_points();
#else
        // Always false outside test builds, so the compiler drops every check.
        [[nodiscard]] constexpr bool should_fail(std::string_view)
        {
            return false;
        }
#endif
    } // namespace internal
} // namespace soundcoe
