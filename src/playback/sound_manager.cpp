#include <soundcoe/playback/sound_manager.hpp>
#include <soundcoe/core/error_handler.hpp>
#include <soundcoe/resources/audio_data.hpp>
#include <soundcoe/resources/sound_buffer.hpp>
#include <soundcoe/resources/sound_source.hpp>
#include <soundcoe_config.hpp>
#include <AL/al.h>
#include <algorithm>
#include <filesystem>
#include <format>
#include <initializer_list>
#include <memory>
#include <system_error>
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

            [[nodiscard]] std::unexpected<error> not_initialized(const std::string &method)
            {
                return std::unexpected(error_handler::make_error(
                    error_code::not_initialized,
                    std::format("sound_manager::{}: sound_manager is not initialized", method)));
            }
        } // namespace

        bool sound_manager::is_file_in_use(const std::string &key)
        {
            auto uses_file = [&](const auto &item)
            {
                if (item.second.m_key != key) return false;

                // A freed source no longer uses the file, even while its handle is still in the map
                auto allocation = m_resource_manager.get_source_allocation(item.second.m_source_index);
                return allocation && allocation->get().m_active;
            };
            return std::ranges::any_of(m_active_sounds, uses_file) || std::ranges::any_of(m_active_music, uses_file);
        }

        std::expected<void, error> sound_manager::load_file(const std::string &key)
        {
            auto data = audio_data::load_from_file(key);
            if (!data) return std::unexpected(data.error());

            const std::size_t upload = ++m_last_upload;
            auto evicted = m_cache_index.insert(key, static_cast<std::size_t>(data->get_pcm_data_size()), upload,
                                                [this](const std::string &cached) { return is_file_in_use(cached); });
            if (!evicted) return std::unexpected(evicted.error());

            for (const auto &evicted_key : *evicted)
                m_resource_manager.unload_buffer(evicted_key);

            if (auto r = m_resource_manager.upload_buffer(key, *data); !r)
            {
                m_cache_index.remove_upload(key, upload);
                return r;
            }

            logcoe::info("sound_manager::load_file: Loaded \"" + key + "\"");
            return {};
        }

        std::expected<void, error> sound_manager::load_scene_impl(const std::string &scene_name)
        {
            auto keys = cache_index::scan_scene(m_cache_index.get_audio_root(), scene_name);
            if (!keys) return std::unexpected(keys.error());

            if (m_cache_index.is_scene_loaded(scene_name))
            {
                logcoe::warning("sound_manager::load_scene: Scene is already loaded: \"" + scene_name + "\"");
                return {};
            }

            // One bad file doesn't fail the whole scene
            std::size_t failed_count = 0;
            for (const auto &key : *keys)
            {
                if (m_cache_index.contains(key)) continue;
                if (!load_file(key)) ++failed_count;
            }

            if (failed_count > 0)
                logcoe::warning(std::format("sound_manager::load_scene: {} of {} files failed to load", failed_count,
                                            keys->size()));

            m_cache_index.add_scene(scene_name);
            return {};
        }

        bool sound_manager::is_category_muted(bool category_mute) const
        {
            return m_mute || category_mute;
        }

        float sound_manager::effective_volume(float base, float category_master, bool category_mute) const
        {
            return is_category_muted(category_mute) ? 0.0f : base * m_master_volume * category_master;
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
            if (auto r = error_handler::check_openal_error("Set Listener Position"); !r) return r;
            m_listener_position = position;
            return {};
        }

        std::expected<void, error> sound_manager::set_listener_velocity_impl(const vec3 &velocity)
        {
            ALfloat vel[3] = {velocity.x, velocity.y, velocity.z};
            alListenerfv(AL_VELOCITY, vel);
            if (auto r = error_handler::check_openal_error("Set Listener Velocity"); !r) return r;
            m_listener_velocity = velocity;
            return {};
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

            if (duration <= 0.0f)
                return std::unexpected(error_handler::make_error(
                    error_code::invalid_argument,
                    std::format("sound_manager::{}: Fade duration must be positive", method)));

            if (target_volume < 0.0f)
                return std::unexpected(error_handler::make_error(
                    error_code::invalid_argument,
                    std::format("sound_manager::{}: Fade target volume must be non-negative", method)));

            auto &[it, source] = *found;
            active_audio &audio = it->second;

            if (!(source->is_playing()))
                return std::unexpected(error_handler::make_error(
                    error_code::invalid_state,
                    std::format("sound_manager::{}: Cannot fade_to_volume audio that is not playing.", method)));

            audio.m_is_fading = true;
            audio.m_fade_start_volume = audio.m_base_volume;
            audio.m_fade_target_volume = target_volume;
            audio.m_fade_duration = duration;
            audio.m_fade_start = fade_clock::now();
            return {};
        }

        std::expected<void, error> sound_manager::fade(std::unordered_map<std::size_t, active_audio> &active_audio_,
                                                       std::size_t handle,
                                                       bool fade_in,
                                                       float duration,
                                                       const std::string &method)
        {
            auto found = find_active_source(m_resource_manager, active_audio_, handle, method);
            if (!found) return std::unexpected(found.error());

            if (duration <= 0.0f)
                return std::unexpected(error_handler::make_error(
                    error_code::invalid_argument,
                    std::format("sound_manager::{}: Fade duration must be positive", method)));

            auto &[it, source] = *found;
            active_audio &audio = it->second;

            if (!fade_in && !(source->is_playing()))
                return std::unexpected(error_handler::make_error(
                    error_code::invalid_state,
                    std::format("sound_manager::{}: Cannot fade out audio that is not playing.", method)));

            audio.m_is_fading = true;
            audio.m_fade_start_volume = fade_in ? 0.0f : audio.m_base_volume;
            audio.m_fade_target_volume = fade_in ? audio.m_base_volume : 0.0f;
            audio.m_fade_duration = duration;
            audio.m_fade_start = fade_clock::now();
            return {};
        }

        std::expected<bool, error> sound_manager::check_audio_state(
            std::unordered_map<std::size_t, active_audio> &active_audio_,
            std::size_t handle,
            sound_state state,
            const std::string &method)
        {
            auto found = find_active_source(m_resource_manager, active_audio_, handle, method);
            if (!found) return std::unexpected(found.error());

            auto &source = found->second;
            if (state == sound_state::playing) return source->is_playing();
            if (state == sound_state::paused) return source->is_paused();
            if (state == sound_state::stopped) return source->is_stopped();

            return invalid_operation_type(method);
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

            if (volume < 0.0f)
                return std::unexpected(
                    error_handler::make_error(error_code::invalid_argument,
                                              std::format("sound_manager::{}: Volume must be non-negative", method)));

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

            if (pitch <= 0.0f)
                return std::unexpected(error_handler::make_error(
                    error_code::invalid_argument, std::format("sound_manager::{}: Pitch must be positive", method)));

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
            if (operation == sound_state::playing) return source->play();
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

        std::expected<std::size_t, error> sound_manager::play(
            std::unordered_map<std::size_t, active_audio> &active_audio_,
            const std::string &filename,
            float volume,
            float pitch,
            bool loop,
            sound_priority priority,
            std::atomic<std::size_t> &next_handle,
            const std::string &method,
            float master_category_volume,
            float master_category_pitch,
            bool category_mute,
            bool is_3d,
            const vec3 &position,
            const vec3 &velocity)
        {
            if (!m_initialized) return not_initialized(method);

            auto key = m_cache_index.find_file(filename);
            if (!key) return std::unexpected(key.error());

            if (!m_cache_index.contains(*key))
            {
                if (auto r = load_file(*key); !r) return std::unexpected(r.error());
            }
            m_cache_index.mark_used(*key);

            auto buffer = m_resource_manager.get_buffer(*key);
            if (!buffer) return std::unexpected(buffer.error());

            // Drop the entries of freed sources before one is taken again. Must stay after load_file, which can evict a
            // buffer and free its sources.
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
                logcoe::warning("sound_manager::" + method + ": Failed to set volume for " + filename);
            if (!(source->get().set_pitch(pitch * m_master_pitch * master_category_pitch)))
                logcoe::warning("sound_manager::" + method + ": Failed to set pitch for " + filename);
            if (!(source->get().set_looping(loop)))
                logcoe::warning("sound_manager::" + method + ": Failed to set looping for " + filename);
            if (is_3d)
            {
                if (!(source->get().set_position(position)))
                    logcoe::warning("sound_manager::" + method + ": Failed to set position for " + filename);
                if (!(source->get().set_velocity(velocity)))
                    logcoe::warning("sound_manager::" + method + ": Failed to set velocity for " + filename);
            }
            if (auto r = source->get().play(); !r)
            {
                m_resource_manager.release_source(source.value());
                return std::unexpected(r.error());
            }

            active_audio audio;
            audio.m_source_index = pool_index;
            audio.m_key = std::move(*key);
            audio.m_base_volume = volume;
            audio.m_base_pitch = pitch;
            audio.m_loop = loop;
            audio.m_stream = buffer->get().is_streaming();

            active_audio_[next_handle] = std::move(audio);

            return next_handle++;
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

        sound_manager::sound_manager()
            : m_resource_manager(), m_cache_index(), m_next_sound_handle(1), m_next_music_handle(1), m_active_sounds(),
              m_active_music(), m_listener_position(), m_listener_velocity(), m_listener_forward(), m_listener_up()
        {
        }

        sound_manager::~sound_manager()
        {
            shutdown();
        }

        std::expected<void, error> sound_manager::initialize(const std::string &audio_root_directory,
                                                             std::size_t max_sources,
                                                             std::size_t max_cache_size_mb,
                                                             const std::string &sound_subdir,
                                                             const std::string &music_subdir,
                                                             LogLevel level)
        {
            std::lock_guard<std::mutex> lock(m_mutex);

            if (m_initialized)
                return std::unexpected(error_handler::make_error(
                    error_code::already_initialized,
                    "sound_manager::initialize: Need to shutdown sound_manager before initialize it again"));

            logcoe::initialize(level, "soundcoe");

            auto fail = [](const error &e)
            {
                logcoe::shutdown();
                return std::unexpected(e);
            };

            if (audio_root_directory.empty())
                return fail(error_handler::make_error(
                    error_code::invalid_argument, "sound_manager::initialize: Audio root directory cannot be empty"));

            std::error_code ec;
            if (!std::filesystem::exists(audio_root_directory, ec) ||
                !std::filesystem::is_directory(audio_root_directory, ec))
                return fail(error_handler::make_error(
                    error_code::directory_not_found,
                    "sound_manager::initialize: Audio root directory does not exist or is not a directory: " +
                        audio_root_directory));

            auto audio_root = std::filesystem::absolute(audio_root_directory, ec);
            if (ec)
                return fail(
                    error_handler::make_filesystem_error("sound_manager::initialize", audio_root_directory, ec));

            if (auto r = m_resource_manager.initialize(max_sources); !r) return fail(r.error());

            m_cache_index = cache_index(audio_root.lexically_normal(), max_cache_size_mb * 1024 * 1024);

            m_sound_subdir = sound_subdir + "/";
            m_music_subdir = music_subdir + "/";

            alListenerf(AL_GAIN, 1.0f);

            std::filesystem::path root_directory(audio_root_directory);
            std::filesystem::path general_audio_directory(root_directory / "general");
            if (std::filesystem::exists(general_audio_directory, ec) &&
                std::filesystem::is_directory(general_audio_directory, ec))
            {
                if (auto r = load_scene_impl("general"); !r)
                {
                    m_cache_index = cache_index();
                    m_resource_manager.shutdown();
                    return fail(r.error());
                }
            }
            else
                logcoe::warning("sound_manager::initialize: There is no general audio subdirectory");

            m_initialized = true;
            logcoe::info("sound_manager::initialize: sound_manager initialized successfully");
            return {};
        }

        void sound_manager::shutdown()
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            logcoe::info("sound_manager::shutdown() called");

            m_next_sound_handle = 1;
            m_next_music_handle = 1;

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

            m_listener_position = vec3::zero();
            m_listener_velocity = vec3::zero();
            m_listener_forward = vec3::zero();
            m_listener_up = vec3::zero();

            m_cache_index = cache_index();
            m_resource_manager.shutdown();
            logcoe::info("sound_manager::shutdown() completed");
            logcoe::shutdown();
            m_initialized = false;
        }

        bool sound_manager::is_initialized() const
        {
            std::lock_guard<std::mutex> lock(m_mutex);

            return m_initialized;
        }

        std::expected<void, error> sound_manager::load_scene(const std::string &scene_name)
        {
            std::lock_guard<std::mutex> lock(m_mutex);

            if (!m_initialized) return not_initialized("load_scene");

            return load_scene_impl(scene_name);
        }

        std::expected<void, error> sound_manager::unload_scene(const std::string &scene_name)
        {
            std::lock_guard<std::mutex> lock(m_mutex);

            if (!m_initialized) return not_initialized("unload_scene");

            for (const auto &key : m_cache_index.remove_scene(scene_name))
                m_resource_manager.unload_buffer(key);
            return {};
        }

        bool sound_manager::is_scene_loaded(const std::string &scene_name) const
        {
            std::lock_guard<std::mutex> lock(m_mutex);

            return m_cache_index.is_scene_loaded(scene_name);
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

        std::expected<sound_handle, error> sound_manager::play_sound(
            const std::string &filename, float volume, float pitch, bool loop, sound_priority priority)
        {
            std::lock_guard<std::mutex> lock(m_mutex);

            return play(m_active_sounds, m_sound_subdir + filename, volume, pitch, loop, priority, m_next_sound_handle,
                        "play_sound", m_master_sounds_volume, m_master_sounds_pitch, m_sounds_mute);
        }

        std::expected<sound_handle, error> sound_manager::play_sound3d(const std::string &filename,
                                                                       const vec3 &position,
                                                                       const vec3 &velocity,
                                                                       float volume,
                                                                       float pitch,
                                                                       bool loop,
                                                                       sound_priority priority)
        {
            std::lock_guard<std::mutex> lock(m_mutex);

            return play(m_active_sounds, m_sound_subdir + filename, volume, pitch, loop, priority, m_next_sound_handle,
                        "play_sound3d", m_master_sounds_volume, m_master_sounds_pitch, m_sounds_mute, true, position,
                        velocity);
        }

        std::expected<music_handle, error> sound_manager::play_music(
            const std::string &filename, float volume, float pitch, bool loop, sound_priority priority)
        {
            std::lock_guard<std::mutex> lock(m_mutex);

            return play(m_active_music, m_music_subdir + filename, volume, pitch, loop, priority, m_next_music_handle,
                        "play_music", m_master_music_volume, m_master_music_pitch, m_music_mute);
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

            auto r = check_audio_state(m_active_sounds, handle, sound_state::paused, "resume_sound");
            if (!r) return std::unexpected(r.error());
            if (!*r)
                return std::unexpected(error_handler::make_error(error_code::invalid_state,
                                                                 "sound_manager::resume_sound: Sound is not paused"));

            return audio_operation(m_active_sounds, handle, sound_state::playing, "resume_sound");
        }

        std::expected<void, error> sound_manager::resume_music(music_handle handle)
        {
            std::lock_guard<std::mutex> lock(m_mutex);

            auto r = check_audio_state(m_active_music, handle, sound_state::paused, "resume_music");
            if (!r) return std::unexpected(r.error());
            if (!*r)
                return std::unexpected(error_handler::make_error(error_code::invalid_state,
                                                                 "sound_manager::resume_music: Music is not paused"));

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

        std::expected<bool, error> sound_manager::is_sound_playing(sound_handle handle)
        {
            std::lock_guard<std::mutex> lock(m_mutex);

            return check_audio_state(m_active_sounds, handle, sound_state::playing, "is_sound_playing");
        }

        std::expected<bool, error> sound_manager::is_music_playing(music_handle handle)
        {
            std::lock_guard<std::mutex> lock(m_mutex);

            return check_audio_state(m_active_music, handle, sound_state::playing, "is_music_playing");
        }

        std::expected<bool, error> sound_manager::is_sound_paused(sound_handle handle)
        {
            std::lock_guard<std::mutex> lock(m_mutex);

            return check_audio_state(m_active_sounds, handle, sound_state::paused, "is_sound_paused");
        }

        std::expected<bool, error> sound_manager::is_music_paused(music_handle handle)
        {
            std::lock_guard<std::mutex> lock(m_mutex);

            return check_audio_state(m_active_music, handle, sound_state::paused, "is_music_paused");
        }

        std::expected<bool, error> sound_manager::is_sound_stopped(sound_handle handle)
        {
            std::lock_guard<std::mutex> lock(m_mutex);

            return check_audio_state(m_active_sounds, handle, sound_state::stopped, "is_sound_stopped");
        }

        std::expected<bool, error> sound_manager::is_music_stopped(music_handle handle)
        {
            std::lock_guard<std::mutex> lock(m_mutex);

            return check_audio_state(m_active_music, handle, sound_state::stopped, "is_music_stopped");
        }

        std::size_t sound_manager::get_active_sounds_count() const
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            return m_active_sounds.size();
        }

        std::size_t sound_manager::get_active_music_count() const
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            return m_active_music.size();
        }

        std::expected<sound_handle, error> sound_manager::fade_in_sound(
            const std::string &filename, float duration, float volume, float pitch, bool loop, sound_priority priority)
        {
            std::lock_guard<std::mutex> lock(m_mutex);

            if (duration <= 0.0f)
                return std::unexpected(error_handler::make_error(
                    error_code::invalid_argument, "sound_manager::fade_in_sound: Fade duration must be positive"));

            auto handle =
                play(m_active_sounds, m_sound_subdir + filename, 0.0f, pitch, loop, priority, m_next_sound_handle,
                     "fade_in_sound", m_master_sounds_volume, m_master_sounds_pitch, m_sounds_mute);

            if (!handle) return std::unexpected(handle.error());

            active_audio &sound = m_active_sounds[*handle];
            sound.m_base_volume = volume;

            if (auto r = fade(m_active_sounds, *handle, true, duration, "fade_in_sound"); !r)
            {
                if (auto rollback = audio_operation(m_active_sounds, *handle, sound_state::stopped, "fade_in_sound");
                    !rollback)
                    logcoe::warning("sound_manager::fade_in_sound: Failed to stop the sound after the fade failed: " +
                                    rollback.error().message);
                return std::unexpected(r.error());
            }

            return *handle;
        }

        std::expected<music_handle, error> sound_manager::fade_in_music(
            const std::string &filename, float duration, float volume, float pitch, bool loop, sound_priority priority)
        {
            std::lock_guard<std::mutex> lock(m_mutex);

            if (duration <= 0.0f)
                return std::unexpected(error_handler::make_error(
                    error_code::invalid_argument, "sound_manager::fade_in_music: Fade duration must be positive"));

            auto handle =
                play(m_active_music, m_music_subdir + filename, 0.0f, pitch, loop, priority, m_next_music_handle,
                     "fade_in_music", m_master_music_volume, m_master_music_pitch, m_music_mute);
            if (!handle) return std::unexpected(handle.error());

            active_audio &music = m_active_music[*handle];
            music.m_base_volume = volume;

            if (auto r = fade(m_active_music, *handle, true, duration, "fade_in_music"); !r)
            {
                if (auto rollback = audio_operation(m_active_music, *handle, sound_state::stopped, "fade_in_music");
                    !rollback)
                    logcoe::warning("sound_manager::fade_in_music: Failed to stop the music after the fade failed: " +
                                    rollback.error().message);
                return std::unexpected(r.error());
            }

            return *handle;
        }

        std::expected<void, error> sound_manager::fade_out_sound(sound_handle handle, float duration)
        {
            std::lock_guard<std::mutex> lock(m_mutex);

            return fade(m_active_sounds, handle, false, duration, "fade_out_sound");
        }

        std::expected<void, error> sound_manager::fade_out_music(music_handle handle, float duration)
        {
            std::lock_guard<std::mutex> lock(m_mutex);

            return fade(m_active_music, handle, false, duration, "fade_out_music");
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

        float sound_manager::get_master_volume() const
        {
            std::lock_guard<std::mutex> lock(m_mutex);

            return m_master_volume;
        }

        float sound_manager::get_master_sounds_volume() const
        {
            std::lock_guard<std::mutex> lock(m_mutex);

            return m_master_sounds_volume;
        }

        float sound_manager::get_master_music_volume() const
        {
            std::lock_guard<std::mutex> lock(m_mutex);

            return m_master_music_volume;
        }

        float sound_manager::get_master_pitch() const
        {
            std::lock_guard<std::mutex> lock(m_mutex);

            return m_master_pitch;
        }

        float sound_manager::get_master_sounds_pitch() const
        {
            std::lock_guard<std::mutex> lock(m_mutex);

            return m_master_sounds_pitch;
        }

        float sound_manager::get_master_music_pitch() const
        {
            std::lock_guard<std::mutex> lock(m_mutex);

            return m_master_music_pitch;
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

        bool sound_manager::is_muted() const
        {
            std::lock_guard<std::mutex> lock(m_mutex);

            return m_mute;
        }

        bool sound_manager::is_sounds_muted() const
        {
            std::lock_guard<std::mutex> lock(m_mutex);

            return m_sounds_mute;
        }

        bool sound_manager::is_music_muted() const
        {
            std::lock_guard<std::mutex> lock(m_mutex);

            return m_music_mute;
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

        vec3 sound_manager::get_listener_position()
        {
            std::lock_guard<std::mutex> lock(m_mutex);

            return m_listener_position;
        }

        vec3 sound_manager::get_listener_velocity()
        {
            std::lock_guard<std::mutex> lock(m_mutex);

            return m_listener_velocity;
        }

        vec3 sound_manager::get_listener_forward()
        {
            std::lock_guard<std::mutex> lock(m_mutex);

            return m_listener_forward;
        }

        vec3 sound_manager::get_listener_up()
        {
            std::lock_guard<std::mutex> lock(m_mutex);

            return m_listener_up;
        }

        bool sound_manager::is_handle_valid(std::size_t handle)
        {
            return handle != INVALID_SOUND_HANDLE;
        }
    } // namespace internal
} // namespace soundcoe
