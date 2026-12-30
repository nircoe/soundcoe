#include <core/fail_point.hpp>

#if SOUNDCOE_FAIL_POINTS

    #include <functional>
    #include <map>
    #include <mutex>
    #include <string>

namespace soundcoe
{
    namespace internal
    {
        namespace
        {
            // Tests arm points while the audio thread makes OpenAL calls
            std::mutex g_mutex;
            // Calls left before each point fires. 0 means disarmed.
            std::map<std::string, int, std::less<>> g_countdowns;
        } // namespace

        bool should_fail(std::string_view point)
        {
            std::scoped_lock lock(g_mutex);
            const auto it = g_countdowns.find(point);
            if (it == g_countdowns.end() || it->second <= 0) return false;

            return --it->second == 0;
        }

        void arm_fail_point(std::string_view point, int nth_call)
        {
            std::scoped_lock lock(g_mutex);
            g_countdowns.insert_or_assign(std::string(point), nth_call);
        }

        bool is_armed(std::string_view point)
        {
            std::scoped_lock lock(g_mutex);
            const auto it = g_countdowns.find(point);
            return it != g_countdowns.end() && it->second > 0;
        }

        void disarm_fail_points()
        {
            std::scoped_lock lock(g_mutex);
            g_countdowns.clear();
        }
    } // namespace internal
} // namespace soundcoe

#endif
