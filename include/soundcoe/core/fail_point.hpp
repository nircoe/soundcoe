#pragma once

#include <soundcoe_config.hpp>

namespace soundcoe
{
    namespace internal
    {
        enum class fail_point
        {
            al_get_error,
            alc_get_error,
            alc_open_device,
            alc_create_context,
            alc_make_context_current,
            alc_close_device,
            executable_path,
            count
        };

#if SOUNDCOE_FAIL_POINTS
        [[nodiscard]] bool should_fail(fail_point point);
        // Fails the nth call to should_fail(point) from now, once.
        void arm_fail_point(fail_point point, int nth_call);
        void disarm_fail_points();
#else
        // Always false outside test builds, so the compiler drops every check.
        [[nodiscard]] constexpr bool should_fail(fail_point)
        {
            return false;
        }
#endif
    } // namespace internal
} // namespace soundcoe
