#include <soundcoe/resources/sound_buffer.hpp>
#include <soundcoe/core/error_handler.hpp>
#include <soundcoe_config.hpp>
#include <core/al_call.hpp>
#include <utility>

#if SOUNDCOE_LOGGING
    #include <logcoe.hpp>
#endif

namespace soundcoe
{
    namespace internal
    {
        std::expected<void, error> sound_buffer::generate_buffer(const void *data)
        {
            auto result = al_call("Generate buffer", alGenBuffers, 1, &m_buffer_id);
            if (result)
                result = al_call("Buffer Data", alBufferData, m_buffer_id, m_format, data, m_size, m_sample_rate);

            // The check after the generate can fail on an earlier error, with the id already made
            if (!result && m_buffer_id != 0)
            {
                if (auto deleted = al_call("Delete Unfilled Buffer", alDeleteBuffers, 1, &m_buffer_id); !deleted)
                    logcoe::warning("sound_buffer::generate_buffer: Failed to delete the buffer: " +
                                    deleted.error().message);
                m_buffer_id = 0;
            }

            return result;
        }

        sound_buffer::sound_buffer() { }

        sound_buffer::~sound_buffer()
        {
            unload();
        }

        sound_buffer::sound_buffer(sound_buffer &&other) noexcept
            : m_filename(std::move(other.m_filename)), m_buffer_id(std::exchange(other.m_buffer_id, 0)),
              m_format(std::exchange(other.m_format, AL_NONE)), m_size(std::exchange(other.m_size, 0)),
              m_sample_rate(std::exchange(other.m_sample_rate, 0)), m_duration(std::exchange(other.m_duration, 0.0f)),
              m_loaded(std::exchange(other.m_loaded, false))
        {
        }

        sound_buffer &sound_buffer::operator=(sound_buffer &&other) noexcept
        {
            if (this == &other) return *this;

            unload();

            m_buffer_id = std::exchange(other.m_buffer_id, 0);
            m_filename = std::move(other.m_filename);
            m_loaded = std::exchange(other.m_loaded, false);
            m_format = std::exchange(other.m_format, AL_NONE);
            m_size = std::exchange(other.m_size, 0);
            m_sample_rate = std::exchange(other.m_sample_rate, 0);
            m_duration = std::exchange(other.m_duration, 0.0f);

            return *this;
        }

        std::expected<void, error> sound_buffer::load(const std::string &key, const audio_data &audio_data_)
        {
            unload();

            m_filename = key;
            m_format = audio_data_.get_openal_format();
            m_size = audio_data_.get_pcm_data_size();
            m_sample_rate = audio_data_.get_sample_rate();
            m_duration = audio_data_.get_duration();

            if (auto r = generate_buffer(audio_data_.get_pcm_data()); !r) return r;

            m_loaded = true;
            logcoe::info("sound_buffer::load: sound_buffer loaded successfully");
            return {};
        }

        std::expected<void, error> sound_buffer::load_from_memory(const void *data,
                                                                  ALenum format,
                                                                  ALsizei size,
                                                                  ALsizei sample_rate)
        {
            unload();

            m_format = format;
            m_size = size;
            m_sample_rate = sample_rate;

            float bytes_per_sample;
            switch (m_format)
            {
                case AL_FORMAT_MONO8:
                    bytes_per_sample = 1.0f;
                    break;
                case AL_FORMAT_MONO16:
                    bytes_per_sample = 2.0f;
                    break;
                case AL_FORMAT_STEREO8:
                    bytes_per_sample = 2.0f;
                    break;
                case AL_FORMAT_STEREO16:
                    bytes_per_sample = 4.0f;
                    break;
                default:
                    bytes_per_sample = 0.0f;
                    break;
            }
            if (bytes_per_sample == 0.0f)
                return std::unexpected(error_handler::make_error(
                    error_code::invalid_argument, "sound_buffer::load_from_memory: Unsupported ALenum format"));
            m_duration = m_size / (bytes_per_sample * m_sample_rate);

            if (auto r = generate_buffer(data); !r) return r;

            m_loaded = true;
            logcoe::info("sound_buffer::load_from_memory: sound_buffer loaded successfully");
            return {};
        }

        void sound_buffer::unload()
        {
            if (!m_loaded || !m_buffer_id) return;

            if (auto r = al_call("Unload Buffer", alDeleteBuffers, 1, &m_buffer_id); !r)
                logcoe::warning("sound_buffer::unload: Failed to delete the buffer: " + r.error().message);
            m_buffer_id = 0;
            m_loaded = false;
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

        bool sound_buffer::is_loaded() const noexcept
        {
            return m_loaded;
        }

        bool sound_buffer::is_streaming() const noexcept
        {
            return m_stream;
        }

        const std::string &sound_buffer::get_filename() const noexcept
        {
            return m_filename;
        }
    } // namespace internal
} // namespace soundcoe
