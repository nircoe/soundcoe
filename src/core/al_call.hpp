#pragma once

#include <soundcoe/core/error.hpp>
#include <soundcoe/core/error_handler.hpp>
#include <AL/al.h>
#include <AL/alc.h>
#include <core/fail_point.hpp>
#include <expected>
#include <string_view>
#include <type_traits>

namespace soundcoe
{
    namespace internal
    {
        // Every OpenAL and ALC call goes through these. The name is the call's error text and its fail point, so
        // it must be unique. An armed fail point skips the real call.

        // Out parameters are only valid on success.
        template <typename function, typename... arguments>
        [[nodiscard]] std::expected<std::invoke_result_t<function, arguments...>, error> al_call(std::string_view name,
                                                                                                 function function_,
                                                                                                 arguments... args)
        {
            if (should_fail(name)) return std::unexpected(error_handler::make_openal_error(name, AL_INVALID_OPERATION));

            if constexpr (std::is_void_v<std::invoke_result_t<function, arguments...>>)
            {
                function_(args...);
                if (auto r = error_handler::check_openal_error(name); !r) return std::unexpected(r.error());
                return {};
            }
            else
            {
                const auto value = function_(args...);
                if (auto r = error_handler::check_openal_error(name); !r) return std::unexpected(r.error());
                return value;
            }
        }

        // A null or false result is a failure, with or without an ALC error. The device is not queried after a
        // successful call with a result, since it may be the one that was just closed.
        template <typename function, typename... arguments>
        [[nodiscard]] std::expected<std::invoke_result_t<function, arguments...>, error> alc_call(ALCdevice *device,
                                                                                                  std::string_view name,
                                                                                                  function function_,
                                                                                                  arguments... args)
        {
            if (should_fail(name)) return std::unexpected(error_handler::make_alc_error(name, ALC_INVALID_VALUE));

            if constexpr (std::is_void_v<std::invoke_result_t<function, arguments...>>)
            {
                function_(args...);
                if (auto r = error_handler::check_alc_error(device, name); !r) return std::unexpected(r.error());
                return {};
            }
            else
            {
                const auto value = function_(args...);
                if (value) return value;

                if (auto r = error_handler::check_alc_error(device, name); !r) return std::unexpected(r.error());
                return std::unexpected(error_handler::make_alc_failure(name));
            }
        }

        // No current context is a normal answer here, so a null result is not an error.
        [[nodiscard]] inline std::expected<ALCcontext *, error> alc_current_context(std::string_view name)
        {
            if (should_fail(name)) return std::unexpected(error_handler::make_alc_error(name, ALC_INVALID_VALUE));

            return alcGetCurrentContext();
        }
    } // namespace internal
} // namespace soundcoe
