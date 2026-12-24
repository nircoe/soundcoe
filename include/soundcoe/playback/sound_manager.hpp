#pragma once

#include <soundcoe/core/error.hpp>
#include <soundcoe/core/types.hpp>
#include <soundcoe/resources/audio_data.hpp>
#include <soundcoe/resources/resource_manager.hpp>
#include <chrono>
#include <cstddef>
#include <expected>
#include <mutex>
#include <string>
#include <unordered_map>

namespace soundcoe
{
    constexpr sound_handle INVALID_SOUND_HANDLE = 0;
    constexpr music_handle INVALID_MUSIC_HANDLE = 0;

    namespace internal
    {
        struct active_audio
        {
            std::size_t m_source_index;
            std::size_t m_stream_buffer_size = 0;
            std::chrono::steady_clock::time_point m_fade_start;
            float m_base_volume;
            float m_base_pitch;
            float m_stream_position = 0.0f;
            float m_fade_duration = 0.0f;
            float m_fade_start_volume = 0.0f;
            float m_fade_target_volume = 0.0f;
            bool m_loop;
            bool m_stream = false;
            bool m_stream_needs_refill = false;
            bool m_is_fading = false;
        };

        // The real state of each handle, read from OpenAL.
        struct playback_snapshot
        {
            std::unordered_map<sound_handle, sound_state> m_sounds;
            std::unordered_map<music_handle, sound_state> m_music;
        };

        class sound_manager
        {
            resource_manager m_resource_manager;
            std::mutex m_mutex;
            std::unordered_map<sound_handle, active_audio> m_active_sounds;
            std::unordered_map<music_handle, active_audio> m_active_music;

            float m_master_volume = 1.0f;
            float m_master_sounds_volume = 1.0f;
            float m_master_music_volume = 1.0f;
            float m_master_pitch = 1.0f;
            float m_master_sounds_pitch = 1.0f;
            float m_master_music_pitch = 1.0f;

            vec3 m_listener_forward;
            vec3 m_listener_up;

            bool m_mute = false;
            bool m_sounds_mute = false;
            bool m_music_mute = false;

            template <typename Setter, typename Getter>
            void update_all_audio_property(std::unordered_map<std::size_t, active_audio> &active_audio_,
                                           Setter set_property,
                                           Getter get_base_property,
                                           float master_multiplier,
                                           float category_multiplier)
            {
                for (auto it = active_audio_.begin(); it != active_audio_.end();)
                {
                    auto source_allocation = m_resource_manager.get_source_allocation(it->second.m_source_index);
                    if (!(source_allocation.has_value()) || !(source_allocation.value().get().m_active))
                    {
                        it = active_audio_.erase(it);
                        continue;
                    }

                    float final_value = get_base_property(it->second) * master_multiplier * category_multiplier;
                    set_property(source_allocation.value().get().m_source, final_value);
                    ++it;
                }
            }

            [[nodiscard]] bool is_category_muted(bool category_mute) const;
            [[nodiscard]] float effective_volume(float base, float category_master, bool category_mute) const;
            void start_fade(active_audio &audio, float start_volume, float target_volume, float duration);
            void end_fade(active_audio &audio);

            void update_all_sounds_volume();
            void update_all_music_volume();
            void update_all_volume();
            void update_all_sounds_pitch();
            void update_all_music_pitch();
            void update_all_pitch();

            [[nodiscard]] std::expected<void, error> set_listener_position_impl(const vec3 &position);
            [[nodiscard]] std::expected<void, error> set_listener_velocity_impl(const vec3 &velocity);
            [[nodiscard]] std::expected<void, error> set_listener_orientation_impl(const vec3 &forward, const vec3 &up);

            [[nodiscard]] std::expected<void, error> fade_to_volume(
                std::unordered_map<std::size_t, active_audio> &active_audio_,
                std::size_t handle,
                float target_volume,
                float duration,
                const std::string &method);

            [[nodiscard]] std::expected<void, error> set_audio_volume(
                std::unordered_map<std::size_t, active_audio> &active_audio_,
                std::size_t handle,
                const std::string &method,
                float volume,
                float category_master,
                bool category_mute);
            [[nodiscard]] std::expected<void, error> set_audio_pitch(
                std::unordered_map<std::size_t, active_audio> &active_audio_,
                std::size_t handle,
                const std::string &method,
                float pitch,
                float category_pitch);

            [[nodiscard]] std::expected<void, error> set_audio_property(
                std::unordered_map<std::size_t, active_audio> &active_audio_,
                std::size_t handle,
                property_type type,
                const std::string &method,
                float value,
                float y = 0.0f,
                float z = 0.0f);

            [[nodiscard]] std::expected<void, error> audio_operation(
                std::unordered_map<std::size_t, active_audio> &active_audio_,
                std::size_t handle,
                sound_state operation,
                const std::string &method);
            [[nodiscard]] std::expected<void, error> audio_operation_all(
                std::unordered_map<std::size_t, active_audio> &active_audio_,
                sound_state operation,
                const std::string &method);

            [[nodiscard]] std::expected<void, error> play(std::unordered_map<std::size_t, active_audio> &active_audio_,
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
                                                          bool is_3d = false,
                                                          const vec3 &position = vec3::zero(),
                                                          const vec3 &velocity = vec3::zero());

            void handle_streaming_audio();
            void handle_fade_effects(std::unordered_map<std::size_t, active_audio> &active_audio_,
                                     float category_multiplier,
                                     std::chrono::steady_clock::time_point now,
                                     bool category_mute);
            [[nodiscard]] bool has_playing_or_fading(
                const std::unordered_map<std::size_t, active_audio> &active_audio_);
            void handle_inactive_audio(std::unordered_map<std::size_t, active_audio> &active_audio_);

        public:
            sound_manager();
            ~sound_manager();

            [[nodiscard]] std::expected<void, error> initialize(std::size_t max_sources = 64);
            void shutdown();

            [[nodiscard]] std::expected<void, error> upload_file(const std::string &key, const audio_data &audio_data_);
            // Also stops what plays the file. An unknown key does nothing.
            void unload_file(const std::string &key);

            // Returns true while anything is playing or fading.
            bool update();
            // Leaves out audio whose source was freed.
            [[nodiscard]] playback_snapshot snapshot();

            [[nodiscard]] std::expected<void, error> play_sound(sound_handle handle,
                                                                const std::string &key,
                                                                float volume = 1.0f,
                                                                float pitch = 1.0f,
                                                                bool loop = false,
                                                                sound_priority priority = sound_priority::medium);
            [[nodiscard]] std::expected<void, error> play_sound3d(sound_handle handle,
                                                                  const std::string &key,
                                                                  const vec3 &position,
                                                                  const vec3 &velocity = vec3::zero(),
                                                                  float volume = 1.0f,
                                                                  float pitch = 1.0f,
                                                                  bool loop = false,
                                                                  sound_priority priority = sound_priority::medium);
            [[nodiscard]] std::expected<void, error> play_music(music_handle handle,
                                                                const std::string &key,
                                                                float volume = 1.0f,
                                                                float pitch = 1.0f,
                                                                bool loop = true,
                                                                sound_priority priority = sound_priority::critical);

            [[nodiscard]] std::expected<void, error> pause_sound(sound_handle handle);
            [[nodiscard]] std::expected<void, error> pause_music(music_handle handle);
            [[nodiscard]] std::expected<void, error> pause_all_sounds();
            [[nodiscard]] std::expected<void, error> pause_all_music();
            [[nodiscard]] std::expected<void, error> pause_all();
            [[nodiscard]] std::expected<void, error> resume_sound(sound_handle handle);
            [[nodiscard]] std::expected<void, error> resume_music(music_handle handle);
            [[nodiscard]] std::expected<void, error> resume_all_sounds();
            [[nodiscard]] std::expected<void, error> resume_all_music();
            [[nodiscard]] std::expected<void, error> resume_all();
            [[nodiscard]] std::expected<void, error> stop_sound(sound_handle handle);
            [[nodiscard]] std::expected<void, error> stop_music(music_handle handle);
            [[nodiscard]] std::expected<void, error> stop_all_sounds();
            [[nodiscard]] std::expected<void, error> stop_all_music();
            [[nodiscard]] std::expected<void, error> stop_all();
            [[nodiscard]] std::expected<void, error> set_sound_volume(sound_handle handle, float volume);
            [[nodiscard]] std::expected<void, error> set_music_volume(music_handle handle, float volume);
            [[nodiscard]] std::expected<void, error> set_sound_pitch(sound_handle handle, float pitch);
            [[nodiscard]] std::expected<void, error> set_music_pitch(music_handle handle, float pitch);
            [[nodiscard]] std::expected<void, error> set_sound_position(sound_handle handle, const vec3 &position);
            [[nodiscard]] std::expected<void, error> set_sound_velocity(sound_handle handle, const vec3 &velocity);

            [[nodiscard]] std::expected<void, error> fade_in_sound(sound_handle handle,
                                                                   const std::string &key,
                                                                   float duration,
                                                                   float volume = 1.0f,
                                                                   float pitch = 1.0f,
                                                                   bool loop = false,
                                                                   sound_priority priority = sound_priority::medium);
            [[nodiscard]] std::expected<void, error> fade_in_music(music_handle handle,
                                                                   const std::string &key,
                                                                   float duration,
                                                                   float volume = 1.0f,
                                                                   float pitch = 1.0f,
                                                                   bool loop = true,
                                                                   sound_priority priority = sound_priority::critical);
            [[nodiscard]] std::expected<void, error> fade_out_sound(sound_handle handle, float duration);
            [[nodiscard]] std::expected<void, error> fade_out_music(music_handle handle, float duration);
            [[nodiscard]] std::expected<void, error> fade_to_volume_sound(sound_handle handle,
                                                                          float target_volume,
                                                                          float duration);
            [[nodiscard]] std::expected<void, error> fade_to_volume_music(music_handle handle,
                                                                          float target_volume,
                                                                          float duration);

            void set_master_volume(float volume);
            void set_master_sounds_volume(float volume);
            void set_master_music_volume(float volume);
            void set_master_pitch(float pitch);
            void set_master_sounds_pitch(float pitch);
            void set_master_music_pitch(float pitch);

            void mute_all_sounds();
            void mute_all_music();
            void mute_all();
            void unmute_all_sounds();
            void unmute_all_music();
            void unmute_all();

            [[nodiscard]] std::expected<void, error> update_listener(const vec3 &position,
                                                                     const vec3 &velocity,
                                                                     const vec3 &forward,
                                                                     const vec3 &up = vec3::up());
            [[nodiscard]] std::expected<void, error> set_listener_position(const vec3 &position);
            [[nodiscard]] std::expected<void, error> set_listener_velocity(const vec3 &velocity);
            [[nodiscard]] std::expected<void, error> set_listener_forward(const vec3 &forward);
            [[nodiscard]] std::expected<void, error> set_listener_up(const vec3 &up = vec3::up());
        };
    } // namespace internal
} // namespace soundcoe
