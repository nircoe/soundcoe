#include <soundcoe.hpp>
#include <soundcoe/playback/audio_frontend.hpp>
#include <cstddef>
#include <utility>

namespace soundcoe
{
    namespace internal
    {
        audio_frontend &get_audio_frontend_instance()
        {
            static audio_frontend s_audio_frontend;
            return s_audio_frontend;
        }

        [[nodiscard]] constexpr sound_handle to_sound_handle(std::size_t handle)
        {
            return sound_handle{handle};
        }

        [[nodiscard]] constexpr music_handle to_music_handle(std::size_t handle)
        {
            return music_handle{handle};
        }
    } // namespace internal

    std::expected<void, error> initialize(const std::filesystem::path &audio_root_directory,
                                          std::size_t max_sources,
                                          std::size_t max_cache_size_mb,
                                          const std::string &sound_subdir,
                                          const std::string &music_subdir,
                                          log_level level)
    {
        return internal::get_audio_frontend_instance().initialize(audio_root_directory, max_sources, max_cache_size_mb,
                                                                  sound_subdir, music_subdir, level);
    }

    std::expected<void, error> initialize(const init_config &config)
    {
        return initialize(config.audio_root_directory, config.max_sources, config.max_cache_size_mb,
                          config.sound_subdir, config.music_subdir, config.level);
    }

    void shutdown()
    {
        internal::get_audio_frontend_instance().shutdown();
    }

    bool is_initialized()
    {
        return internal::get_audio_frontend_instance().is_initialized();
    }

    void set_log_level(log_level level)
    {
        internal::get_audio_frontend_instance().set_log_level(level);
    }

    std::expected<void, error> load_scene(const std::string &scene_name)
    {
        return internal::get_audio_frontend_instance().load_scene(scene_name);
    }

    std::future<std::expected<void, error>> load_scene_async(const std::string &scene_name)
    {
        return internal::get_audio_frontend_instance().load_scene_async(scene_name);
    }

    std::expected<void, error> unload_scene(const std::string &scene_name)
    {
        return internal::get_audio_frontend_instance().unload_scene(scene_name);
    }

    bool is_scene_loaded(const std::string &scene_name)
    {
        return internal::get_audio_frontend_instance().is_scene_loaded(scene_name);
    }

    void update()
    {
        internal::get_audio_frontend_instance().update();
    }

    std::expected<sound_handle, error> play_sound(
        const std::string &filename, float volume, float pitch, bool loop, sound_priority priority)
    {
        return internal::get_audio_frontend_instance()
            .play_sound(filename, volume, pitch, loop, priority)
            .transform(internal::to_sound_handle);
    }

    std::expected<sound_handle, error> play_sound3d(const std::string &filename,
                                                    const vec3 &position,
                                                    const vec3 &velocity,
                                                    float volume,
                                                    float pitch,
                                                    bool loop,
                                                    sound_priority priority)
    {
        return internal::get_audio_frontend_instance()
            .play_sound3d(filename, position, velocity, volume, pitch, loop, priority)
            .transform(internal::to_sound_handle);
    }

    std::expected<music_handle, error> play_music(
        const std::string &filename, float volume, float pitch, bool loop, sound_priority priority)
    {
        return internal::get_audio_frontend_instance()
            .play_music(filename, volume, pitch, loop, priority)
            .transform(internal::to_music_handle);
    }

    std::expected<void, error> pause_sound(sound_handle handle)
    {
        return internal::get_audio_frontend_instance().pause_sound(std::to_underlying(handle));
    }

    std::expected<void, error> pause_music(music_handle handle)
    {
        return internal::get_audio_frontend_instance().pause_music(std::to_underlying(handle));
    }

    void pause_all_sounds()
    {
        internal::get_audio_frontend_instance().pause_all_sounds();
    }

    void pause_all_music()
    {
        internal::get_audio_frontend_instance().pause_all_music();
    }

    void pause_all()
    {
        internal::get_audio_frontend_instance().pause_all();
    }

    std::expected<void, error> resume_sound(sound_handle handle)
    {
        return internal::get_audio_frontend_instance().resume_sound(std::to_underlying(handle));
    }

    std::expected<void, error> resume_music(music_handle handle)
    {
        return internal::get_audio_frontend_instance().resume_music(std::to_underlying(handle));
    }

    void resume_all_sounds()
    {
        internal::get_audio_frontend_instance().resume_all_sounds();
    }

    void resume_all_music()
    {
        internal::get_audio_frontend_instance().resume_all_music();
    }

    void resume_all()
    {
        internal::get_audio_frontend_instance().resume_all();
    }

    std::expected<void, error> stop_sound(sound_handle handle)
    {
        return internal::get_audio_frontend_instance().stop_sound(std::to_underlying(handle));
    }

    std::expected<void, error> stop_music(music_handle handle)
    {
        return internal::get_audio_frontend_instance().stop_music(std::to_underlying(handle));
    }

    void stop_all_sounds()
    {
        internal::get_audio_frontend_instance().stop_all_sounds();
    }

    void stop_all_music()
    {
        internal::get_audio_frontend_instance().stop_all_music();
    }

    void stop_all()
    {
        internal::get_audio_frontend_instance().stop_all();
    }

    std::expected<void, error> set_sound_volume(sound_handle handle, float volume)
    {
        return internal::get_audio_frontend_instance().set_sound_volume(std::to_underlying(handle), volume);
    }

    std::expected<void, error> set_music_volume(music_handle handle, float volume)
    {
        return internal::get_audio_frontend_instance().set_music_volume(std::to_underlying(handle), volume);
    }

    std::expected<void, error> set_sound_pitch(sound_handle handle, float pitch)
    {
        return internal::get_audio_frontend_instance().set_sound_pitch(std::to_underlying(handle), pitch);
    }

    std::expected<void, error> set_music_pitch(music_handle handle, float pitch)
    {
        return internal::get_audio_frontend_instance().set_music_pitch(std::to_underlying(handle), pitch);
    }

    std::expected<void, error> set_sound_position(sound_handle handle, const vec3 &position)
    {
        return internal::get_audio_frontend_instance().set_sound_position(std::to_underlying(handle), position);
    }

    std::expected<void, error> set_sound_velocity(sound_handle handle, const vec3 &velocity)
    {
        return internal::get_audio_frontend_instance().set_sound_velocity(std::to_underlying(handle), velocity);
    }

    std::expected<bool, error> is_sound_playing(sound_handle handle)
    {
        return internal::get_audio_frontend_instance().is_sound_playing(std::to_underlying(handle));
    }

    std::expected<bool, error> is_music_playing(music_handle handle)
    {
        return internal::get_audio_frontend_instance().is_music_playing(std::to_underlying(handle));
    }

    std::expected<bool, error> is_sound_paused(sound_handle handle)
    {
        return internal::get_audio_frontend_instance().is_sound_paused(std::to_underlying(handle));
    }

    std::expected<bool, error> is_music_paused(music_handle handle)
    {
        return internal::get_audio_frontend_instance().is_music_paused(std::to_underlying(handle));
    }

    std::expected<bool, error> is_sound_stopped(sound_handle handle)
    {
        return internal::get_audio_frontend_instance().is_sound_stopped(std::to_underlying(handle));
    }

    std::expected<bool, error> is_music_stopped(music_handle handle)
    {
        return internal::get_audio_frontend_instance().is_music_stopped(std::to_underlying(handle));
    }

    std::size_t get_active_sounds_count()
    {
        return internal::get_audio_frontend_instance().get_active_sounds_count();
    }

    std::size_t get_active_music_count()
    {
        return internal::get_audio_frontend_instance().get_active_music_count();
    }

    std::expected<sound_handle, error> fade_in_sound(
        const std::string &filename, float duration, float volume, float pitch, bool loop, sound_priority priority)
    {
        return internal::get_audio_frontend_instance()
            .fade_in_sound(filename, duration, volume, pitch, loop, priority)
            .transform(internal::to_sound_handle);
    }

    std::expected<music_handle, error> fade_in_music(
        const std::string &filename, float duration, float volume, float pitch, bool loop, sound_priority priority)
    {
        return internal::get_audio_frontend_instance()
            .fade_in_music(filename, duration, volume, pitch, loop, priority)
            .transform(internal::to_music_handle);
    }

    std::expected<void, error> fade_out_sound(sound_handle handle, float duration)
    {
        return internal::get_audio_frontend_instance().fade_out_sound(std::to_underlying(handle), duration);
    }

    std::expected<void, error> fade_out_music(music_handle handle, float duration)
    {
        return internal::get_audio_frontend_instance().fade_out_music(std::to_underlying(handle), duration);
    }

    std::expected<void, error> fade_to_volume_sound(sound_handle handle, float target_volume, float duration)
    {
        return internal::get_audio_frontend_instance().fade_to_volume_sound(std::to_underlying(handle), target_volume,
                                                                            duration);
    }

    std::expected<void, error> fade_to_volume_music(music_handle handle, float target_volume, float duration)
    {
        return internal::get_audio_frontend_instance().fade_to_volume_music(std::to_underlying(handle), target_volume,
                                                                            duration);
    }

    void set_master_volume(float volume)
    {
        internal::get_audio_frontend_instance().set_master_volume(volume);
    }

    void set_master_sounds_volume(float volume)
    {
        internal::get_audio_frontend_instance().set_master_sounds_volume(volume);
    }

    void set_master_music_volume(float volume)
    {
        internal::get_audio_frontend_instance().set_master_music_volume(volume);
    }

    void set_master_pitch(float pitch)
    {
        internal::get_audio_frontend_instance().set_master_pitch(pitch);
    }

    void set_master_sounds_pitch(float pitch)
    {
        internal::get_audio_frontend_instance().set_master_sounds_pitch(pitch);
    }

    void set_master_music_pitch(float pitch)
    {
        internal::get_audio_frontend_instance().set_master_music_pitch(pitch);
    }

    float get_master_volume()
    {
        return internal::get_audio_frontend_instance().get_master_volume();
    }

    float get_master_sounds_volume()
    {
        return internal::get_audio_frontend_instance().get_master_sounds_volume();
    }

    float get_master_music_volume()
    {
        return internal::get_audio_frontend_instance().get_master_music_volume();
    }

    float get_master_pitch()
    {
        return internal::get_audio_frontend_instance().get_master_pitch();
    }

    float get_master_sounds_pitch()
    {
        return internal::get_audio_frontend_instance().get_master_sounds_pitch();
    }

    float get_master_music_pitch()
    {
        return internal::get_audio_frontend_instance().get_master_music_pitch();
    }

    void mute_all_sounds()
    {
        internal::get_audio_frontend_instance().mute_all_sounds();
    }

    void mute_all_music()
    {
        internal::get_audio_frontend_instance().mute_all_music();
    }

    void mute_all()
    {
        internal::get_audio_frontend_instance().mute_all();
    }

    void unmute_all_sounds()
    {
        internal::get_audio_frontend_instance().unmute_all_sounds();
    }

    void unmute_all_music()
    {
        internal::get_audio_frontend_instance().unmute_all_music();
    }

    void unmute_all()
    {
        internal::get_audio_frontend_instance().unmute_all();
    }

    bool is_muted()
    {
        return internal::get_audio_frontend_instance().is_muted();
    }

    bool is_sounds_muted()
    {
        return internal::get_audio_frontend_instance().is_sounds_muted();
    }

    bool is_music_muted()
    {
        return internal::get_audio_frontend_instance().is_music_muted();
    }

    std::expected<void, error> update_listener(const vec3 &position,
                                               const vec3 &velocity,
                                               const vec3 &forward,
                                               const vec3 &up)
    {
        return internal::get_audio_frontend_instance().update_listener(position, velocity, forward, up);
    }

    std::expected<void, error> set_listener_position(const vec3 &position)
    {
        return internal::get_audio_frontend_instance().set_listener_position(position);
    }

    std::expected<void, error> set_listener_velocity(const vec3 &velocity)
    {
        return internal::get_audio_frontend_instance().set_listener_velocity(velocity);
    }

    std::expected<void, error> set_listener_forward(const vec3 &forward)
    {
        return internal::get_audio_frontend_instance().set_listener_forward(forward);
    }

    std::expected<void, error> set_listener_up(const vec3 &up)
    {
        return internal::get_audio_frontend_instance().set_listener_up(up);
    }

    vec3 get_listener_position()
    {
        return internal::get_audio_frontend_instance().get_listener_position();
    }

    vec3 get_listener_velocity()
    {
        return internal::get_audio_frontend_instance().get_listener_velocity();
    }

    vec3 get_listener_forward()
    {
        return internal::get_audio_frontend_instance().get_listener_forward();
    }

    vec3 get_listener_up()
    {
        return internal::get_audio_frontend_instance().get_listener_up();
    }

    bool is_handle_valid(sound_handle handle)
    {
        return handle != INVALID_SOUND_HANDLE;
    }

    bool is_handle_valid(music_handle handle)
    {
        return handle != INVALID_MUSIC_HANDLE;
    }
} // namespace soundcoe
