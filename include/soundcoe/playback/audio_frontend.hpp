#pragma once

#include <soundcoe/core/error.hpp>
#include <soundcoe/core/task_thread.hpp>
#include <soundcoe/core/types.hpp>
#include <soundcoe/playback/sound_manager.hpp>
#include <soundcoe/resources/audio_data.hpp>
#include <soundcoe/resources/cache_index.hpp>
#include <soundcoe/utils/paths.hpp>
#include <soundcoe_config.hpp>
#include <cstddef>
#include <expected>
#include <filesystem>
#include <functional>
#include <future>
#include <initializer_list>
#include <mutex>
#include <string>
#include <string_view>
#include <type_traits>
#include <unordered_map>
#include <utility>

namespace soundcoe
{
    namespace internal
    {
        struct playback_entry
        {
            std::string m_key;
            std::size_t m_last_command; // number of the last command that changed m_state
            sound_state m_state;
        };

        struct playback_table
        {
            std::unordered_map<std::size_t, playback_entry> m_entries;
            std::string m_subdir;
            std::size_t m_next_handle = 1;
        };

        struct scene_load
        {
            std::filesystem::path m_audio_root;
            std::string m_scene_name;
            std::string_view m_method;
            std::size_t m_session;
            std::size_t m_load;
        };

        struct listener_values
        {
            vec3 m_position;
            vec3 m_velocity;
            vec3 m_forward = vec3::forward();
            vec3 m_up = vec3::up();
        };

        /**
         * Answers every public call from its own tables and posts the OpenAL work as commands. Any thread may call it.
         * m_state_mutex guards everything except m_task_thread and m_load_thread, which have their own locks, and
         * m_engine and m_last_run_command, which only commands and the step touch. It is never held during a decode, a
         * directory scan, a wait or an OpenAL call. Lock order: m_lifecycle_mutex, the run mutex of m_load_thread, the
         * run mutex of m_task_thread, m_state_mutex, the queue mutex of either.
         */
        class audio_frontend
        {
#ifdef __EMSCRIPTEN__
            static constexpr bool HAS_THREADS = false;
#else
            static constexpr bool HAS_THREADS = true;
#endif

            std::mutex m_lifecycle_mutex; // initialize(), shutdown() and set_log_level() wait for each other
            std::mutex m_state_mutex;
            sound_manager m_engine;
            cache_index m_cache_index;
            playback_table m_sounds;
            playback_table m_music;
            std::size_t m_session = 0; // changes on initialize() and shutdown(), so a slow load can tell it is outdated
            std::size_t m_last_upload = 0;
            std::size_t m_last_load = 0;
            std::size_t m_last_command = 0;
            std::size_t m_last_run_command = 0;
            task_thread m_task_thread;
            task_thread m_load_thread;
#if SOUNDCOE_FAIL_POINTS
            std::function<std::expected<audio_data, error>(const std::filesystem::path &)> m_decode =
                audio_data::load_from_file;
#endif
            master_values m_master;
            listener_values m_listener;
            bool m_initialized = false;
            const bool m_use_thread;

            // Commands run after the unlock, because the step locks the state mutex to publish.
            template <typename body_type> auto run_locked(body_type &&body)
            {
                std::unique_lock lock(m_state_mutex);
                if constexpr (std::is_void_v<std::invoke_result_t<body_type>>)
                {
                    body();
                    lock.unlock();
                    m_task_thread.run_pending();
                }
                else
                {
                    auto result = body();
                    lock.unlock();
                    m_task_thread.run_pending();
                    return result;
                }
            }

            // Takes no lock.
            [[nodiscard]] std::expected<audio_data, error> decode_file(const std::string &key) const
            {
#if SOUNDCOE_FAIL_POINTS
                return m_decode(from_key(key));
#else
                return audio_data::load_from_file(from_key(key));
#endif
            }

            // The caller holds the state mutex for post(), is_file_in_use(), cache_file(), begin_scene_load() and
            // publish(). The other private functions lock it themselves.
            std::size_t post(std::function<void()> command);
            [[nodiscard]] bool is_file_in_use(const std::string &key) const;
            [[nodiscard]] std::expected<void, error> cache_file(const std::string &key, audio_data data);
            [[nodiscard]] std::expected<scene_load, error> begin_scene_load(const std::string &scene_name,
                                                                            std::string_view method);
            [[nodiscard]] std::expected<void, error> load_scene_files(const scene_load &load);
            void stop_threads();

            using start_function = std::function<void(std::size_t handle, const std::string &key)>;
            [[nodiscard]] std::expected<std::size_t, error> play(playback_table &table,
                                                                 const std::string &filename,
                                                                 std::string_view method,
                                                                 start_function start);

            using check_function = std::function<std::expected<void, error>(playback_entry &entry)>;
            // Posts command only when the handle exists and check accepts it. check may also set the new state.
            [[nodiscard]] std::expected<void, error> control(playback_table &table,
                                                             std::size_t handle,
                                                             std::string_view method,
                                                             const check_function &check,
                                                             std::function<void()> command);
            [[nodiscard]] std::expected<void, error> pause(playback_table &table,
                                                           std::size_t handle,
                                                           std::string_view method,
                                                           std::function<void()> command);
            [[nodiscard]] std::expected<void, error> resume(playback_table &table,
                                                            std::size_t handle,
                                                            std::string_view method,
                                                            std::function<void()> command);
            [[nodiscard]] std::expected<void, error> stop(playback_table &table,
                                                          std::size_t handle,
                                                          std::string_view method,
                                                          std::function<void()> command);
            [[nodiscard]] std::expected<void, error> set_volume(playback_table &table,
                                                                std::size_t handle,
                                                                float volume,
                                                                std::string_view method,
                                                                std::function<void()> command);
            [[nodiscard]] std::expected<void, error> set_pitch(playback_table &table,
                                                               std::size_t handle,
                                                               float pitch,
                                                               std::string_view method,
                                                               std::function<void()> command);
            [[nodiscard]] std::expected<void, error> fade_to_volume(playback_table &table,
                                                                    std::size_t handle,
                                                                    float target_volume,
                                                                    float duration,
                                                                    std::string_view method,
                                                                    std::function<void()> command);
            [[nodiscard]] std::expected<bool, error> is_in_state(const playback_table &table,
                                                                 std::size_t handle,
                                                                 sound_state state,
                                                                 std::string_view method);

            void change_all(std::initializer_list<playback_table *> tables,
                            sound_state from,
                            sound_state to,
                            std::function<void()> command);
            void stop_all(std::initializer_list<playback_table *> tables, std::function<void()> command);
            void change_master(const std::function<void()> &store, std::function<void()> command);
            // values are the new vectors, refused when one isn't finite.
            [[nodiscard]] std::expected<void, error> change_listener(std::initializer_list<vec3> values,
                                                                     const std::function<void()> &store,
                                                                     std::string_view method,
                                                                     std::function<void()> command);

            // The step of m_task_thread.
            bool step();
            void publish(playback_table &table, const std::unordered_map<std::size_t, sound_state> &states);

        public:
            // Without the thread each call runs its own commands, and update() advances the fades. That is the web
            // build, and tests use it to check that mode.
            explicit audio_frontend(bool use_thread = HAS_THREADS);
#if SOUNDCOE_FAIL_POINTS
            // Decodes every file with the given function, so a test can stop in the middle of a decode.
            audio_frontend(bool use_thread, decltype(m_decode) decode) : audio_frontend(use_thread)
            {
                m_decode = std::move(decode);
            }
#endif
            ~audio_frontend();

            audio_frontend(const audio_frontend &) = delete;
            audio_frontend &operator=(const audio_frontend &) = delete;

            [[nodiscard]] std::expected<void, error> initialize(const std::filesystem::path &audio_root_directory,
                                                                std::size_t max_sources = 64,
                                                                std::size_t max_cache_size_mb = UNLIMITED_CACHE,
                                                                const std::string &sound_subdir = "sfx",
                                                                const std::string &music_subdir = "music",
                                                                log_level level = log_level::warning);
            void shutdown();
            [[nodiscard]] bool is_initialized();
            void set_log_level(log_level level);

            [[nodiscard]] std::expected<void, error> load_scene(const std::string &scene_name);
            [[nodiscard]] std::future<std::expected<void, error>> load_scene_async(const std::string &scene_name);
            [[nodiscard]] std::expected<void, error> unload_scene(const std::string &scene_name);
            [[nodiscard]] bool is_scene_loaded(const std::string &scene_name);

            void update();

            [[nodiscard]] std::expected<std::size_t, error> play_sound(
                const std::string &filename,
                float volume = 1.0f,
                float pitch = 1.0f,
                bool loop = false,
                sound_priority priority = sound_priority::medium);
            [[nodiscard]] std::expected<std::size_t, error> play_sound3d(
                const std::string &filename,
                const vec3 &position,
                const vec3 &velocity = vec3::zero(),
                float volume = 1.0f,
                float pitch = 1.0f,
                bool loop = false,
                sound_priority priority = sound_priority::medium);
            [[nodiscard]] std::expected<std::size_t, error> play_music(
                const std::string &filename,
                float volume = 1.0f,
                float pitch = 1.0f,
                bool loop = true,
                sound_priority priority = sound_priority::critical);

            [[nodiscard]] std::expected<void, error> pause_sound(std::size_t handle);
            [[nodiscard]] std::expected<void, error> pause_music(std::size_t handle);
            void pause_all_sounds();
            void pause_all_music();
            void pause_all();
            [[nodiscard]] std::expected<void, error> resume_sound(std::size_t handle);
            [[nodiscard]] std::expected<void, error> resume_music(std::size_t handle);
            void resume_all_sounds();
            void resume_all_music();
            void resume_all();
            [[nodiscard]] std::expected<void, error> stop_sound(std::size_t handle);
            [[nodiscard]] std::expected<void, error> stop_music(std::size_t handle);
            void stop_all_sounds();
            void stop_all_music();
            void stop_all();
            [[nodiscard]] std::expected<void, error> set_sound_volume(std::size_t handle, float volume);
            [[nodiscard]] std::expected<void, error> set_music_volume(std::size_t handle, float volume);
            [[nodiscard]] std::expected<void, error> set_sound_pitch(std::size_t handle, float pitch);
            [[nodiscard]] std::expected<void, error> set_music_pitch(std::size_t handle, float pitch);
            [[nodiscard]] std::expected<void, error> set_sound_position(std::size_t handle, const vec3 &position);
            [[nodiscard]] std::expected<void, error> set_sound_velocity(std::size_t handle, const vec3 &velocity);

            [[nodiscard]] std::expected<bool, error> is_sound_playing(std::size_t handle);
            [[nodiscard]] std::expected<bool, error> is_music_playing(std::size_t handle);
            [[nodiscard]] std::expected<bool, error> is_sound_paused(std::size_t handle);
            [[nodiscard]] std::expected<bool, error> is_music_paused(std::size_t handle);
            [[nodiscard]] std::expected<bool, error> is_sound_stopped(std::size_t handle);
            [[nodiscard]] std::expected<bool, error> is_music_stopped(std::size_t handle);

            [[nodiscard]] std::size_t get_active_sounds_count();
            [[nodiscard]] std::size_t get_active_music_count();

            [[nodiscard]] std::expected<std::size_t, error> fade_in_sound(
                const std::string &filename,
                float duration,
                float volume = 1.0f,
                float pitch = 1.0f,
                bool loop = false,
                sound_priority priority = sound_priority::medium);
            [[nodiscard]] std::expected<std::size_t, error> fade_in_music(
                const std::string &filename,
                float duration,
                float volume = 1.0f,
                float pitch = 1.0f,
                bool loop = true,
                sound_priority priority = sound_priority::critical);
            [[nodiscard]] std::expected<void, error> fade_out_sound(std::size_t handle, float duration);
            [[nodiscard]] std::expected<void, error> fade_out_music(std::size_t handle, float duration);
            [[nodiscard]] std::expected<void, error> fade_to_volume_sound(std::size_t handle,
                                                                          float target_volume,
                                                                          float duration);
            [[nodiscard]] std::expected<void, error> fade_to_volume_music(std::size_t handle,
                                                                          float target_volume,
                                                                          float duration);

            void set_master_volume(float volume);
            void set_master_sounds_volume(float volume);
            void set_master_music_volume(float volume);
            void set_master_pitch(float pitch);
            void set_master_sounds_pitch(float pitch);
            void set_master_music_pitch(float pitch);
            [[nodiscard]] float get_master_volume();
            [[nodiscard]] float get_master_sounds_volume();
            [[nodiscard]] float get_master_music_volume();
            [[nodiscard]] float get_master_pitch();
            [[nodiscard]] float get_master_sounds_pitch();
            [[nodiscard]] float get_master_music_pitch();

            void mute_all_sounds();
            void mute_all_music();
            void mute_all();
            void unmute_all_sounds();
            void unmute_all_music();
            void unmute_all();
            [[nodiscard]] bool is_muted();
            [[nodiscard]] bool is_sounds_muted();
            [[nodiscard]] bool is_music_muted();

            [[nodiscard]] std::expected<void, error> update_listener(const vec3 &position,
                                                                     const vec3 &velocity,
                                                                     const vec3 &forward,
                                                                     const vec3 &up = vec3::up());
            [[nodiscard]] std::expected<void, error> set_listener_position(const vec3 &position);
            [[nodiscard]] std::expected<void, error> set_listener_velocity(const vec3 &velocity);
            [[nodiscard]] std::expected<void, error> set_listener_forward(const vec3 &forward);
            [[nodiscard]] std::expected<void, error> set_listener_up(const vec3 &up);

            [[nodiscard]] vec3 get_listener_position();
            [[nodiscard]] vec3 get_listener_velocity();
            [[nodiscard]] vec3 get_listener_forward();
            [[nodiscard]] vec3 get_listener_up();
        };
    } // namespace internal
} // namespace soundcoe
