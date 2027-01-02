#include <soundcoe/resources/sound_source.hpp>
#include <soundcoe/core/error_handler.hpp>
#include <core/al_call.hpp>
#include <core/logger.hpp>
#include <expected>
#include <format>
#include <string_view>
#include <utility>

namespace soundcoe
{
    namespace internal
    {
        namespace
        {
            [[nodiscard]] std::unexpected<error> not_created(std::string_view method)
            {
                return std::unexpected(error_handler::make_error(
                    error_code::invalid_state, std::format("sound_source::{}: sound_source not created", method)));
            }
        } // namespace

        sound_source::sound_source() : m_position(vec3::zero()), m_velocity(vec3::zero()) { }

        sound_source::sound_source(sound_source &&other) noexcept
            : m_source_id(std::exchange(other.m_source_id, 0)), m_volume(std::exchange(other.m_volume, 1.0f)),
              m_pitch(std::exchange(other.m_pitch, 1.0f)), m_position(std::exchange(other.m_position, vec3::zero())),
              m_velocity(std::exchange(other.m_velocity, vec3::zero())),
              m_looping(std::exchange(other.m_looping, AL_FALSE)), m_created(std::exchange(other.m_created, false))
        {
        }

        sound_source &sound_source::operator=(sound_source &&other) noexcept
        {
            if (this == &other) return *this;

            if (auto r = destroy(); !r)
                get_logger().warning("sound_source::operator=: Failed to destroy the previous source: " +
                                     r.error().message);

            m_source_id = std::exchange(other.m_source_id, 0);
            m_volume = std::exchange(other.m_volume, 1.0f);
            m_pitch = std::exchange(other.m_pitch, 1.0f);
            m_position = std::exchange(other.m_position, vec3::zero());
            m_velocity = std::exchange(other.m_velocity, vec3::zero());
            m_looping = std::exchange(other.m_looping, AL_FALSE);
            m_created = std::exchange(other.m_created, false);
            return *this;
        }

        sound_source::~sound_source()
        {
            if (auto r = destroy(); !r)
                get_logger().warning("sound_source::~sound_source: Failed to destroy the source: " + r.error().message);
        }

        std::expected<void, error> sound_source::create()
        {
            if (m_created)
            {
                get_logger().info("sound_source::create: sound_source is already created");
                return {};
            }

            auto result = al_call("Generate Source", alGenSources, 1, &m_source_id);
            if (!result)
            {
                // The check after the generate can fail on an earlier error, with the id already made
                if (m_source_id != 0)
                {
                    if (auto deleted = al_call("Delete Unchecked Source", alDeleteSources, 1, &m_source_id); !deleted)
                        get_logger().warning("sound_source::create: Failed to delete the source: " +
                                             deleted.error().message);
                    m_source_id = 0;
                }
                return result;
            }

            m_created = true;

            if (auto r = set_volume(1.0f); !r) return r;
            if (auto r = set_pitch(1.0f); !r) return r;
            if (auto r = set_looping(false); !r) return r;

            get_logger().info("sound_source::create: sound_source created successfully");
            return {};
        }

        std::expected<void, error> sound_source::destroy()
        {
            if (!m_created) return {};

            if (is_playing() || is_paused())
            {
                if (auto r = stop(); !r)
                    get_logger().warning("sound_source::destroy: Failed to stop the source: " + r.error().message);
            }

            if (auto r = detach_buffer(); !r)
                get_logger().warning("sound_source::destroy: Failed to detach the buffer: " + r.error().message);

            auto r = al_call("Delete Source", alDeleteSources, 1, &m_source_id);

            // A failed delete can't be retried, so reset anyway
            m_source_id = 0;
            m_created = false;
            return r;
        }

        bool sound_source::is_created() const noexcept
        {
            return m_created;
        }

        std::expected<void, error> sound_source::attach_buffer(const sound_buffer &buffer)
        {
            if (!m_created)
            {
                if (auto r = create(); !r) return r;
            }

            ALint buffer_id = 0;
            if (auto r = al_call("Get Attached Buffer", alGetSourcei, m_source_id, AL_BUFFER, &buffer_id); !r) return r;
            if (buffer_id != 0)
            {
                if (auto r = detach_buffer(); !r) return r;
            }

            return al_call("Attach Buffer to Source", alSourcei, m_source_id, AL_BUFFER,
                           static_cast<ALint>(buffer.get_buffer_id()));
        }

        std::expected<void, error> sound_source::detach_buffer()
        {
            if (!m_created) return {};

            if (is_playing() || is_paused())
            {
                if (auto r = stop(); !r)
                    get_logger().warning("sound_source::detach_buffer: Failed to stop the source: " +
                                         r.error().message);
            }

            return al_call("Detach Buffer from Source", alSourcei, m_source_id, AL_BUFFER, 0);
        }

        std::expected<void, error> sound_source::play()
        {
            if (!m_created) return not_created("play");

            if (is_playing())
            {
                get_logger().debug("sound_source::play: sound_source is already playing");
                return {};
            }

            return al_call("Play Source", alSourcePlay, m_source_id);
        }

        std::expected<void, error> sound_source::pause()
        {
            if (!m_created) return not_created("pause");

            if (is_paused())
            {
                get_logger().debug("sound_source::pause: sound_source is already paused");
                return {};
            }

            return al_call("Pause Source", alSourcePause, m_source_id);
        }

        std::expected<void, error> sound_source::stop()
        {
            if (!m_created) return not_created("stop");

            if (!(is_playing() || is_paused()))
            {
                get_logger().debug("sound_source::stop: sound_source is already stopped or in initial state");
                return {};
            }

            return al_call("Stop Source", alSourceStop, m_source_id);
        }

        std::expected<void, error> sound_source::set_volume(float volume)
        {
            if (!m_created) return not_created("set_volume");

            ALfloat al_volume = static_cast<ALfloat>(volume);
            if (auto r = al_call("Set Volume", alSourcef, m_source_id, AL_GAIN, al_volume); !r) return r;

            m_volume = al_volume;
            return {};
        }

        std::expected<void, error> sound_source::set_pitch(float pitch)
        {
            if (!m_created) return not_created("set_pitch");

            ALfloat al_pitch = static_cast<ALfloat>(pitch);
            if (auto r = al_call("Set Pitch", alSourcef, m_source_id, AL_PITCH, al_pitch); !r) return r;

            m_pitch = al_pitch;
            return {};
        }

        std::expected<void, error> sound_source::set_position(const vec3 &position)
        {
            if (!m_created) return not_created("set_position");

            if (auto r = al_call("Set Position", alSource3f, m_source_id, AL_POSITION, static_cast<ALfloat>(position.x),
                                 static_cast<ALfloat>(position.y), static_cast<ALfloat>(position.z));
                !r)
                return r;

            m_position = position;
            return {};
        }

        std::expected<void, error> sound_source::set_velocity(const vec3 &velocity)
        {
            if (!m_created) return not_created("set_velocity");

            if (auto r = al_call("Set Velocity", alSource3f, m_source_id, AL_VELOCITY, static_cast<ALfloat>(velocity.x),
                                 static_cast<ALfloat>(velocity.y), static_cast<ALfloat>(velocity.z));
                !r)
                return r;

            m_velocity = velocity;
            return {};
        }

        std::expected<void, error> sound_source::set_relative(bool relative)
        {
            if (!m_created) return not_created("set_relative");

            return al_call("Set Relative", alSourcei, m_source_id, AL_SOURCE_RELATIVE, relative ? AL_TRUE : AL_FALSE);
        }

        std::expected<void, error> sound_source::set_looping(bool looping)
        {
            if (!m_created) return not_created("set_looping");

            ALboolean al_looping = looping ? AL_TRUE : AL_FALSE;
            if (auto r = al_call("Set Looping", alSourcei, m_source_id, AL_LOOPING, al_looping); !r) return r;

            m_looping = al_looping;
            return {};
        }

        float sound_source::get_volume() const noexcept
        {
            return static_cast<float>(m_volume);
        }

        float sound_source::get_pitch() const noexcept
        {
            return static_cast<float>(m_pitch);
        }

        const vec3 &sound_source::get_position() const noexcept
        {
            return m_position;
        }

        const vec3 &sound_source::get_velocity() const noexcept
        {
            return m_velocity;
        }

        bool sound_source::is_looping() const noexcept
        {
            return static_cast<bool>(m_looping);
        }

        sound_state sound_source::get_state() const
        {
            if (!m_created)
            {
                get_logger().warning("sound_source::get_state: sound_source not created");
                return sound_state::initial;
            }

            ALint state = AL_INITIAL;
            if (!al_call("Get Source State", alGetSourcei, m_source_id, AL_SOURCE_STATE, &state))
                return sound_state::initial;

            switch (state)
            {
                case AL_INITIAL:
                    return sound_state::initial;
                case AL_PLAYING:
                    return sound_state::playing;
                case AL_PAUSED:
                    return sound_state::paused;
                case AL_STOPPED:
                    return sound_state::stopped;
            }

            return sound_state::initial;
        }

        bool sound_source::is_playing() const
        {
            return get_state() == sound_state::playing;
        }

        bool sound_source::is_paused() const
        {
            return get_state() == sound_state::paused;
        }

        bool sound_source::is_stopped() const
        {
            return get_state() == sound_state::stopped;
        }

        ALuint sound_source::get_source_id() const noexcept
        {
            return m_source_id;
        }

        ALuint sound_source::get_buffer_id() const
        {
            if (!m_created)
            {
                get_logger().warning("sound_source::get_buffer_id: sound_source not created");
                return 0;
            }

            ALint buffer_id = 0;
            if (!al_call("Get Buffer Id", alGetSourcei, m_source_id, AL_BUFFER, &buffer_id)) return 0;

            return static_cast<ALuint>(buffer_id);
        }
    } // namespace internal
} // namespace soundcoe
