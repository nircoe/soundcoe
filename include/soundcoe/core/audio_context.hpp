#pragma once

#include <soundcoe/core/error.hpp>
#include <AL/alc.h>
#include <cstddef>
#include <expected>
#include <string>

namespace soundcoe
{
    namespace internal
    {
        class audio_context
        {
            ALCdevice *m_device = nullptr;
            ALCcontext *m_context = nullptr;

            explicit audio_context(ALCdevice *device);

        public:
            ~audio_context();

            audio_context(const audio_context &) = delete;
            audio_context &operator=(const audio_context &) = delete;
            audio_context(audio_context &&other) noexcept;
            audio_context &operator=(audio_context &&) = delete;

            [[nodiscard]] static std::expected<audio_context, error> create(std::size_t max_sources,
                                                                            const std::string &device_name = "");

            [[nodiscard]] ALCdevice *get_device() const;
            [[nodiscard]] ALCcontext *get_context() const;
        };
    } // namespace internal
} // namespace soundcoe
