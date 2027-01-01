#pragma once

#include <soundcoe/core/types.hpp>
#include <soundcoe_config.hpp>
#include <string_view>
#include <utility>

#if SOUNDCOE_LOGGING
    #include <logcoe.hpp>
#endif

namespace soundcoe
{
    namespace internal
    {
#if SOUNDCOE_LOGGING
        [[nodiscard]] constexpr logcoe::log_level to_logger_level(log_level level)
        {
            switch (level)
            {
                case log_level::debug:
                    return logcoe::log_level::debug;
                case log_level::info:
                    return logcoe::log_level::info;
                case log_level::warning:
                    return logcoe::log_level::warning;
                case log_level::error:
                    return logcoe::log_level::error;
                case log_level::none:
                    return logcoe::log_level::none;
            }
            std::unreachable();
        }

        [[nodiscard]] inline logcoe::logger &get_logger()
        {
            // Never deleted, so destructors can still log while the program exits
            static logcoe::logger &s_logger = []() -> logcoe::logger &
            {
                auto *logger = new logcoe::logger("soundcoe");
                logger->set_log_level(to_logger_level(log_level::warning));
                return *logger;
            }();
            return s_logger;
        }
#else
        [[nodiscard]] constexpr log_level to_logger_level(log_level level)
        {
            return level;
        }

        struct null_logger
        {
            void debug(std::string_view) { }
            void info(std::string_view) { }
            void warning(std::string_view) { }
            void error(std::string_view) { }
            void set_log_level(log_level) { }
        };

        [[nodiscard]] inline null_logger get_logger()
        {
            return {};
        }
#endif
    } // namespace internal
} // namespace soundcoe
