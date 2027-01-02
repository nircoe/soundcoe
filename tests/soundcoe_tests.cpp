#include <soundcoe.hpp>
#include <core/logger.hpp>
#include <gtest/gtest.h>
#include <testcoe.hpp>
#include <utils/test_audio_files.hpp>
#include <utils/test_helpers.hpp>
#include <chrono>
#include <cstddef>
#include <future>
#include <string>
#include <string_view>
#include <vector>

#if SOUNDCOE_LOGGING
    #include <logcoe.hpp>
#endif

using namespace soundcoe;

namespace
{
    constexpr sound_handle BAD_SOUND_HANDLE{999999};
    constexpr music_handle BAD_MUSIC_HANDLE{999999};

    // True if any sound call takes a Handle
    template <typename Handle>
    concept accepted_by_a_sound_call =
        requires(Handle handle) { pause_sound(handle); } || requires(Handle handle) { resume_sound(handle); } ||
        requires(Handle handle) { stop_sound(handle); } ||
        requires(Handle handle) { set_sound_volume(handle, 1.0f); } ||
        requires(Handle handle) { set_sound_pitch(handle, 1.0f); } ||
        requires(Handle handle) { set_sound_position(handle, vec3()); } ||
        requires(Handle handle) { set_sound_velocity(handle, vec3()); } ||
        requires(Handle handle) { is_sound_playing(handle); } || requires(Handle handle) { is_sound_paused(handle); } ||
        requires(Handle handle) { is_sound_stopped(handle); } ||
        requires(Handle handle) { fade_out_sound(handle, 1.0f); } ||
        requires(Handle handle) { fade_to_volume_sound(handle, 1.0f, 1.0f); };

    // True if any music call takes a Handle
    template <typename Handle>
    concept accepted_by_a_music_call =
        requires(Handle handle) { pause_music(handle); } || requires(Handle handle) { resume_music(handle); } ||
        requires(Handle handle) { stop_music(handle); } ||
        requires(Handle handle) { set_music_volume(handle, 1.0f); } ||
        requires(Handle handle) { set_music_pitch(handle, 1.0f); } ||
        requires(Handle handle) { is_music_playing(handle); } || requires(Handle handle) { is_music_paused(handle); } ||
        requires(Handle handle) { is_music_stopped(handle); } ||
        requires(Handle handle) { fade_out_music(handle, 1.0f); } ||
        requires(Handle handle) { fade_to_volume_music(handle, 1.0f, 1.0f); };

    static_assert(accepted_by_a_sound_call<sound_handle> && !accepted_by_a_sound_call<music_handle>);
    static_assert(accepted_by_a_music_call<music_handle> && !accepted_by_a_music_call<sound_handle>);
    static_assert(!accepted_by_a_sound_call<std::size_t> && !accepted_by_a_music_call<std::size_t>);
} // namespace

//==============================================================================
//                PublicApiTests - public free function tests
//==============================================================================

TESTCOE_DESCRIBE_SUITE(PublicApiTests, "public free function tests");

class PublicApiTests : public ::testing::Test
{
protected:
    void SetUp() override { test_audio_files::create_test_files(); }

    void TearDown() override
    {
        shutdown();
        test_audio_files::cleanup();
    }

    static void initialize_soundcoe() { ASSERT_TRUE(initialize(test_audio_files::s_test_root_dir.string(), 8, 32)); }
};

//==============================================================================
//                                  Lifecycle
//==============================================================================

TEST_F(PublicApiTests, Lifecycle)
{
    // Test 1: not initialized yet
    {
        EXPECT_FALSE(is_initialized());
        EXPECT_FALSE(initialize("").has_value());
        EXPECT_FALSE(is_initialized());
    }

    // Test 2: initialize with separate arguments
    {
        ASSERT_TRUE(initialize(test_audio_files::s_test_root_dir.string(), 8, 32, "sfx", "music", log_level::error));
        EXPECT_TRUE(is_initialized());
        shutdown();
        EXPECT_FALSE(is_initialized());
    }

    // Test 3: initialize with an init_config
    {
        init_config config;
        config.audio_root_directory = test_audio_files::s_test_root_dir.string();
        config.max_sources = 4;
        config.max_cache_size_mb = 16;

        ASSERT_TRUE(initialize(config));
        EXPECT_TRUE(is_initialized());
    }

    // Test 4: scenes
    {
        EXPECT_TRUE(is_scene_loaded("general"));
        EXPECT_FALSE(is_scene_loaded("scene1"));

        EXPECT_TRUE(load_scene("scene1"));
        EXPECT_TRUE(is_scene_loaded("scene1"));

        EXPECT_TRUE(unload_scene("scene1"));
        EXPECT_FALSE(is_scene_loaded("scene1"));

        EXPECT_FALSE(load_scene("nonexistent").has_value());

        auto loaded = load_scene_async("scene1");
        ASSERT_EQ(loaded.wait_for(std::chrono::seconds(5)), std::future_status::ready);
        EXPECT_TRUE(loaded.get());
        EXPECT_TRUE(is_scene_loaded("scene1"));

        auto missing = load_scene_async("nonexistent");
        ASSERT_EQ(missing.wait_for(std::chrono::seconds(5)), std::future_status::ready);
        EXPECT_FALSE(missing.get().has_value());
    }
}

//==============================================================================
//                                  Playing
//==============================================================================

TEST_F(PublicApiTests, Playing)
{
    initialize_soundcoe();

    // Test 1: play a sound
    {
        auto handle = play_sound("beep.wav", 0.5f, 1.0f, false, sound_priority::high);
        ASSERT_TRUE(handle);
        EXPECT_TRUE(is_handle_valid(*handle));
        EXPECT_EQ(get_active_sounds_count(), 1);

        auto playing = is_sound_playing(*handle);
        ASSERT_TRUE(playing);
        EXPECT_TRUE(*playing);

        auto paused = is_sound_paused(*handle);
        ASSERT_TRUE(paused);
        EXPECT_FALSE(*paused);

        auto stopped = is_sound_stopped(*handle);
        ASSERT_TRUE(stopped);
        EXPECT_FALSE(*stopped);
    }

    // Test 2: play a 3D sound
    {
        auto handle = play_sound3d("click.wav", vec3(1.0f, 2.0f, 3.0f), vec3(0.1f, 0.2f, 0.3f));
        ASSERT_TRUE(handle);
        EXPECT_EQ(get_active_sounds_count(), 2);
    }

    // Test 3: play music
    {
        auto handle = play_music("background.wav", 0.5f, 1.0f, true, sound_priority::critical);
        ASSERT_TRUE(handle);
        EXPECT_TRUE(is_handle_valid(*handle));
        EXPECT_EQ(get_active_music_count(), 1);

        auto playing = is_music_playing(*handle);
        ASSERT_TRUE(playing);
        EXPECT_TRUE(*playing);

        auto paused = is_music_paused(*handle);
        ASSERT_TRUE(paused);
        EXPECT_FALSE(*paused);

        auto stopped = is_music_stopped(*handle);
        ASSERT_TRUE(stopped);
        EXPECT_FALSE(*stopped);
    }

    // Test 4: missing files fail
    {
        EXPECT_FALSE(play_sound("missing.wav").has_value());
        EXPECT_FALSE(play_sound3d("missing.wav", vec3::zero()).has_value());
        EXPECT_FALSE(play_music("missing.wav").has_value());
    }

    // Test 5: bad handles
    {
        EXPECT_FALSE(is_handle_valid(INVALID_SOUND_HANDLE));
        EXPECT_FALSE(is_handle_valid(INVALID_MUSIC_HANDLE));
        EXPECT_TRUE(is_handle_valid(BAD_SOUND_HANDLE));
        EXPECT_TRUE(is_handle_valid(BAD_MUSIC_HANDLE));
        EXPECT_FALSE(is_sound_playing(BAD_SOUND_HANDLE).has_value());
        EXPECT_FALSE(is_music_playing(BAD_MUSIC_HANDLE).has_value());
        EXPECT_FALSE(is_sound_paused(BAD_SOUND_HANDLE).has_value());
        EXPECT_FALSE(is_music_paused(BAD_MUSIC_HANDLE).has_value());
        EXPECT_FALSE(is_sound_stopped(BAD_SOUND_HANDLE).has_value());
        EXPECT_FALSE(is_music_stopped(BAD_MUSIC_HANDLE).has_value());
    }
}

//==============================================================================
//                          Pause, Resume and Stop
//==============================================================================

TEST_F(PublicApiTests, PauseResumeStop)
{
    initialize_soundcoe();

    auto sound = play_sound("beep.wav");
    auto music = play_music("background.wav");
    ASSERT_TRUE(sound);
    ASSERT_TRUE(music);

    // Test 1: pause and resume one sound
    {
        EXPECT_TRUE(pause_sound(*sound));
        auto paused = is_sound_paused(*sound);
        ASSERT_TRUE(paused);
        EXPECT_TRUE(*paused);

        EXPECT_TRUE(resume_sound(*sound));
        paused = is_sound_paused(*sound);
        ASSERT_TRUE(paused);
        EXPECT_FALSE(*paused);
    }

    // Test 2: pause and resume one music track
    {
        EXPECT_TRUE(pause_music(*music));
        auto paused = is_music_paused(*music);
        ASSERT_TRUE(paused);
        EXPECT_TRUE(*paused);

        EXPECT_TRUE(resume_music(*music));
        paused = is_music_paused(*music);
        ASSERT_TRUE(paused);
        EXPECT_FALSE(*paused);
    }

    // Test 3: pause and resume in bulk
    {
        pause_all_sounds();
        EXPECT_TRUE(*is_sound_paused(*sound));
        EXPECT_FALSE(*is_music_paused(*music));

        resume_all_sounds();
        EXPECT_FALSE(*is_sound_paused(*sound));

        pause_all_music();
        EXPECT_TRUE(*is_music_paused(*music));

        resume_all_music();
        EXPECT_FALSE(*is_music_paused(*music));

        pause_all();
        EXPECT_TRUE(*is_sound_paused(*sound));
        EXPECT_TRUE(*is_music_paused(*music));

        resume_all();
        EXPECT_FALSE(*is_sound_paused(*sound));
        EXPECT_FALSE(*is_music_paused(*music));
    }

    // Test 4: stop one sound and one music track
    {
        EXPECT_TRUE(stop_sound(*sound));
        EXPECT_TRUE(stop_music(*music));
        EXPECT_EQ(get_active_sounds_count(), 0);
        EXPECT_EQ(get_active_music_count(), 0);
    }

    // Test 5: stop in bulk
    {
        auto sound2 = play_sound("click.wav");
        auto music2 = play_music("background.wav");
        ASSERT_TRUE(sound2);
        ASSERT_TRUE(music2);

        stop_all_sounds();
        EXPECT_EQ(get_active_sounds_count(), 0);
        EXPECT_EQ(get_active_music_count(), 1);

        stop_all_music();
        EXPECT_EQ(get_active_music_count(), 0);

        auto sound3 = play_sound("beep.wav");
        auto music3 = play_music("background.wav");
        ASSERT_TRUE(sound3);
        ASSERT_TRUE(music3);

        stop_all();
        EXPECT_EQ(get_active_sounds_count(), 0);
        EXPECT_EQ(get_active_music_count(), 0);
    }

    // Test 6: bad handles
    {
        EXPECT_FALSE(pause_sound(BAD_SOUND_HANDLE).has_value());
        EXPECT_FALSE(pause_music(BAD_MUSIC_HANDLE).has_value());
        EXPECT_FALSE(resume_sound(BAD_SOUND_HANDLE).has_value());
        EXPECT_FALSE(resume_music(BAD_MUSIC_HANDLE).has_value());
        EXPECT_FALSE(stop_sound(BAD_SOUND_HANDLE).has_value());
        EXPECT_FALSE(stop_music(BAD_MUSIC_HANDLE).has_value());
    }
}

//==============================================================================
//                              Volume, Pitch and 3D
//==============================================================================

TEST_F(PublicApiTests, Setters)
{
    initialize_soundcoe();

    auto sound = play_sound3d("beep.wav", vec3::zero());
    auto music = play_music("background.wav");
    ASSERT_TRUE(sound);
    ASSERT_TRUE(music);

    // Test 1: set volume and pitch
    {
        EXPECT_TRUE(set_sound_volume(*sound, 0.5f));
        EXPECT_TRUE(set_music_volume(*music, 0.4f));
        EXPECT_TRUE(set_sound_pitch(*sound, 1.5f));
        EXPECT_TRUE(set_music_pitch(*music, 0.8f));
    }

    // Test 2: set position and velocity
    {
        EXPECT_TRUE(set_sound_position(*sound, vec3(1.0f, 2.0f, 3.0f)));
        EXPECT_TRUE(set_sound_velocity(*sound, vec3(0.1f, 0.2f, 0.3f)));
    }

    // Test 3: bad handles
    {
        EXPECT_FALSE(set_sound_volume(BAD_SOUND_HANDLE, 0.5f).has_value());
        EXPECT_FALSE(set_music_volume(BAD_MUSIC_HANDLE, 0.5f).has_value());
        EXPECT_FALSE(set_sound_pitch(BAD_SOUND_HANDLE, 1.0f).has_value());
        EXPECT_FALSE(set_music_pitch(BAD_MUSIC_HANDLE, 1.0f).has_value());
        EXPECT_FALSE(set_sound_position(BAD_SOUND_HANDLE, vec3::zero()).has_value());
        EXPECT_FALSE(set_sound_velocity(BAD_SOUND_HANDLE, vec3::zero()).has_value());
    }
}

//==============================================================================
//                                    Fades
//==============================================================================

TEST_F(PublicApiTests, Fades)
{
    initialize_soundcoe();

    // Test 1: fade in a sound and a music track
    {
        auto sound = fade_in_sound("beep.wav", 0.2f, 0.8f, 1.0f, false, sound_priority::low);
        auto music = fade_in_music("background.wav", 0.2f, 0.8f, 1.0f, true, sound_priority::critical);
        ASSERT_TRUE(sound);
        ASSERT_TRUE(music);
        EXPECT_EQ(get_active_sounds_count(), 1);
        EXPECT_EQ(get_active_music_count(), 1);
    }

    // Test 2: fade to a volume
    {
        auto sound = play_sound("click.wav");
        auto music = play_music("background.wav");
        ASSERT_TRUE(sound);
        ASSERT_TRUE(music);

        EXPECT_TRUE(fade_to_volume_sound(*sound, 0.3f, 0.2f));
        EXPECT_TRUE(fade_to_volume_music(*music, 0.3f, 0.2f));
    }

    // Test 3: fade outs end with no update() call, and calling it is harmless. Web has no audio thread, so it needs it.
    {
        auto sound = play_sound("click.wav");
        auto music = play_music("background.wav");
        ASSERT_TRUE(sound);
        ASSERT_TRUE(music);

        EXPECT_TRUE(fade_out_sound(*sound, 0.1f));
        EXPECT_TRUE(fade_out_music(*music, 0.1f));
        auto both_ended = [&]()
        {
#ifdef __EMSCRIPTEN__
            soundcoe::update();
#endif
            return !is_sound_playing(*sound) && !is_music_playing(*music);
        };
        EXPECT_TRUE(wait_until(both_ended));
        update();
    }

    // Test 4: bad input
    {
        EXPECT_FALSE(fade_in_sound("missing.wav", 0.2f).has_value());
        EXPECT_FALSE(fade_in_music("missing.wav", 0.2f).has_value());
        EXPECT_FALSE(fade_out_sound(BAD_SOUND_HANDLE, 0.2f).has_value());
        EXPECT_FALSE(fade_out_music(BAD_MUSIC_HANDLE, 0.2f).has_value());
        EXPECT_FALSE(fade_to_volume_sound(BAD_SOUND_HANDLE, 0.5f, 0.2f).has_value());
        EXPECT_FALSE(fade_to_volume_music(BAD_MUSIC_HANDLE, 0.5f, 0.2f).has_value());
    }
}

//==============================================================================
//                              Master Volume and Pitch
//==============================================================================

TEST_F(PublicApiTests, MasterControls)
{
    initialize_soundcoe();

    // Test 1: master volumes
    {
        set_master_volume(0.8f);
        set_master_sounds_volume(0.6f);
        set_master_music_volume(0.4f);

        EXPECT_NEAR(get_master_volume(), 0.8f, 1e-5f);
        EXPECT_NEAR(get_master_sounds_volume(), 0.6f, 1e-5f);
        EXPECT_NEAR(get_master_music_volume(), 0.4f, 1e-5f);
    }

    // Test 2: master pitches
    {
        set_master_pitch(1.2f);
        set_master_sounds_pitch(0.9f);
        set_master_music_pitch(1.1f);

        EXPECT_NEAR(get_master_pitch(), 1.2f, 1e-5f);
        EXPECT_NEAR(get_master_sounds_pitch(), 0.9f, 1e-5f);
        EXPECT_NEAR(get_master_music_pitch(), 1.1f, 1e-5f);
    }
}

//==============================================================================
//                                    Mute
//==============================================================================

TEST_F(PublicApiTests, Mute)
{
    initialize_soundcoe();

    // Test 1: mute and unmute sounds
    {
        EXPECT_FALSE(is_sounds_muted());
        mute_all_sounds();
        EXPECT_TRUE(is_sounds_muted());
        EXPECT_FALSE(is_music_muted());
        unmute_all_sounds();
        EXPECT_FALSE(is_sounds_muted());
    }

    // Test 2: mute and unmute music
    {
        mute_all_music();
        EXPECT_TRUE(is_music_muted());
        EXPECT_FALSE(is_sounds_muted());
        unmute_all_music();
        EXPECT_FALSE(is_music_muted());
    }

    // Test 3: mute and unmute everything
    {
        EXPECT_FALSE(is_muted());
        mute_all();
        EXPECT_TRUE(is_muted());
        unmute_all();
        EXPECT_FALSE(is_muted());
        EXPECT_FALSE(is_sounds_muted());
        EXPECT_FALSE(is_music_muted());
    }
}

//==============================================================================
//                                   Listener
//==============================================================================

TEST_F(PublicApiTests, Listener)
{
    initialize_soundcoe();

    // Test 1: update the whole listener
    {
        vec3 position(1.0f, 2.0f, 3.0f);
        vec3 velocity(0.1f, 0.2f, 0.3f);
        vec3 forward(1.0f, 0.0f, 0.0f);
        vec3 up(0.0f, 0.0f, 1.0f);

        ASSERT_TRUE(update_listener(position, velocity, forward, up));
        expect_vec3_near(get_listener_position(), position);
        expect_vec3_near(get_listener_velocity(), velocity);
        expect_vec3_near(get_listener_forward(), forward);
        expect_vec3_near(get_listener_up(), up);
    }

    // Test 2: update with the default up
    {
        ASSERT_TRUE(update_listener(vec3::zero(), vec3::zero(), vec3(0.0f, 0.0f, -1.0f)));
        expect_vec3_near(get_listener_up(), vec3::up());
    }

    // Test 3: set each part
    {
        vec3 position(4.0f, 5.0f, 6.0f);
        vec3 velocity(0.4f, 0.5f, 0.6f);
        vec3 forward(0.0f, 1.0f, 0.0f);
        vec3 up(1.0f, 0.0f, 0.0f);

        EXPECT_TRUE(set_listener_position(position));
        EXPECT_TRUE(set_listener_velocity(velocity));
        EXPECT_TRUE(set_listener_forward(forward));
        EXPECT_TRUE(set_listener_up(up));

        expect_vec3_near(get_listener_position(), position);
        expect_vec3_near(get_listener_velocity(), velocity);
        expect_vec3_near(get_listener_forward(), forward);
        expect_vec3_near(get_listener_up(), up);
    }
}

//==============================================================================
//                              Listener Defaults
//==============================================================================

TEST_F(PublicApiTests, ListenerDefaults)
{
    const vec3 default_forward(0.0f, 0.0f, -1.0f);

    // Test 1: before any set
    {
        expect_vec3_near(get_listener_forward(), default_forward);
        expect_vec3_near(get_listener_up(), vec3::up());
    }

    // Test 2: after shutdown()
    {
        initialize_soundcoe();
        ASSERT_TRUE(set_listener_forward(vec3(1.0f, 0.0f, 0.0f)));
        ASSERT_TRUE(set_listener_up(vec3(0.0f, 0.0f, 1.0f)));
        shutdown();
        expect_vec3_near(get_listener_forward(), default_forward);
        expect_vec3_near(get_listener_up(), vec3::up());
    }
}

#if SOUNDCOE_LOGGING
//==============================================================================
//                                   Logging
//==============================================================================

TEST_F(PublicApiTests, Logging)
{
    struct sink_guard
    {
        logcoe::sink_id m_id = 0;

        ~sink_guard() { internal::get_logger().remove_sink(m_id); }
    };

    std::vector<std::string> lines;
    const sink_guard sink{internal::get_logger().add_sink([&lines](logcoe::log_level, std::string_view line)
    { lines.emplace_back(line); })};

    auto has_line_with = [&lines](std::string_view text)
    {
        for (const auto &line : lines)
            if (line.find(text) != std::string::npos) return true;
        return false;
    };
    const auto root = test_audio_files::s_test_root_dir.string();

    // Test 1: info lines carry the soundcoe tag
    {
        ASSERT_TRUE(initialize(root, 8, 32, "sfx", "music", log_level::info));
        EXPECT_TRUE(has_line_with("[INFO] [soundcoe]"));
    }

    // Test 2: the level passed to initialize() applies
    {
        shutdown();
        lines.clear();
        ASSERT_TRUE(initialize(root, 8, 32, "sfx", "music", log_level::error));
        EXPECT_FALSE(play_sound("missing.wav").has_value());
        EXPECT_TRUE(has_line_with("[ERROR] [soundcoe]"));
        EXPECT_FALSE(has_line_with("[INFO]"));
        EXPECT_FALSE(has_line_with("[WARNING]"));
    }

    // Test 3: set_log_level() changes the level while initialized
    {
        lines.clear();
        set_log_level(log_level::none);
        EXPECT_FALSE(play_sound("missing.wav").has_value());
        EXPECT_TRUE(lines.empty());

        set_log_level(log_level::error);
        EXPECT_FALSE(play_sound("missing.wav").has_value());
        EXPECT_TRUE(has_line_with("[ERROR] [soundcoe]"));
    }

    // Test 4: nothing is logged after shutdown(), also after set_log_level()
    {
        shutdown();
        lines.clear();
        set_log_level(log_level::debug);
        EXPECT_FALSE(play_sound("missing.wav").has_value());
        EXPECT_TRUE(lines.empty());
    }

    // Test 5: a failed initialize() logs its error, then nothing
    {
        ASSERT_FALSE(initialize(root + "/missing", 8, 32, "sfx", "music", log_level::error));
        EXPECT_TRUE(has_line_with("[ERROR] [soundcoe]"));
        lines.clear();
        set_log_level(log_level::debug);
        EXPECT_FALSE(play_sound("missing.wav").has_value());
        EXPECT_TRUE(lines.empty());
    }
}
#endif
