#pragma once

#include <soundcoe/core/error.hpp>
#include <soundcoe/core/types.hpp>
#include <AL/al.h>
#include <AL/alc.h>
#include <expected>
#include <string>
#include <string_view>
#include <system_error>

namespace soundcoe
{
    namespace internal
    {
        namespace error_handler
        {
            [[nodiscard]] error make_error(error_code code, const std::string &message);

            [[nodiscard]] std::string get_openal_error_as_string(ALenum al_error);
            [[nodiscard]] error make_openal_error(std::string_view operation, ALenum al_error);
            [[nodiscard]] std::expected<void, error> check_openal_error(std::string_view operation);

            [[nodiscard]] std::string get_alc_error_as_string(ALCenum alc_error);
            [[nodiscard]] error make_alc_error(std::string_view operation, ALCenum alc_error);
            // For a call that failed without setting an ALC error
            [[nodiscard]] error make_alc_failure(std::string_view operation);
            [[nodiscard]] std::expected<void, error> check_alc_error(ALCdevice *device, std::string_view operation);

            [[nodiscard]] error make_audio_decode_error(const std::string &filename,
                                                        audio_format format,
                                                        audio_decoder_operation operation);
            [[nodiscard]] error make_filesystem_error(const std::string &method,
                                                      const std::string &path,
                                                      std::error_code ec);
        } // namespace error_handler
    } // namespace internal
} // namespace soundcoe
