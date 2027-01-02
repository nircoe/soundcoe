#include <soundcoe/resources/sound_buffer.hpp>
#include <core/al_call.hpp>
#include <core/logger.hpp>
#include <utility>

namespace soundcoe
{
    namespace internal
    {
        sound_buffer::sound_buffer(ALuint buffer_id, const std::string &key, const audio_data &audio_data_)
            : m_filename(key), m_buffer_id(buffer_id), m_format(audio_data_.get_openal_format()),
              m_size(audio_data_.get_pcm_data_size()), m_sample_rate(audio_data_.get_sample_rate()),
              m_duration(audio_data_.get_duration())
        {
        }

        void sound_buffer::delete_buffer()
        {
            if (!m_buffer_id) return;

            if (auto r = al_call("Unload Buffer", alDeleteBuffers, 1, &m_buffer_id); !r)
                get_logger().warning("sound_buffer::delete_buffer: Failed to delete the buffer: " + r.error().message);
            m_buffer_id = 0;
        }

        sound_buffer::~sound_buffer()
        {
            delete_buffer();
        }

        sound_buffer::sound_buffer(sound_buffer &&other) noexcept
            : m_filename(std::move(other.m_filename)), m_buffer_id(std::exchange(other.m_buffer_id, 0)),
              m_format(std::exchange(other.m_format, AL_NONE)), m_size(std::exchange(other.m_size, 0)),
              m_sample_rate(std::exchange(other.m_sample_rate, 0)), m_duration(std::exchange(other.m_duration, 0.0f))
        {
        }

        sound_buffer &sound_buffer::operator=(sound_buffer &&other) noexcept
        {
            if (this == &other) return *this;

            delete_buffer();

            m_buffer_id = std::exchange(other.m_buffer_id, 0);
            m_filename = std::move(other.m_filename);
            m_format = std::exchange(other.m_format, AL_NONE);
            m_size = std::exchange(other.m_size, 0);
            m_sample_rate = std::exchange(other.m_sample_rate, 0);
            m_duration = std::exchange(other.m_duration, 0.0f);

            return *this;
        }

        std::expected<sound_buffer, error> sound_buffer::create(const std::string &key, const audio_data &audio_data_)
        {
            ALuint buffer_id = 0;
            if (auto r = al_call("Generate buffer", alGenBuffers, 1, &buffer_id); !r)
            {
                // The check after the generate can fail on an earlier error, with the id already made
                if (buffer_id != 0)
                {
                    if (auto deleted = al_call("Delete Unfilled Buffer", alDeleteBuffers, 1, &buffer_id); !deleted)
                        get_logger().warning("sound_buffer::create: Failed to delete the buffer: " +
                                             deleted.error().message);
                }
                return std::unexpected(r.error());
            }

            sound_buffer buffer(buffer_id, key, audio_data_);
            if (auto r = al_call("Buffer Data", alBufferData, buffer_id, buffer.m_format, audio_data_.get_pcm_data(),
                                 buffer.m_size, buffer.m_sample_rate);
                !r)
                return std::unexpected(r.error());

            get_logger().info("sound_buffer::create: sound_buffer created successfully");
            return buffer;
        }

        ALuint sound_buffer::get_buffer_id() const noexcept
        {
            return m_buffer_id;
        }

        ALenum sound_buffer::get_format() const noexcept
        {
            return m_format;
        }

        ALsizei sound_buffer::get_size() const noexcept
        {
            return m_size;
        }

        ALsizei sound_buffer::get_sample_rate() const noexcept
        {
            return m_sample_rate;
        }

        ALfloat sound_buffer::get_duration() const noexcept
        {
            return m_duration;
        }

        const std::string &sound_buffer::get_filename() const noexcept
        {
            return m_filename;
        }
    } // namespace internal
} // namespace soundcoe
