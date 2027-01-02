#pragma once

#include <soundcoe/core/error.hpp>
#include <soundcoe/resources/audio_data.hpp>
#include <AL/al.h>
#include <expected>
#include <string>

namespace soundcoe
{
    namespace internal
    {
        class sound_buffer
        {
            std::string m_filename;
            ALuint m_buffer_id = 0;
            ALenum m_format = 0;
            ALsizei m_size = 0;
            ALsizei m_sample_rate = 0;
            ALfloat m_duration = 0.0f;

            sound_buffer(ALuint buffer_id, const std::string &key, const audio_data &audio_data_);

            void delete_buffer();

        public:
            ~sound_buffer();

            sound_buffer(const sound_buffer &) = delete;
            sound_buffer &operator=(const sound_buffer &) = delete;
            sound_buffer(sound_buffer &&other) noexcept;
            sound_buffer &operator=(sound_buffer &&other) noexcept;

            [[nodiscard]] static std::expected<sound_buffer, error> create(const std::string &key,
                                                                           const audio_data &audio_data_);

            [[nodiscard]] ALuint get_buffer_id() const noexcept;
            [[nodiscard]] ALenum get_format() const noexcept;
            [[nodiscard]] ALsizei get_size() const noexcept;
            [[nodiscard]] ALsizei get_sample_rate() const noexcept;
            [[nodiscard]] ALfloat get_duration() const noexcept;
            [[nodiscard]] const std::string &get_filename() const noexcept;
        };
    } // namespace internal
} // namespace soundcoe
