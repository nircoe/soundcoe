#include <soundcoe/core/fail_point.hpp>

#if SOUNDCOE_FAIL_POINTS

    #include <array>
    #include <atomic>
    #include <cstddef>
    #include <utility>

namespace soundcoe
{
    namespace internal
    {
        namespace
        {
            // Calls left before each point fires. 0 means disarmed. Atomic because the OpenAL calls come from
            // classes with separate mutexes.
            std::array<std::atomic<int>, std::to_underlying(fail_point::count)> g_countdowns{};
        } // namespace

        bool should_fail(fail_point point)
        {
            auto &countdown = g_countdowns[static_cast<std::size_t>(point)];
            int current = countdown.load();
            while (current > 0)
            {
                if (countdown.compare_exchange_weak(current, current - 1)) return current == 1;
            }
            return false;
        }

        void arm_fail_point(fail_point point, int nth_call)
        {
            g_countdowns[static_cast<std::size_t>(point)].store(nth_call);
        }

        void disarm_fail_points()
        {
            for (auto &countdown : g_countdowns)
                countdown.store(0);
        }
    } // namespace internal
} // namespace soundcoe

#endif
