#include <soundcoe/playback/sound_manager.hpp>
#include <soundcoe/core/error_handler.hpp>
#include <soundcoe/resources/sound_buffer.hpp>
#include <soundcoe/resources/sound_source.hpp>
#include <soundcoe_config.hpp>
#include <AL/al.h>
#include <algorithm>
#include <format>
#include <initializer_list>
#include <memory>
#include <utility>

#if SOUNDCOE_USE_LOGCOE
    #include <logcoe.hpp>
#endif

namespace soundcoe
{
    namespace internal
    {
        namespace
        {
            using fade_clock = std::chrono::steady_clock;

            [[nodiscard]] float fade_elapsed(const active_audio &audio, fade_clock::time_point now)
            {
                return std::chrono::duration<float>(now - audio.m_fade_start).count();
            }

            [[nodiscard]] float fade_volume(const active_audio &audio, fade_clock::time_point now)
            {
                float elapsed = fade_elapsed(audio, now);
                if (elapsed >= audio.m_fade_duration) return audio.m_fade_target_volume;

                float diff = audio.m_fade_target_volume - audio.m_fade_start_volume;
                float volume = audio.m_fade_start_volume + ((elapsed / audio.m_fade_duration) * diff);
                float min_volume = std::min(audio.m_fade_start_volume, audio.m_fade_target_volume);
                float max_volume = std::max(audio.m_fade_start_volume, audio.m_fade_target_volume);
                return std::clamp(volume, min_volume, max_volume);
            }

            // While fading, m_base_volume is only the fade's start or end point, so unmute reads the current level.
            [[nodiscard]] float unmuted_volume(const active_audio &audio)
            {
                return audio.m_is_fading ? fade_volume(audio, fade_clock::now()) : audio.m_base_volume;
            }
        } // namespace

        bool sound_manager::is_category_muted(bool category_mute) const
        {
            return m_mute || category_mute;
        }

        float sound_manager::effective_volume(float base, float category_master, bool category_mute) const
        {
            return is_category_muted(category_mute) ? 0.0f : base * m_master_volume * category_master;
        }

        void sound_manager::start_fade(active_audio &audio, float start_volume, float target_volume, float duration)
        {
            audio.m_is_fading = true;
            audio.m_fade_start_volume = start_volume;
            audio.m_fade_target_volume = target_volume;
            audio.m_fade_duration = duration;
            audio.m_fade_start = fade_clock::now();
        }

        void sound_manager::end_fade(active_audio &audio)
        {
            audio.m_is_fading = false;
            audio.m_fade_duration = 0.0f;
            audio.m_fade_start_volume = 0.0f;
            audio.m_fade_target_volume = 0.0f;
        }

        void sound_manager::update_all_sounds_volume()
        {
            auto set_volume = [](std::unique_ptr<sound_source> &audio, float value)
            {
                if (auto r = audio->set_volume(value); !r)
                    logcoe::warning("sound_manager::update_all_sounds_volume: Failed to set volume: " +
                                    r.error().message);
            };
            auto get_base_volume = [&](const active_audio &audio)
            { return is_category_muted(m_sounds_mute) ? 0.0f : unmuted_volume(audio); };
            update_all_audio_property(m_active_sounds, set_volume, get_base_volume, m_master_volume,
                                      m_master_sounds_volume);
        }

        void sound_manager::update_all_music_volume()
        {
            auto set_volume = [](std::unique_ptr<sound_source> &audio, float value)
            {
                if (auto r = audio->set_volume(value); !r)
                    logcoe::warning("sound_manager::update_all_music_volume: Failed to set volume: " +
                                    r.error().message);
            };
            auto get_base_volume = [&](const active_audio &audio)
            { return is_category_muted(m_music_mute) ? 0.0f : unmuted_volume(audio); };
            update_all_audio_property(m_active_music, set_volume, get_base_volume, m_master_volume,
                                      m_master_music_volume);
        }

        void sound_manager::update_all_volume()
        {
            update_all_sounds_volume();
            update_all_music_volume();
        }

        void sound_manager::update_all_sounds_pitch()
        {
            auto set_pitch = [](std::unique_ptr<sound_source> &audio, float value)
            {
                if (auto r = audio->set_pitch(value); !r)
                    logcoe::warning("sound_manager::update_all_sounds_pitch: Failed to set pitch: " +
                                    r.error().message);
            };
            auto get_base_pitch = [](const active_audio &audio) { return audio.m_base_pitch; };
            update_all_audio_property(m_active_sounds, set_pitch, get_base_pitch, m_master_pitch,
                                      m_master_sounds_pitch);
        }

        void sound_manager::update_all_music_pitch()
        {
            auto set_pitch = [](std::unique_ptr<sound_source> &audio, float value)
            {
                if (auto r = audio->set_pitch(value); !r)
                    logcoe::warning("sound_manager::update_all_music_pitch: Failed to set pitch: " + r.error().message);
            };
            auto get_base_pitch = [](const active_audio &audio) { return audio.m_base_pitch; };
            update_all_audio_property(m_active_music, set_pitch, get_base_pitch, m_master_pitch, m_master_music_pitch);
        }

        void sound_manager::update_all_pitch()
        {
            update_all_sounds_pitch();
            update_all_music_pitch();
        }

        std::expected<void, error> sound_manager::set_listener_position_impl(const vec3 &position)
        {
            ALfloat pos[3] = {position.x, position.y, position.z};
            alListenerfv(AL_POSITION, pos);
            return error_handler::check_openal_error("Set Listener Position");
        }

        std::expected<void, error> sound_manager::set_listener_velocity_impl(const vec3 &velocity)
        {
            ALfloat vel[3] = {velocity.x, velocity.y, velocity.z};
            alListenerfv(AL_VELOCITY, vel);
            return error_handler::check_openal_error("Set Listener Velocity");
        }

        std::expected<void, error> sound_manager::set_listener_orientation_impl(const vec3 &forward, const vec3 &up)
        {
            ALfloat orientation[6] = {forward.x, forward.y, forward.z, up.x, up.y, up.z};
            alListenerfv(AL_ORIENTATION, orientation);
            if (auto r = error_handler::check_openal_error("Set Listener Forward and Up Vectors"); !r) return r;
            m_listener_forward = forward;
            m_listener_up = up;
            return {};
        }

        namespace
        {
            using audio_map = std::unordered_map<std::size_t, active_audio>;
            using found_audio = std::pair<audio_map::iterator, std::unique_ptr<sound_source> &>;

            // An inactive source also drops its entry from the map.
            [[nodiscard]] std::expected<found_audio, error> find_active_source(resource_manager &resources,
                                                                               audio_map &active_audio_,
                                                                               std::size_t handle,
                                                                               const std::string &method)
            {
                auto it = active_audio_.find(handle);
                if (it == active_audio_.end())
                    return std::unexpected(error_handler::make_error(
                        error_code::invalid_handle, std::format("sound_manager::{}: Invalid handle", method)));

                auto source_allocation = resources.get_source_allocation(it->second.m_source_index);
                if (!(source_allocation.has_value()) || !(source_allocation.value().get().m_active))
                {
                    active_audio_.erase(it);
                    return std::unexpected(error_handler::make_error(
                        error_code::source_inactive,
                        std::format("sound_manager::{}: Audio source is no longer active", method)));
                }

                return found_audio(it, source_allocation.value().get().m_source);
            }

            [[nodiscard]] std::unexpected<error> invalid_operation_type(const std::string &method)
            {
                return std::unexpected(error_handler::make_error(
                    error_code::invalid_argument,
                    std::format("sound_manager::{}: Internal error - Invalid operation type", method)));
            }
        } // namespace

        std::expected<void, error> sound_manager::fade_to_volume(
            std::unordered_map<std::size_t, active_audio> &active_audio_,
            std::size_t handle,
            float target_volume,
            float duration,
            const std::string &method)
        {
            auto found = find_active_source(m_resource_manager, active_audio_, handle, method);
            if (!found) return std::unexpected(found.error());

            auto &[it, source] = *found;
            if (!(source->is_playing()))
                return std::unexpected(error_handler::make_error(
                    error_code::invalid_state,
                    std::format("sound_manager::{}: Cannot fade audio that is not playing.", method)));

            start_fade(it->second, it->second.m_base_volume, target_volume, duration);
            return {};
        }

        std::expected<void, error> sound_manager::set_audio_volume(
            std::unordered_map<std::size_t, active_audio> &active_audio_,
            std::size_t handle,
            const std::string &method,
            float volume,
            float category_master,
            bool category_mute)
        {
            auto found = find_active_source(m_resource_manager, active_audio_, handle, method);
            if (!found) return std::unexpected(found.error());

            auto &[it, source] = *found;
            active_audio &audio = it->second;

            // A fade to zero still ends in a stop, so only the base is stored here.
            // That includes fade_in_sound with volume 0.
            if (audio.m_is_fading && audio.m_fade_target_volume == 0.0f)
            {
                audio.m_base_volume = volume;
                return {};
            }

            if (auto r = source->set_volume(effective_volume(volume, category_master, category_mute)); !r) return r;

            // The base is stored only after the source write succeeds.
            audio.m_base_volume = volume;
            if (audio.m_is_fading) end_fade(audio);
            return {};
        }

        std::expected<void, error> sound_manager::set_audio_pitch(
            std::unordered_map<std::size_t, active_audio> &active_audio_,
            std::size_t handle,
            const std::string &method,
            float pitch,
            float category_pitch)
        {
            auto found = find_active_source(m_resource_manager, active_audio_, handle, method);
            if (!found) return std::unexpected(found.error());

            auto &[it, source] = *found;

            if (auto r = source->set_pitch(pitch * m_master_pitch * category_pitch); !r) return r;

            it->second.m_base_pitch = pitch;
            return {};
        }

        std::expected<void, error> sound_manager::set_audio_property(
            std::unordered_map<std::size_t, active_audio> &active_audio_,
            std::size_t handle,
            property_type type,
            const std::string &method,
            float value,
            float y,
            float z)
        {
            auto found = find_active_source(m_resource_manager, active_audio_, handle, method);
            if (!found) return std::unexpected(found.error());

            auto &source = found->second;
            const vec3 vec = {value, y, z};

            switch (type)
            {
                case property_type::position:
                    return source->set_position(vec);
                case property_type::velocity:
                    return source->set_velocity(vec);
            }
            std::unreachable();
        }

        std::expected<void, error> sound_manager::audio_operation(
            std::unordered_map<std::size_t, active_audio> &active_audio_,
            std::size_t handle,
            sound_state operation,
            const std::string &method)
        {
            auto found = find_active_source(m_resource_manager, active_audio_, handle, method);
            if (!found) return std::unexpected(found.error());

            auto &[it, source] = *found;
            if (operation == sound_state::playing)
            {
                // It can end after the caller asked for a resume, and play() would start it from the beginning
                if (!source->is_paused())
                    return std::unexpected(error_handler::make_error(
                        error_code::invalid_state, std::format("sound_manager::{}: Audio is not paused", method)));
                return source->play();
            }
            if (operation == sound_state::paused) return source->pause();
            if (operation == sound_state::stopped)
            {
                auto r = source->stop();
                if (r)
                {
                    m_resource_manager.release_source(*source);
                    active_audio_.erase(it);
                }
                return r;
            }

            return invalid_operation_type(method);
        }

        std::expected<void, error> sound_manager::audio_operation_all(
            std::unordered_map<std::size_t, active_audio> &active_audio_,
            sound_state operation,
            const std::string &method)
        {
            for (auto it = active_audio_.begin(); it != active_audio_.end();)
            {
                active_audio &audio = it->second;
                auto source_allocation = m_resource_manager.get_source_allocation(audio.m_source_index);
                if (!(source_allocation.has_value()) || !(source_allocation.value().get().m_active))
                {
                    logcoe::warning("sound_manager::" + method + ": handle " + std::to_string(it->first) +
                                    " is no longer active");
                    it = active_audio_.erase(it);
                    continue;
                }

                auto &source = source_allocation.value().get().m_source;
                std::expected<void, error> r;
                if (operation == sound_state::playing)
                {
                    if (source->is_paused())
                        r = source->play();
                    else
                        logcoe::warning("sound_manager::" + method + ": handle " + std::to_string(it->first) +
                                        " is not paused");
                }
                else if (operation == sound_state::paused)
                    r = source->pause();
                else if (operation == sound_state::stopped)
                {
                    r = source->stop();
                    if (r)
                    {
                        m_resource_manager.release_source(*source);
                        it = active_audio_.erase(it);
                        continue;
                    }
                }
                else
                    return invalid_operation_type(method);

                if (!r)
                    logcoe::warning("sound_manager::" + method + ": Failed to operate on handle - " +
                                    std::to_string(it->first));

                ++it;
            }

            return {};
        }

        std::expected<void, error> sound_manager::play(std::unordered_map<std::size_t, active_audio> &active_audio_,
                                                       std::size_t handle,
                                                       const std::string &key,
                                                       float volume,
                                                       float pitch,
                                                       bool loop,
                                                       sound_priority priority,
                                                       const std::string &method,
                                                       float master_category_volume,
                                                       float master_category_pitch,
                                                       bool category_mute,
                                                       bool is_3d,
                                                       const vec3 &position,
                                                       const vec3 &velocity)
        {
            auto buffer = m_resource_manager.get_buffer(key);
            if (!buffer) return std::unexpected(buffer.error());

            // Drop the entries of freed sources before one is taken again.
            handle_inactive_audio(m_active_sounds);
            handle_inactive_audio(m_active_music);

            std::size_t pool_index;
            auto source = m_resource_manager.acquire_source(pool_index, priority);
            if (!source) return std::unexpected(source.error());

            // The source may have been taken from a playing audio. Its handle must not reach the new one.
            for (auto *audios : {&m_active_sounds, &m_active_music})
                std::erase_if(*audios, [&](const auto &item)
                {
                    if (item.second.m_source_index != pool_index) return false;

                    logcoe::debug(
                        std::format("sound_manager::{}: Dropping replaced audio handle: {}", method, item.first));
                    return true;
                });

            if (auto r = source->get().attach_buffer(buffer->get()); !r)
            {
                m_resource_manager.release_source(source.value());
                return std::unexpected(r.error());
            }

            // m_base_volume below stays unmuted so unmute can restore it.
            float final_volume = effective_volume(volume, master_category_volume, category_mute);
            if (!(source->get().set_volume(final_volume)))
                logcoe::warning("sound_manager::" + method + ": Failed to set volume for " + key);
            if (!(source->get().set_pitch(pitch * m_master_pitch * master_category_pitch)))
                logcoe::warning("sound_manager::" + method + ": Failed to set pitch for " + key);
            if (!(source->get().set_looping(loop)))
                logcoe::warning("sound_manager::" + method + ": Failed to set looping for " + key);
            if (is_3d)
            {
                if (!(source->get().set_position(position)))
                    logcoe::warning("sound_manager::" + method + ": Failed to set position for " + key);
                if (!(source->get().set_velocity(velocity)))
                    logcoe::warning("sound_manager::" + method + ": Failed to set velocity for " + key);
            }
            if (auto r = source->get().play(); !r)
            {
                m_resource_manager.release_source(source.value());
                return std::unexpected(r.error());
            }

            active_audio audio;
            audio.m_source_index = pool_index;
            audio.m_base_volume = volume;
            audio.m_base_pitch = pitch;
            audio.m_loop = loop;
            audio.m_stream = buffer->get().is_streaming();

            active_audio_[handle] = std::move(audio);
            return {};
        }

        void sound_manager::handle_streaming_audio()
        {
            // In the roadmap, not yet implemented
        }

        void sound_manager::handle_fade_effects(std::unordered_map<std::size_t, active_audio> &active_audio_,
                                                float category_multiplier,
                                                fade_clock::time_point now,
                                                bool category_mute)
        {
            for (auto it = active_audio_.begin(); it != active_audio_.end();)
            {
                auto &audio = it->second;
                if (!audio.m_is_fading)
                {
                    ++it;
                    continue;
                }

                bool finished = fade_elapsed(audio, now) >= audio.m_fade_duration;
                float current_volume = fade_volume(audio, now);

                // Only the output is zeroed. The fade keeps running so it ends on time.
                float final_volume = effective_volume(current_volume, category_multiplier, category_mute);

                auto source_allocation = m_resource_manager.get_source_allocation(audio.m_source_index);
                if (!(source_allocation.has_value()) || !(source_allocation.value().get().m_active))
                {
                    logcoe::warning("sound_manager::handle_fade_effects: handle " + std::to_string(it->first) +
                                    " is no longer active");
                    it = active_audio_.erase(it);
                    continue;
                }
                auto &source = source_allocation.value().get().m_source;
                if (!(source->set_volume(final_volume)))
                    logcoe::warning("sound_manager::handle_fade_effects: Failed to update the volume of handle " +
                                    std::to_string(it->first));

                if (finished)
                {
                    if (current_volume == 0.0f)
                    {
                        if (source->stop())
                            m_resource_manager.release_source(*source);
                        else
                            logcoe::warning("sound_manager::handle_fade_effects: Failed to stop handle " +
                                            std::to_string(it->first) + " when finished to fade out");

                        it = active_audio_.erase(it);
                        continue;
                    }

                    audio.m_base_volume = audio.m_fade_target_volume;
                    end_fade(audio);
                }

                ++it;
            }
        }

        bool sound_manager::has_playing_or_fading(const std::unordered_map<std::size_t, active_audio> &active_audio_)
        {
            return std::ranges::any_of(active_audio_, [this](const auto &item)
            {
                if (item.second.m_is_fading) return true;

                auto allocation = m_resource_manager.get_source_allocation(item.second.m_source_index);
                return allocation && allocation->get().m_source->is_playing();
            });
        }

        void sound_manager::handle_inactive_audio(std::unordered_map<std::size_t, active_audio> &active_audio_)
        {
            std::erase_if(active_audio_, [this](const auto &item)
            {
                auto source_allocation = m_resource_manager.get_source_allocation(item.second.m_source_index);
                if (source_allocation.has_value() && source_allocation.value().get().m_active) return false;

                logcoe::debug("sound_manager::handle_inactive_audio: Cleaning up inactive audio handle: " +
                              std::to_string(item.first));
                return true;
            });
        }

        sound_manager::sound_manager() { }

        sound_manager::~sound_manager()
        {
            shutdown();
        }

        std::expected<void, error> sound_manager::initialize(std::size_t max_sources)
        {
            std::scoped_lock lock(m_mutex);

            if (auto r = m_resource_manager.initialize(max_sources); !r) return r;

            alListenerf(AL_GAIN, 1.0f);
            return {};
        }

        void sound_manager::shutdown()
        {
            std::scoped_lock lock(m_mutex);

            m_active_sounds.clear();
            m_active_music.clear();

            m_master_volume = 1.0f;
            m_master_sounds_volume = 1.0f;
            m_master_music_volume = 1.0f;
            m_master_pitch = 1.0f;
            m_master_sounds_pitch = 1.0f;
            m_master_music_pitch = 1.0f;

            m_mute = false;
            m_sounds_mute = false;
            m_music_mute = false;

            m_listener_forward = vec3::zero();
            m_listener_up = vec3::zero();

            m_resource_manager.shutdown();
        }

        std::expected<void, error> sound_manager::upload_file(const std::string &key, const audio_data &audio_data_)
        {
            std::scoped_lock lock(m_mutex);

            if (auto r = m_resource_manager.upload_buffer(key, audio_data_); !r) return r;

            logcoe::info("sound_manager::upload_file: Loaded \"" + key + "\"");
            return {};
        }

        void sound_manager::unload_file(const std::string &key)
        {
            std::scoped_lock lock(m_mutex);

            m_resource_manager.unload_buffer(key);
        }

        bool sound_manager::update()
        {
            std::lock_guard<std::mutex> lock(m_mutex);

            auto now = fade_clock::now();

            handle_streaming_audio();
            handle_fade_effects(m_active_sounds, m_master_sounds_volume, now, m_sounds_mute);
            handle_fade_effects(m_active_music, m_master_music_volume, now, m_music_mute);
            handle_inactive_audio(m_active_sounds);
            handle_inactive_audio(m_active_music);

            return has_playing_or_fading(m_active_sounds) || has_playing_or_fading(m_active_music);
        }

        playback_snapshot sound_manager::snapshot()
        {
            std::scoped_lock lock(m_mutex);

            auto read_states = [this](const std::unordered_map<std::size_t, active_audio> &active_audio_)
            {
                std::unordered_map<std::size_t, sound_state> states;
                for (const auto &[handle, audio] : active_audio_)
                {
                    auto allocation = m_resource_manager.get_source_allocation(audio.m_source_index);
                    if (allocation && allocation->get().m_active)
                        states.emplace(handle, allocation->get().m_source->get_state());
                }
                return states;
            };
            return {read_states(m_active_sounds), read_states(m_active_music)};
        }

        std::expected<void, error> sound_manager::play_sound(
            sound_handle handle, const std::string &key, float volume, float pitch, bool loop, sound_priority priority)
        {
            std::scoped_lock lock(m_mutex);

            return play(m_active_sounds, handle, key, volume, pitch, loop, priority, "play_sound",
                        m_master_sounds_volume, m_master_sounds_pitch, m_sounds_mute);
        }

        std::expected<void, error> sound_manager::play_sound3d(sound_handle handle,
                                                               const std::string &key,
                                                               const vec3 &position,
                                                               const vec3 &velocity,
                                                               float volume,
                                                               float pitch,
                                                               bool loop,
                                                               sound_priority priority)
        {
            std::scoped_lock lock(m_mutex);

            return play(m_active_sounds, handle, key, volume, pitch, loop, priority, "play_sound3d",
                        m_master_sounds_volume, m_master_sounds_pitch, m_sounds_mute, true, position, velocity);
        }

        std::expected<void, error> sound_manager::play_music(
            music_handle handle, const std::string &key, float volume, float pitch, bool loop, sound_priority priority)
        {
            std::scoped_lock lock(m_mutex);

            return play(m_active_music, handle, key, volume, pitch, loop, priority, "play_music", m_master_music_volume,
                        m_master_music_pitch, m_music_mute);
        }

        std::expected<void, error> sound_manager::pause_sound(sound_handle handle)
        {
            std::lock_guard<std::mutex> lock(m_mutex);

            return audio_operation(m_active_sounds, handle, sound_state::paused, "pause_sound");
        }

        std::expected<void, error> sound_manager::pause_music(music_handle handle)
        {
            std::lock_guard<std::mutex> lock(m_mutex);

            return audio_operation(m_active_music, handle, sound_state::paused, "pause_music");
        }

        std::expected<void, error> sound_manager::pause_all_sounds()
        {
            std::lock_guard<std::mutex> lock(m_mutex);

            return audio_operation_all(m_active_sounds, sound_state::paused, "pause_all_sounds");
        }

        std::expected<void, error> sound_manager::pause_all_music()
        {
            std::lock_guard<std::mutex> lock(m_mutex);

            return audio_operation_all(m_active_music, sound_state::paused, "pause_all_music");
        }

        std::expected<void, error> sound_manager::pause_all()
        {
            std::lock_guard<std::mutex> lock(m_mutex);

            if (auto r = audio_operation_all(m_active_sounds, sound_state::paused, "pause_all"); !r) return r;

            return audio_operation_all(m_active_music, sound_state::paused, "pause_all");
        }

        std::expected<void, error> sound_manager::resume_sound(sound_handle handle)
        {
            std::lock_guard<std::mutex> lock(m_mutex);

            return audio_operation(m_active_sounds, handle, sound_state::playing, "resume_sound");
        }

        std::expected<void, error> sound_manager::resume_music(music_handle handle)
        {
            std::lock_guard<std::mutex> lock(m_mutex);

            return audio_operation(m_active_music, handle, sound_state::playing, "resume_music");
        }

        std::expected<void, error> sound_manager::resume_all_sounds()
        {
            std::lock_guard<std::mutex> lock(m_mutex);

            return audio_operation_all(m_active_sounds, sound_state::playing, "resume_all_sounds");
        }

        std::expected<void, error> sound_manager::resume_all_music()
        {
            std::lock_guard<std::mutex> lock(m_mutex);

            return audio_operation_all(m_active_music, sound_state::playing, "resume_all_music");
        }

        std::expected<void, error> sound_manager::resume_all()
        {
            std::lock_guard<std::mutex> lock(m_mutex);

            if (auto r = audio_operation_all(m_active_sounds, sound_state::playing, "resume_all"); !r) return r;

            return audio_operation_all(m_active_music, sound_state::playing, "resume_all");
        }

        std::expected<void, error> sound_manager::stop_sound(sound_handle handle)
        {
            std::lock_guard<std::mutex> lock(m_mutex);

            return audio_operation(m_active_sounds, handle, sound_state::stopped, "stop_sound");
        }

        std::expected<void, error> sound_manager::stop_music(music_handle handle)
        {
            std::lock_guard<std::mutex> lock(m_mutex);

            return audio_operation(m_active_music, handle, sound_state::stopped, "stop_music");
        }

        std::expected<void, error> sound_manager::stop_all_sounds()
        {
            std::lock_guard<std::mutex> lock(m_mutex);

            return audio_operation_all(m_active_sounds, sound_state::stopped, "stop_all_sounds");
        }

        std::expected<void, error> sound_manager::stop_all_music()
        {
            std::lock_guard<std::mutex> lock(m_mutex);

            return audio_operation_all(m_active_music, sound_state::stopped, "stop_all_music");
        }

        std::expected<void, error> sound_manager::stop_all()
        {
            std::lock_guard<std::mutex> lock(m_mutex);

            if (auto r = audio_operation_all(m_active_sounds, sound_state::stopped, "stop_all"); !r) return r;

            return audio_operation_all(m_active_music, sound_state::stopped, "stop_all");
        }

        std::expected<void, error> sound_manager::set_sound_volume(sound_handle handle, float volume)
        {
            std::lock_guard<std::mutex> lock(m_mutex);

            return set_audio_volume(m_active_sounds, handle, "set_sound_volume", volume, m_master_sounds_volume,
                                    m_sounds_mute);
        }

        std::expected<void, error> sound_manager::set_music_volume(music_handle handle, float volume)
        {
            std::lock_guard<std::mutex> lock(m_mutex);

            return set_audio_volume(m_active_music, handle, "set_music_volume", volume, m_master_music_volume,
                                    m_music_mute);
        }

        std::expected<void, error> sound_manager::set_sound_pitch(sound_handle handle, float pitch)
        {
            std::lock_guard<std::mutex> lock(m_mutex);

            return set_audio_pitch(m_active_sounds, handle, "set_sound_pitch", pitch, m_master_sounds_pitch);
        }

        std::expected<void, error> sound_manager::set_music_pitch(music_handle handle, float pitch)
        {
            std::lock_guard<std::mutex> lock(m_mutex);

            return set_audio_pitch(m_active_music, handle, "set_music_pitch", pitch, m_master_music_pitch);
        }

        std::expected<void, error> sound_manager::set_sound_position(sound_handle handle, const vec3 &position)
        {
            std::lock_guard<std::mutex> lock(m_mutex);

            return set_audio_property(m_active_sounds, handle, property_type::position, "set_sound_position",
                                      position.x, position.y, position.z);
        }

        std::expected<void, error> sound_manager::set_sound_velocity(sound_handle handle, const vec3 &velocity)
        {
            std::lock_guard<std::mutex> lock(m_mutex);

            return set_audio_property(m_active_sounds, handle, property_type::velocity, "set_sound_velocity",
                                      velocity.x, velocity.y, velocity.z);
        }

        std::expected<void, error> sound_manager::fade_in_sound(sound_handle handle,
                                                                const std::string &key,
                                                                float duration,
                                                                float volume,
                                                                float pitch,
                                                                bool loop,
                                                                sound_priority priority)
        {
            std::scoped_lock lock(m_mutex);

            if (auto r = play(m_active_sounds, handle, key, 0.0f, pitch, loop, priority, "fade_in_sound",
                              m_master_sounds_volume, m_master_sounds_pitch, m_sounds_mute);
                !r)
                return r;

            active_audio &audio = m_active_sounds.at(handle);
            audio.m_base_volume = volume;
            start_fade(audio, 0.0f, volume, duration);
            return {};
        }

        std::expected<void, error> sound_manager::fade_in_music(music_handle handle,
                                                                const std::string &key,
                                                                float duration,
                                                                float volume,
                                                                float pitch,
                                                                bool loop,
                                                                sound_priority priority)
        {
            std::scoped_lock lock(m_mutex);

            if (auto r = play(m_active_music, handle, key, 0.0f, pitch, loop, priority, "fade_in_music",
                              m_master_music_volume, m_master_music_pitch, m_music_mute);
                !r)
                return r;

            active_audio &audio = m_active_music.at(handle);
            audio.m_base_volume = volume;
            start_fade(audio, 0.0f, volume, duration);
            return {};
        }

        std::expected<void, error> sound_manager::fade_out_sound(sound_handle handle, float duration)
        {
            std::lock_guard<std::mutex> lock(m_mutex);

            return fade_to_volume(m_active_sounds, handle, 0.0f, duration, "fade_out_sound");
        }

        std::expected<void, error> sound_manager::fade_out_music(music_handle handle, float duration)
        {
            std::lock_guard<std::mutex> lock(m_mutex);

            return fade_to_volume(m_active_music, handle, 0.0f, duration, "fade_out_music");
        }

        std::expected<void, error> sound_manager::fade_to_volume_sound(sound_handle handle,
                                                                       float target_volume,
                                                                       float duration)
        {
            std::lock_guard<std::mutex> lock(m_mutex);

            return fade_to_volume(m_active_sounds, handle, target_volume, duration, "fade_to_volume_sound");
        }

        std::expected<void, error> sound_manager::fade_to_volume_music(music_handle handle,
                                                                       float target_volume,
                                                                       float duration)
        {
            std::lock_guard<std::mutex> lock(m_mutex);

            return fade_to_volume(m_active_music, handle, target_volume, duration, "fade_to_volume_music");
        }

        void sound_manager::set_master_volume(float volume)
        {
            std::lock_guard<std::mutex> lock(m_mutex);

            m_master_volume = volume;
            update_all_volume();
        }

        void sound_manager::set_master_sounds_volume(float volume)
        {
            std::lock_guard<std::mutex> lock(m_mutex);

            m_master_sounds_volume = volume;
            update_all_sounds_volume();
        }

        void sound_manager::set_master_music_volume(float volume)
        {
            std::lock_guard<std::mutex> lock(m_mutex);

            m_master_music_volume = volume;
            update_all_music_volume();
        }

        void sound_manager::set_master_pitch(float pitch)
        {
            std::lock_guard<std::mutex> lock(m_mutex);

            m_master_pitch = pitch;
            update_all_pitch();
        }

        void sound_manager::set_master_sounds_pitch(float pitch)
        {
            std::lock_guard<std::mutex> lock(m_mutex);

            m_master_sounds_pitch = pitch;
            update_all_sounds_pitch();
        }

        void sound_manager::set_master_music_pitch(float pitch)
        {
            std::lock_guard<std::mutex> lock(m_mutex);

            m_master_music_pitch = pitch;
            update_all_music_pitch();
        }

        void sound_manager::mute_all_sounds()
        {
            std::lock_guard<std::mutex> lock(m_mutex);

            m_sounds_mute = true;
            update_all_sounds_volume();
        }

        void sound_manager::mute_all_music()
        {
            std::lock_guard<std::mutex> lock(m_mutex);

            m_music_mute = true;
            update_all_music_volume();
        }

        void sound_manager::mute_all()
        {
            std::lock_guard<std::mutex> lock(m_mutex);

            m_mute = true;
            update_all_volume();
        }

        void sound_manager::unmute_all_sounds()
        {
            std::lock_guard<std::mutex> lock(m_mutex);

            m_sounds_mute = false;
            update_all_sounds_volume();
        }

        void sound_manager::unmute_all_music()
        {
            std::lock_guard<std::mutex> lock(m_mutex);

            m_music_mute = false;
            update_all_music_volume();
        }

        void sound_manager::unmute_all()
        {
            std::lock_guard<std::mutex> lock(m_mutex);

            m_mute = m_sounds_mute = m_music_mute = false;

            update_all_volume();
        }

        std::expected<void, error> sound_manager::update_listener(const vec3 &position,
                                                                  const vec3 &velocity,
                                                                  const vec3 &forward,
                                                                  const vec3 &up)
        {
            std::lock_guard<std::mutex> lock(m_mutex);

            if (auto r = set_listener_position_impl(position); !r) return r;
            if (auto r = set_listener_velocity_impl(velocity); !r) return r;

            return set_listener_orientation_impl(forward, up);
        }

        std::expected<void, error> sound_manager::set_listener_position(const vec3 &position)
        {
            std::lock_guard<std::mutex> lock(m_mutex);

            return set_listener_position_impl(position);
        }

        std::expected<void, error> sound_manager::set_listener_velocity(const vec3 &velocity)
        {
            std::lock_guard<std::mutex> lock(m_mutex);

            return set_listener_velocity_impl(velocity);
        }

        std::expected<void, error> sound_manager::set_listener_forward(const vec3 &forward)
        {
            std::lock_guard<std::mutex> lock(m_mutex);

            return set_listener_orientation_impl(forward, m_listener_up);
        }

        std::expected<void, error> sound_manager::set_listener_up(const vec3 &up)
        {
            std::lock_guard<std::mutex> lock(m_mutex);

            return set_listener_orientation_impl(m_listener_forward, up);
        }
    } // namespace internal
} // namespace soundcoe
