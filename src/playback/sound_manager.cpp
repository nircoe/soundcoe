#include <soundcoe/playback/sound_manager.hpp>
#include <soundcoe/core/error_handler.hpp>
#include <soundcoe/resources/sound_buffer.hpp>
#include <soundcoe/resources/sound_source.hpp>
#include <AL/al.h>
#include <core/al_call.hpp>
#include <core/logger.hpp>
#include <algorithm>
#include <format>
#include <initializer_list>
#include <utility>

namespace soundcoe
{
    namespace internal
    {
        namespace
        {
            using fade_clock = std::chrono::steady_clock;

            [[nodiscard]] float fade_elapsed(const active_audio &audio, fade_clock::time_point now)
            {
                return std::chrono::duration<float>(audio.m_paused_at.value_or(now) - audio.m_fade_start).count();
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

        sound_source &sound_manager::get_source(const active_audio &audio)
        {
            return m_resource_manager->get_source_allocation(audio.m_source_index)->get().m_source;
        }

        bool sound_manager::is_category_muted(bool category_mute) const
        {
            return m_master.m_mute || category_mute;
        }

        float sound_manager::effective_volume(float base, float category_master, bool category_mute) const
        {
            return is_category_muted(category_mute) ? 0.0f : base * m_master.m_volume * category_master;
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
            audio.m_paused_at.reset();
        }

        void sound_manager::update_all_sounds_volume()
        {
            auto set_volume = [](sound_source &source, float value)
            {
                if (auto r = source.set_volume(value); !r)
                    get_logger().warning("sound_manager::update_all_sounds_volume: Failed to set volume: " +
                                         r.error().message);
            };
            auto get_base_volume = [&](const active_audio &audio)
            { return is_category_muted(m_master.m_sounds_mute) ? 0.0f : unmuted_volume(audio); };
            update_all_audio_property(m_active_sounds, set_volume, get_base_volume, m_master.m_volume,
                                      m_master.m_sounds_volume);
        }

        void sound_manager::update_all_music_volume()
        {
            auto set_volume = [](sound_source &source, float value)
            {
                if (auto r = source.set_volume(value); !r)
                    get_logger().warning("sound_manager::update_all_music_volume: Failed to set volume: " +
                                         r.error().message);
            };
            auto get_base_volume = [&](const active_audio &audio)
            { return is_category_muted(m_master.m_music_mute) ? 0.0f : unmuted_volume(audio); };
            update_all_audio_property(m_active_music, set_volume, get_base_volume, m_master.m_volume,
                                      m_master.m_music_volume);
        }

        void sound_manager::update_all_volume()
        {
            update_all_sounds_volume();
            update_all_music_volume();
        }

        void sound_manager::update_all_sounds_pitch()
        {
            auto set_pitch = [](sound_source &source, float value)
            {
                if (auto r = source.set_pitch(value); !r)
                    get_logger().warning("sound_manager::update_all_sounds_pitch: Failed to set pitch: " +
                                         r.error().message);
            };
            auto get_base_pitch = [](const active_audio &audio) { return audio.m_base_pitch; };
            update_all_audio_property(m_active_sounds, set_pitch, get_base_pitch, m_master.m_pitch,
                                      m_master.m_sounds_pitch);
        }

        void sound_manager::update_all_music_pitch()
        {
            auto set_pitch = [](sound_source &source, float value)
            {
                if (auto r = source.set_pitch(value); !r)
                    get_logger().warning("sound_manager::update_all_music_pitch: Failed to set pitch: " +
                                         r.error().message);
            };
            auto get_base_pitch = [](const active_audio &audio) { return audio.m_base_pitch; };
            update_all_audio_property(m_active_music, set_pitch, get_base_pitch, m_master.m_pitch,
                                      m_master.m_music_pitch);
        }

        void sound_manager::update_all_pitch()
        {
            update_all_sounds_pitch();
            update_all_music_pitch();
        }

        std::expected<void, error> sound_manager::set_listener_orientation_impl(const vec3 &forward, const vec3 &up)
        {
            ALfloat orientation[6] = {forward.x, forward.y, forward.z, up.x, up.y, up.z};
            if (auto r = al_call("Set Listener Forward and Up Vectors", alListenerfv, AL_ORIENTATION, orientation); !r)
                return r;
            m_listener_forward = forward;
            m_listener_up = up;
            return {};
        }

        namespace
        {
            using audio_map = std::unordered_map<std::size_t, active_audio>;

            [[nodiscard]] std::expected<audio_map::iterator, error> find_audio(audio_map &active_audio_,
                                                                               std::size_t handle,
                                                                               std::string_view method)
            {
                auto it = active_audio_.find(handle);
                if (it == active_audio_.end())
                    return std::unexpected(error_handler::make_error(
                        error_code::invalid_handle, std::format("sound_manager::{}: Invalid handle", method)));
                return it;
            }
        } // namespace

        std::expected<void, error> sound_manager::fade_to_volume(
            std::unordered_map<std::size_t, active_audio> &active_audio_,
            std::size_t handle,
            float target_volume,
            float duration,
            std::string_view method)
        {
            auto found = find_audio(active_audio_, handle, method);
            if (!found) return std::unexpected(found.error());

            active_audio &audio = (*found)->second;
            if (!get_source(audio).is_playing())
                return std::unexpected(error_handler::make_error(
                    error_code::invalid_state,
                    std::format("sound_manager::{}: Cannot fade audio that is not playing.", method)));

            start_fade(audio, unmuted_volume(audio), target_volume, duration);
            return {};
        }

        std::expected<void, error> sound_manager::set_audio_volume(
            std::unordered_map<std::size_t, active_audio> &active_audio_,
            std::size_t handle,
            std::string_view method,
            float volume,
            float category_master,
            bool category_mute)
        {
            auto found = find_audio(active_audio_, handle, method);
            if (!found) return std::unexpected(found.error());

            active_audio &audio = (*found)->second;

            // A fade to zero still ends in a stop, so only the base is stored here.
            // That includes fade_in_sound with volume 0.
            if (audio.m_is_fading && audio.m_fade_target_volume == 0.0f)
            {
                audio.m_base_volume = volume;
                return {};
            }

            if (auto r = get_source(audio).set_volume(effective_volume(volume, category_master, category_mute)); !r)
                return r;

            // The base is stored only after the source write succeeds.
            audio.m_base_volume = volume;
            if (audio.m_is_fading) end_fade(audio);
            return {};
        }

        std::expected<void, error> sound_manager::set_audio_pitch(
            std::unordered_map<std::size_t, active_audio> &active_audio_,
            std::size_t handle,
            std::string_view method,
            float pitch,
            float category_pitch)
        {
            auto found = find_audio(active_audio_, handle, method);
            if (!found) return std::unexpected(found.error());

            active_audio &audio = (*found)->second;
            if (auto r = get_source(audio).set_pitch(pitch * m_master.m_pitch * category_pitch); !r) return r;

            audio.m_base_pitch = pitch;
            return {};
        }

        std::expected<void, error> sound_manager::set_audio_property(
            std::unordered_map<std::size_t, active_audio> &active_audio_,
            std::size_t handle,
            property_type type,
            std::string_view method,
            const vec3 &value)
        {
            auto found = find_audio(active_audio_, handle, method);
            if (!found) return std::unexpected(found.error());

            sound_source &source = get_source((*found)->second);

            switch (type)
            {
                case property_type::position:
                    if (auto r = source.set_position(value); !r) return r;
                    return source.set_relative(false);
                case property_type::velocity:
                    return source.set_velocity(value);
            }
            std::unreachable();
        }

        std::expected<void, error> sound_manager::pause_audio(active_audio &audio)
        {
            sound_source &source = get_source(audio);
            if (auto r = source.pause(); !r) return r;

            // A source that already ended stays stopped, so its fade has to keep running to drop the handle.
            if (audio.m_is_fading && !audio.m_paused_at && source.is_paused()) audio.m_paused_at = fade_clock::now();
            return {};
        }

        std::expected<void, error> sound_manager::resume_audio(active_audio &audio)
        {
            if (auto r = get_source(audio).play(); !r) return r;

            if (audio.m_paused_at)
            {
                audio.m_fade_start += fade_clock::now() - *audio.m_paused_at;
                audio.m_paused_at.reset();
            }
            return {};
        }

        std::expected<void, error> sound_manager::audio_operation(
            std::unordered_map<std::size_t, active_audio> &active_audio_,
            std::size_t handle,
            sound_state operation,
            std::string_view method)
        {
            auto found = find_audio(active_audio_, handle, method);
            if (!found) return std::unexpected(found.error());

            sound_source &source = get_source((*found)->second);
            switch (operation)
            {
                case sound_state::playing:
                    // It can end after the caller asked for a resume, and play() would start it from the beginning
                    if (!source.is_paused())
                        return std::unexpected(error_handler::make_error(
                            error_code::invalid_state, std::format("sound_manager::{}: Audio is not paused", method)));
                    return resume_audio((*found)->second);
                case sound_state::paused:
                    return pause_audio((*found)->second);
                case sound_state::stopped:
                    if (auto r = source.stop(); !r) return r;

                    m_resource_manager->release_source(source);
                    active_audio_.erase(*found);
                    return {};
                case sound_state::initial:
                    break;
            }
            std::unreachable();
        }

        void sound_manager::audio_operation_all(std::unordered_map<std::size_t, active_audio> &active_audio_,
                                                sound_state operation,
                                                std::string_view method)
        {
            for (auto it = active_audio_.begin(); it != active_audio_.end();)
            {
                sound_source &source = get_source(it->second);
                std::expected<void, error> r;
                switch (operation)
                {
                    case sound_state::playing:
                        if (source.is_paused())
                            r = resume_audio(it->second);
                        else
                            get_logger().warning(
                                std::format("sound_manager::{}: handle {} is not paused", method, it->first));
                        break;
                    case sound_state::paused:
                        r = pause_audio(it->second);
                        break;
                    case sound_state::stopped:
                        r = source.stop();
                        if (r)
                        {
                            m_resource_manager->release_source(source);
                            it = active_audio_.erase(it);
                            continue;
                        }
                        break;
                    case sound_state::initial:
                        std::unreachable();
                }

                if (!r)
                    get_logger().warning(
                        std::format("sound_manager::{}: Failed to operate on handle - {}", method, it->first));

                ++it;
            }
        }

        std::expected<void, error> sound_manager::play(std::unordered_map<std::size_t, active_audio> &active_audio_,
                                                       std::size_t handle,
                                                       const std::string &key,
                                                       float volume,
                                                       float pitch,
                                                       bool loop,
                                                       sound_priority priority,
                                                       std::string_view method,
                                                       float master_category_volume,
                                                       float master_category_pitch,
                                                       bool category_mute,
                                                       bool is_3d,
                                                       const vec3 &position,
                                                       const vec3 &velocity)
        {
            if (!m_resource_manager)
                return std::unexpected(error_handler::make_error(
                    error_code::not_initialized,
                    std::format("sound_manager::{}: sound_manager is not initialized", method)));

            auto buffer = m_resource_manager->get_buffer(key);
            if (!buffer) return std::unexpected(buffer.error());

            std::size_t pool_index;
            auto source = m_resource_manager->acquire_source(pool_index, priority);
            if (!source) return std::unexpected(source.error());

            // The source may have been taken from a playing audio. Its handle must not reach the new one.
            for (auto *audios : {&m_active_sounds, &m_active_music})
                std::erase_if(*audios, [&](const auto &item)
                {
                    if (item.second.m_source_index != pool_index) return false;

                    get_logger().debug(
                        std::format("sound_manager::{}: Dropping replaced audio handle: {}", method, item.first));
                    return true;
                });

            if (auto r = source->get().attach_buffer(buffer->get()); !r)
            {
                m_resource_manager->release_source(source.value());
                return std::unexpected(r.error());
            }

            // m_base_volume below stays unmuted so unmute can restore it.
            float final_volume = effective_volume(volume, master_category_volume, category_mute);
            if (!(source->get().set_volume(final_volume)))
                get_logger().warning(std::format("sound_manager::{}: Failed to set volume for {}", method, key));
            if (!(source->get().set_pitch(pitch * m_master.m_pitch * master_category_pitch)))
                get_logger().warning(std::format("sound_manager::{}: Failed to set pitch for {}", method, key));
            if (!(source->get().set_looping(loop)))
                get_logger().warning(std::format("sound_manager::{}: Failed to set looping for {}", method, key));
            // The source keeps these from its last use, so every play writes them.
            if (!(source->get().set_position(position)))
                get_logger().warning(std::format("sound_manager::{}: Failed to set position for {}", method, key));
            if (!(source->get().set_velocity(velocity)))
                get_logger().warning(std::format("sound_manager::{}: Failed to set velocity for {}", method, key));
            if (!(source->get().set_relative(!is_3d)))
                get_logger().warning(std::format("sound_manager::{}: Failed to set relative for {}", method, key));
            if (auto r = source->get().play(); !r)
            {
                m_resource_manager->release_source(source.value());
                return std::unexpected(r.error());
            }

            active_audio audio;
            audio.m_source_index = pool_index;
            audio.m_base_volume = volume;
            audio.m_base_pitch = pitch;
            audio.m_loop = loop;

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

                sound_source &source = get_source(audio);
                if (!(source.set_volume(final_volume)))
                    get_logger().warning("sound_manager::handle_fade_effects: Failed to update the volume of handle " +
                                         std::to_string(it->first));

                if (finished)
                {
                    if (current_volume == 0.0f)
                    {
                        if (!source.stop())
                            get_logger().warning("sound_manager::handle_fade_effects: Failed to stop handle " +
                                                 std::to_string(it->first) + " when finished to fade out");
                        m_resource_manager->release_source(source);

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
            { return (item.second.m_is_fading && !item.second.m_paused_at) || get_source(item.second).is_playing(); });
        }

        void sound_manager::handle_inactive_audio(std::unordered_map<std::size_t, active_audio> &active_audio_)
        {
            std::erase_if(active_audio_, [this](const auto &item)
            {
                if (m_resource_manager->get_source_allocation(item.second.m_source_index)->get().m_active) return false;

                get_logger().debug("sound_manager::handle_inactive_audio: Cleaning up inactive audio handle: " +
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
            auto manager = resource_manager::create(max_sources);
            if (!manager) return std::unexpected(manager.error());
            m_resource_manager.emplace(std::move(*manager));

            if (auto r = al_call("Set Listener Gain", alListenerf, AL_GAIN, 1.0f); !r)
            {
                m_resource_manager.reset();
                return r;
            }
            return {};
        }

        void sound_manager::shutdown()
        {
            m_active_sounds.clear();
            m_active_music.clear();

            m_master = {};
            m_listener_forward = vec3::forward();
            m_listener_up = vec3::up();

            m_resource_manager.reset();
        }

        std::expected<void, error> sound_manager::upload_file(const std::string &key, const audio_data &audio_data_)
        {
            if (!m_resource_manager)
                return std::unexpected(error_handler::make_error(
                    error_code::not_initialized, "sound_manager::upload_file: sound_manager is not initialized"));

            if (auto r = m_resource_manager->upload_buffer(key, audio_data_); !r) return r;

            get_logger().info("sound_manager::upload_file: Loaded \"" + key + "\"");
            return {};
        }

        void sound_manager::unload_file(const std::string &key)
        {
            if (!m_resource_manager) return;

            m_resource_manager->unload_buffer(key);
            handle_inactive_audio(m_active_sounds);
            handle_inactive_audio(m_active_music);
        }

        bool sound_manager::update()
        {
            auto now = fade_clock::now();

            handle_streaming_audio();
            handle_fade_effects(m_active_sounds, m_master.m_sounds_volume, now, m_master.m_sounds_mute);
            handle_fade_effects(m_active_music, m_master.m_music_volume, now, m_master.m_music_mute);

            return has_playing_or_fading(m_active_sounds) || has_playing_or_fading(m_active_music);
        }

        playback_snapshot sound_manager::snapshot()
        {
            auto read_states = [this](const std::unordered_map<std::size_t, active_audio> &active_audio_)
            {
                std::unordered_map<std::size_t, sound_state> states;
                for (const auto &[handle, audio] : active_audio_)
                    states.emplace(handle, get_source(audio).get_state());
                return states;
            };
            return {read_states(m_active_sounds), read_states(m_active_music)};
        }

        std::expected<void, error> sound_manager::play_sound(
            std::size_t handle, const std::string &key, float volume, float pitch, bool loop, sound_priority priority)
        {
            return play(m_active_sounds, handle, key, volume, pitch, loop, priority, "play_sound",
                        m_master.m_sounds_volume, m_master.m_sounds_pitch, m_master.m_sounds_mute);
        }

        std::expected<void, error> sound_manager::play_sound3d(std::size_t handle,
                                                               const std::string &key,
                                                               const vec3 &position,
                                                               const vec3 &velocity,
                                                               float volume,
                                                               float pitch,
                                                               bool loop,
                                                               sound_priority priority)
        {
            return play(m_active_sounds, handle, key, volume, pitch, loop, priority, "play_sound3d",
                        m_master.m_sounds_volume, m_master.m_sounds_pitch, m_master.m_sounds_mute, true, position,
                        velocity);
        }

        std::expected<void, error> sound_manager::play_music(
            std::size_t handle, const std::string &key, float volume, float pitch, bool loop, sound_priority priority)
        {
            return play(m_active_music, handle, key, volume, pitch, loop, priority, "play_music",
                        m_master.m_music_volume, m_master.m_music_pitch, m_master.m_music_mute);
        }

        std::expected<void, error> sound_manager::pause_sound(std::size_t handle)
        {
            return audio_operation(m_active_sounds, handle, sound_state::paused, "pause_sound");
        }

        std::expected<void, error> sound_manager::pause_music(std::size_t handle)
        {
            return audio_operation(m_active_music, handle, sound_state::paused, "pause_music");
        }

        void sound_manager::pause_all_sounds()
        {
            audio_operation_all(m_active_sounds, sound_state::paused, "pause_all_sounds");
        }

        void sound_manager::pause_all_music()
        {
            audio_operation_all(m_active_music, sound_state::paused, "pause_all_music");
        }

        void sound_manager::pause_all()
        {
            audio_operation_all(m_active_sounds, sound_state::paused, "pause_all");
            audio_operation_all(m_active_music, sound_state::paused, "pause_all");
        }

        std::expected<void, error> sound_manager::resume_sound(std::size_t handle)
        {
            return audio_operation(m_active_sounds, handle, sound_state::playing, "resume_sound");
        }

        std::expected<void, error> sound_manager::resume_music(std::size_t handle)
        {
            return audio_operation(m_active_music, handle, sound_state::playing, "resume_music");
        }

        void sound_manager::resume_all_sounds()
        {
            audio_operation_all(m_active_sounds, sound_state::playing, "resume_all_sounds");
        }

        void sound_manager::resume_all_music()
        {
            audio_operation_all(m_active_music, sound_state::playing, "resume_all_music");
        }

        void sound_manager::resume_all()
        {
            audio_operation_all(m_active_sounds, sound_state::playing, "resume_all");
            audio_operation_all(m_active_music, sound_state::playing, "resume_all");
        }

        std::expected<void, error> sound_manager::stop_sound(std::size_t handle)
        {
            return audio_operation(m_active_sounds, handle, sound_state::stopped, "stop_sound");
        }

        std::expected<void, error> sound_manager::stop_music(std::size_t handle)
        {
            return audio_operation(m_active_music, handle, sound_state::stopped, "stop_music");
        }

        void sound_manager::stop_all_sounds()
        {
            audio_operation_all(m_active_sounds, sound_state::stopped, "stop_all_sounds");
        }

        void sound_manager::stop_all_music()
        {
            audio_operation_all(m_active_music, sound_state::stopped, "stop_all_music");
        }

        void sound_manager::stop_all()
        {
            audio_operation_all(m_active_sounds, sound_state::stopped, "stop_all");
            audio_operation_all(m_active_music, sound_state::stopped, "stop_all");
        }

        std::expected<void, error> sound_manager::set_sound_volume(std::size_t handle, float volume)
        {
            return set_audio_volume(m_active_sounds, handle, "set_sound_volume", volume, m_master.m_sounds_volume,
                                    m_master.m_sounds_mute);
        }

        std::expected<void, error> sound_manager::set_music_volume(std::size_t handle, float volume)
        {
            return set_audio_volume(m_active_music, handle, "set_music_volume", volume, m_master.m_music_volume,
                                    m_master.m_music_mute);
        }

        std::expected<void, error> sound_manager::set_sound_pitch(std::size_t handle, float pitch)
        {
            return set_audio_pitch(m_active_sounds, handle, "set_sound_pitch", pitch, m_master.m_sounds_pitch);
        }

        std::expected<void, error> sound_manager::set_music_pitch(std::size_t handle, float pitch)
        {
            return set_audio_pitch(m_active_music, handle, "set_music_pitch", pitch, m_master.m_music_pitch);
        }

        std::expected<void, error> sound_manager::set_sound_position(std::size_t handle, const vec3 &position)
        {
            return set_audio_property(m_active_sounds, handle, property_type::position, "set_sound_position", position);
        }

        std::expected<void, error> sound_manager::set_sound_velocity(std::size_t handle, const vec3 &velocity)
        {
            return set_audio_property(m_active_sounds, handle, property_type::velocity, "set_sound_velocity", velocity);
        }

        std::expected<void, error> sound_manager::fade_in_sound(std::size_t handle,
                                                                const std::string &key,
                                                                float duration,
                                                                float volume,
                                                                float pitch,
                                                                bool loop,
                                                                sound_priority priority)
        {
            if (auto r = play(m_active_sounds, handle, key, 0.0f, pitch, loop, priority, "fade_in_sound",
                              m_master.m_sounds_volume, m_master.m_sounds_pitch, m_master.m_sounds_mute);
                !r)
                return r;

            active_audio &audio = m_active_sounds.at(handle);
            audio.m_base_volume = volume;
            start_fade(audio, 0.0f, volume, duration);
            return {};
        }

        std::expected<void, error> sound_manager::fade_in_music(std::size_t handle,
                                                                const std::string &key,
                                                                float duration,
                                                                float volume,
                                                                float pitch,
                                                                bool loop,
                                                                sound_priority priority)
        {
            if (auto r = play(m_active_music, handle, key, 0.0f, pitch, loop, priority, "fade_in_music",
                              m_master.m_music_volume, m_master.m_music_pitch, m_master.m_music_mute);
                !r)
                return r;

            active_audio &audio = m_active_music.at(handle);
            audio.m_base_volume = volume;
            start_fade(audio, 0.0f, volume, duration);
            return {};
        }

        std::expected<void, error> sound_manager::fade_out_sound(std::size_t handle, float duration)
        {
            return fade_to_volume(m_active_sounds, handle, 0.0f, duration, "fade_out_sound");
        }

        std::expected<void, error> sound_manager::fade_out_music(std::size_t handle, float duration)
        {
            return fade_to_volume(m_active_music, handle, 0.0f, duration, "fade_out_music");
        }

        std::expected<void, error> sound_manager::fade_to_volume_sound(std::size_t handle,
                                                                       float target_volume,
                                                                       float duration)
        {
            return fade_to_volume(m_active_sounds, handle, target_volume, duration, "fade_to_volume_sound");
        }

        std::expected<void, error> sound_manager::fade_to_volume_music(std::size_t handle,
                                                                       float target_volume,
                                                                       float duration)
        {
            return fade_to_volume(m_active_music, handle, target_volume, duration, "fade_to_volume_music");
        }

        void sound_manager::set_master(const master_values &master)
        {
            m_master = master;
            update_all_volume();
            update_all_pitch();
        }

        void sound_manager::set_master_volume(float volume)
        {
            m_master.m_volume = volume;
            update_all_volume();
        }

        void sound_manager::set_master_sounds_volume(float volume)
        {
            m_master.m_sounds_volume = volume;
            update_all_sounds_volume();
        }

        void sound_manager::set_master_music_volume(float volume)
        {
            m_master.m_music_volume = volume;
            update_all_music_volume();
        }

        void sound_manager::set_master_pitch(float pitch)
        {
            m_master.m_pitch = pitch;
            update_all_pitch();
        }

        void sound_manager::set_master_sounds_pitch(float pitch)
        {
            m_master.m_sounds_pitch = pitch;
            update_all_sounds_pitch();
        }

        void sound_manager::set_master_music_pitch(float pitch)
        {
            m_master.m_music_pitch = pitch;
            update_all_music_pitch();
        }

        void sound_manager::mute_all_sounds()
        {
            m_master.m_sounds_mute = true;
            update_all_sounds_volume();
        }

        void sound_manager::mute_all_music()
        {
            m_master.m_music_mute = true;
            update_all_music_volume();
        }

        void sound_manager::mute_all()
        {
            m_master.m_mute = true;
            update_all_volume();
        }

        void sound_manager::unmute_all_sounds()
        {
            m_master.m_sounds_mute = false;
            update_all_sounds_volume();
        }

        void sound_manager::unmute_all_music()
        {
            m_master.m_music_mute = false;
            update_all_music_volume();
        }

        void sound_manager::unmute_all()
        {
            m_master.m_mute = m_master.m_sounds_mute = m_master.m_music_mute = false;

            update_all_volume();
        }

        std::expected<void, error> sound_manager::update_listener(const vec3 &position,
                                                                  const vec3 &velocity,
                                                                  const vec3 &forward,
                                                                  const vec3 &up)
        {
            if (auto r = set_listener_position(position); !r) return r;
            if (auto r = set_listener_velocity(velocity); !r) return r;

            return set_listener_orientation_impl(forward, up);
        }

        std::expected<void, error> sound_manager::set_listener_position(const vec3 &position)
        {
            ALfloat pos[3] = {position.x, position.y, position.z};
            return al_call("Set Listener Position", alListenerfv, AL_POSITION, pos);
        }

        std::expected<void, error> sound_manager::set_listener_velocity(const vec3 &velocity)
        {
            ALfloat vel[3] = {velocity.x, velocity.y, velocity.z};
            return al_call("Set Listener Velocity", alListenerfv, AL_VELOCITY, vel);
        }

        std::expected<void, error> sound_manager::set_listener_forward(const vec3 &forward)
        {
            return set_listener_orientation_impl(forward, m_listener_up);
        }

        std::expected<void, error> sound_manager::set_listener_up(const vec3 &up)
        {
            return set_listener_orientation_impl(m_listener_forward, up);
        }
    } // namespace internal
} // namespace soundcoe
