#include <soundcoe/core/fail_point.hpp>
#include <soundcoe/core/types.hpp>
#include <soundcoe/playback/sound_manager.hpp>
#include <AL/al.h>
#include <gtest/gtest.h>
#include <utils/test_audio_files.hpp>
#include <utils/test_fail_points.hpp>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <future>
#include <initializer_list>
#include <thread>
#include <vector>

using namespace soundcoe;
using namespace soundcoe::internal;

namespace
{
    void expect_vec3_near(const vec3 &actual, const vec3 &expected)
    {
        EXPECT_NEAR(actual.x, expected.x, 1e-5f);
        EXPECT_NEAR(actual.y, expected.y, 1e-5f);
        EXPECT_NEAR(actual.z, expected.z, 1e-5f);
    }
} // namespace

//==============================================================================
//             SoundManagerTests - SoundManager functionality tests
//==============================================================================

class SoundManagerTests : public ::testing::Test
{
protected:
    sound_manager m_sound_manager;

    void SetUp() override { test_audio_files::create_test_files(); }

    void TearDown() override
    {
        try
        {
            m_sound_manager.shutdown();
        }
        catch (...)
        {
        }
        test_audio_files::cleanup();
    }

    void initialize_sound_manager()
    {
        ASSERT_TRUE(m_sound_manager.initialize(test_audio_files::s_test_root_dir.string(), 8, 32));
    }

    void wait_for_fade(float duration)
    {
        auto start = std::chrono::steady_clock::now();
        auto target_duration = std::chrono::duration<float>(duration + 0.1f);

        while (std::chrono::steady_clock::now() - start < target_duration)
        {
            m_sound_manager.update();
            std::this_thread::sleep_for(std::chrono::milliseconds(16)); // ~60 FPS
        }
    }

    void step_fade()
    {
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        m_sound_manager.update();
    }

    // The one source that is playing or paused. Relies on OpenAL-Soft giving sources small ids.
    static ALuint active_source()
    {
        std::vector<ALuint> active;
        for (ALuint id = 1; id <= 256; ++id)
        {
            if (!alIsSource(id)) continue;

            ALint state = 0;
            alGetSourcei(id, AL_SOURCE_STATE, &state);
            if (state == AL_PLAYING || state == AL_PAUSED) active.push_back(id);
        }

        EXPECT_EQ(active.size(), 1);
        return active.empty() ? 0 : active.front();
    }

    static float source_value(ALenum property)
    {
        float value = -1.0f;
        alGetSourcef(active_source(), property, &value);
        return value;
    }

    static vec3 source_vector(ALenum property)
    {
        vec3 value;
        alGetSource3f(active_source(), property, &value.x, &value.y, &value.z);
        return value;
    }
};

//==============================================================================
//                                  Lifecycle
//==============================================================================

TEST_F(SoundManagerTests, Lifecycle)
{
    // Test 1: initialize, shutdown and a second initialize
    {
        initialize_sound_manager();
        EXPECT_TRUE(m_sound_manager.is_initialized());

        m_sound_manager.shutdown();
        EXPECT_FALSE(m_sound_manager.is_initialized());

        EXPECT_TRUE(m_sound_manager.initialize(test_audio_files::s_test_root_dir.string()));
        EXPECT_TRUE(m_sound_manager.is_initialized());

        auto r = m_sound_manager.initialize(test_audio_files::s_test_root_dir.string());
        ASSERT_FALSE(r);
        EXPECT_EQ(r.error().code, error_code::already_initialized);
        EXPECT_TRUE(m_sound_manager.is_initialized());
    }

    // Test 2: empty and missing root directory
    {
        sound_manager manager;

        auto empty = manager.initialize("");
        ASSERT_FALSE(empty);
        EXPECT_EQ(empty.error().code, error_code::invalid_argument);

        auto missing = manager.initialize("/nonexistent/path");
        ASSERT_FALSE(missing);
        EXPECT_EQ(missing.error().code, error_code::directory_not_found);

        EXPECT_FALSE(manager.is_initialized());
    }
}

//==============================================================================
//                                   Playing
//==============================================================================

TEST_F(SoundManagerTests, Playing)
{
    initialize_sound_manager();

    // Test 1: play a sound
    {
        auto handle = m_sound_manager.play_sound("beep.wav");
        ASSERT_TRUE(handle);
        EXPECT_TRUE(sound_manager::is_handle_valid(*handle));

        m_sound_manager.update();
        auto r = m_sound_manager.is_sound_playing(*handle);
        ASSERT_TRUE(r);
        EXPECT_TRUE(*r);
        EXPECT_EQ(m_sound_manager.get_active_sounds_count(), 1);
    }

    // Test 2: play music
    {
        auto handle = m_sound_manager.play_music("background.wav");
        ASSERT_TRUE(handle);
        EXPECT_TRUE(sound_manager::is_handle_valid(*handle));

        m_sound_manager.update();
        auto r = m_sound_manager.is_music_playing(*handle);
        ASSERT_TRUE(r);
        EXPECT_TRUE(*r);
        EXPECT_EQ(m_sound_manager.get_active_music_count(), 1);
    }

    // Test 3: play a 3D sound
    {
        vec3 position(1.0f, 2.0f, 3.0f);
        vec3 velocity(0.1f, 0.2f, 0.3f);

        auto handle = m_sound_manager.play_sound3d("beep.wav", position, velocity);
        ASSERT_TRUE(handle);

        m_sound_manager.update();
        auto r = m_sound_manager.is_sound_playing(*handle);
        ASSERT_TRUE(r);
        EXPECT_TRUE(*r);
    }
}

//==============================================================================
//                                Invalid Inputs
//==============================================================================

TEST_F(SoundManagerTests, InvalidInputs)
{
    initialize_sound_manager();

    // Test 1: missing file and empty music name
    {
        auto handle = m_sound_manager.play_sound("nonexistent/file.wav");
        ASSERT_FALSE(handle);
        EXPECT_EQ(handle.error().code, error_code::file_not_found);

        auto music_handle_ = m_sound_manager.play_music("");
        ASSERT_FALSE(music_handle_);
        EXPECT_EQ(music_handle_.error().code, error_code::file_not_found);
    }

    // Test 2: fade in with a bad duration
    {
        auto sound = m_sound_manager.fade_in_sound("beep.wav", 0.0f);
        ASSERT_FALSE(sound);
        EXPECT_EQ(sound.error().code, error_code::invalid_argument);
        EXPECT_EQ(m_sound_manager.get_active_sounds_count(), 0);

        auto music = m_sound_manager.fade_in_music("background.wav", -1.0f);
        ASSERT_FALSE(music);
        EXPECT_EQ(music.error().code, error_code::invalid_argument);
        EXPECT_EQ(m_sound_manager.get_active_music_count(), 0);
    }

    // Test 3: empty and missing scene names
    {
        auto empty = m_sound_manager.load_scene("");
        ASSERT_FALSE(empty);
        EXPECT_EQ(empty.error().code, error_code::invalid_argument);

        auto missing = m_sound_manager.load_scene("nonexistent");
        ASSERT_FALSE(missing);
        EXPECT_EQ(missing.error().code, error_code::directory_not_found);

        EXPECT_FALSE(m_sound_manager.is_scene_loaded(""));
        EXPECT_FALSE(m_sound_manager.is_scene_loaded("nonexistent"));
    }

    // Test 4: pause and resume with invalid handles
    {
        auto pause = m_sound_manager.pause_sound(INVALID_SOUND_HANDLE);
        ASSERT_FALSE(pause);
        EXPECT_EQ(pause.error().code, error_code::invalid_handle);

        auto resume = m_sound_manager.resume_music(INVALID_MUSIC_HANDLE);
        ASSERT_FALSE(resume);
        EXPECT_EQ(resume.error().code, error_code::invalid_handle);
    }

    // Test 5: invalid and unknown handles
    {
        auto sound_playing = m_sound_manager.is_sound_playing(INVALID_SOUND_HANDLE);
        ASSERT_FALSE(sound_playing);
        EXPECT_EQ(sound_playing.error().code, error_code::invalid_handle);

        auto music_playing = m_sound_manager.is_music_playing(INVALID_MUSIC_HANDLE);
        ASSERT_FALSE(music_playing);
        EXPECT_EQ(music_playing.error().code, error_code::invalid_handle);

        auto sound_volume = m_sound_manager.set_sound_volume(999, 0.5f);
        ASSERT_FALSE(sound_volume);
        EXPECT_EQ(sound_volume.error().code, error_code::invalid_handle);

        auto invalid_sound_volume = m_sound_manager.set_sound_volume(INVALID_SOUND_HANDLE, 0.5f);
        ASSERT_FALSE(invalid_sound_volume);
        EXPECT_EQ(invalid_sound_volume.error().code, error_code::invalid_handle);

        auto music_pitch = m_sound_manager.set_music_pitch(999, 1.2f);
        ASSERT_FALSE(music_pitch);
        EXPECT_EQ(music_pitch.error().code, error_code::invalid_handle);

        auto sound = m_sound_manager.fade_out_sound(999, 1.0f);
        ASSERT_FALSE(sound);
        EXPECT_EQ(sound.error().code, error_code::invalid_handle);

        auto music = m_sound_manager.fade_out_music(999, 1.0f);
        ASSERT_FALSE(music);
        EXPECT_EQ(music.error().code, error_code::invalid_handle);

        auto invalid = m_sound_manager.fade_out_sound(INVALID_SOUND_HANDLE, 1.0f);
        ASSERT_FALSE(invalid);
        EXPECT_EQ(invalid.error().code, error_code::invalid_handle);
    }

    // Test 6: bad fade arguments on a playing sound
    {
        auto handle = m_sound_manager.play_sound("beep.wav");
        ASSERT_TRUE(handle);

        m_sound_manager.update();

        auto zero_duration = m_sound_manager.fade_out_sound(*handle, 0.0f);
        ASSERT_FALSE(zero_duration);
        EXPECT_EQ(zero_duration.error().code, error_code::invalid_argument);

        auto negative_duration = m_sound_manager.fade_out_sound(*handle, -1.0f);
        ASSERT_FALSE(negative_duration);
        EXPECT_EQ(negative_duration.error().code, error_code::invalid_argument);

        auto negative_target = m_sound_manager.fade_to_volume_sound(*handle, -0.5f, 1.0f);
        ASSERT_FALSE(negative_target);
        EXPECT_EQ(negative_target.error().code, error_code::invalid_argument);

        auto zero_fade_duration = m_sound_manager.fade_to_volume_sound(*handle, 1.0f, 0.0f);
        ASSERT_FALSE(zero_fade_duration);
        EXPECT_EQ(zero_fade_duration.error().code, error_code::invalid_argument);
    }
}

//==============================================================================
//                                 Play Errors
//==============================================================================

TEST_F(SoundManagerTests, PlayErrors)
{
    // Test 1: play_sound before initialize
    {
        sound_manager manager;
        auto r = manager.play_sound("beep.wav");
        ASSERT_FALSE(r);
        EXPECT_EQ(r.error().code, error_code::not_initialized);
    }

    initialize_sound_manager();

    // Test 2: missing file
    {
        auto r = m_sound_manager.play_sound("missing.wav");
        ASSERT_FALSE(r);
        EXPECT_EQ(r.error().code, error_code::file_not_found);
    }

    // Test 3: failed play leaves nothing active
    EXPECT_EQ(m_sound_manager.get_active_sounds_count(), 0);
}

//==============================================================================
//                                Sound Controls
//==============================================================================

TEST_F(SoundManagerTests, SoundControls)
{
    initialize_sound_manager();

    // Test 1: pause, resume and stop
    {
        auto handle = m_sound_manager.play_sound("beep.wav");
        ASSERT_TRUE(handle);

        m_sound_manager.update();
        auto playing = m_sound_manager.is_sound_playing(*handle);
        ASSERT_TRUE(playing);
        EXPECT_TRUE(*playing);

        EXPECT_TRUE(m_sound_manager.pause_sound(*handle));
        m_sound_manager.update();
        auto paused = m_sound_manager.is_sound_paused(*handle);
        ASSERT_TRUE(paused);
        EXPECT_TRUE(*paused);

        EXPECT_TRUE(m_sound_manager.resume_sound(*handle));
        m_sound_manager.update();
        auto resumed = m_sound_manager.is_sound_playing(*handle);
        ASSERT_TRUE(resumed);
        EXPECT_TRUE(*resumed);

        EXPECT_TRUE(m_sound_manager.stop_sound(*handle));
        m_sound_manager.update();
        EXPECT_EQ(m_sound_manager.get_active_sounds_count(), 0);
    }

    // Test 2: volume, pitch, position and velocity
    {
        auto handle = m_sound_manager.play_sound("beep.wav", 0.5f, 1.2f);
        ASSERT_TRUE(handle);

        m_sound_manager.update();

        EXPECT_TRUE(m_sound_manager.set_sound_volume(*handle, 0.8f));
        EXPECT_TRUE(m_sound_manager.set_sound_pitch(*handle, 0.9f));

        vec3 new_pos(5.0f, 6.0f, 7.0f);
        EXPECT_TRUE(m_sound_manager.set_sound_position(*handle, new_pos));

        vec3 new_vel(0.5f, 0.6f, 0.7f);
        EXPECT_TRUE(m_sound_manager.set_sound_velocity(*handle, new_vel));
    }
}

//==============================================================================
//                             Master and Listener
//==============================================================================

TEST_F(SoundManagerTests, MasterAndListener)
{
    initialize_sound_manager();

    // Test 1: master volumes
    {
        m_sound_manager.set_master_volume(0.8f);
        EXPECT_EQ(m_sound_manager.get_master_volume(), 0.8f);

        m_sound_manager.set_master_sounds_volume(0.6f);
        EXPECT_EQ(m_sound_manager.get_master_sounds_volume(), 0.6f);

        m_sound_manager.set_master_music_volume(0.4f);
        EXPECT_EQ(m_sound_manager.get_master_music_volume(), 0.4f);
    }

    // Test 2: master pitches
    {
        m_sound_manager.set_master_pitch(1.2f);
        EXPECT_EQ(m_sound_manager.get_master_pitch(), 1.2f);

        m_sound_manager.set_master_sounds_pitch(0.9f);
        EXPECT_EQ(m_sound_manager.get_master_sounds_pitch(), 0.9f);

        m_sound_manager.set_master_music_pitch(1.1f);
        EXPECT_EQ(m_sound_manager.get_master_music_pitch(), 1.1f);
    }

    // Test 3: mute and unmute
    {
        EXPECT_FALSE(m_sound_manager.is_muted());
        EXPECT_FALSE(m_sound_manager.is_sounds_muted());
        EXPECT_FALSE(m_sound_manager.is_music_muted());

        m_sound_manager.mute_all_sounds();
        EXPECT_TRUE(m_sound_manager.is_sounds_muted());

        m_sound_manager.mute_all_music();
        EXPECT_TRUE(m_sound_manager.is_music_muted());

        m_sound_manager.mute_all();
        EXPECT_TRUE(m_sound_manager.is_muted());

        m_sound_manager.unmute_all();
        EXPECT_FALSE(m_sound_manager.is_muted());
        EXPECT_FALSE(m_sound_manager.is_sounds_muted());
        EXPECT_FALSE(m_sound_manager.is_music_muted());
    }

    // Test 4: listener position, velocity and orientation
    {
        vec3 position(1.0f, 2.0f, 3.0f);
        vec3 velocity(0.1f, 0.2f, 0.3f);
        vec3 forward(0.0f, 0.0f, -1.0f);
        vec3 up(0.0f, 1.0f, 0.0f);

        EXPECT_TRUE(m_sound_manager.update_listener(position, velocity, forward, up));

        EXPECT_EQ(m_sound_manager.get_listener_position(), position);
        EXPECT_EQ(m_sound_manager.get_listener_velocity(), velocity);
        EXPECT_EQ(m_sound_manager.get_listener_forward(), forward);
        EXPECT_EQ(m_sound_manager.get_listener_up(), up);

        vec3 new_position(4.0f, 5.0f, 6.0f);
        EXPECT_TRUE(m_sound_manager.set_listener_position(new_position));
        EXPECT_EQ(m_sound_manager.get_listener_position(), new_position);

        vec3 new_velocity(0.4f, 0.5f, 0.6f);
        EXPECT_TRUE(m_sound_manager.set_listener_velocity(new_velocity));
        EXPECT_EQ(m_sound_manager.get_listener_velocity(), new_velocity);

        vec3 new_forward(1.0f, 0.0f, 0.0f);
        EXPECT_TRUE(m_sound_manager.set_listener_forward(new_forward));
        EXPECT_EQ(m_sound_manager.get_listener_forward(), new_forward);

        vec3 new_up(0.0f, 0.0f, 1.0f);
        EXPECT_TRUE(m_sound_manager.set_listener_up(new_up));
        EXPECT_EQ(m_sound_manager.get_listener_up(), new_up);
    }
}

//==============================================================================
//                                   Fade In
//==============================================================================

TEST_F(SoundManagerTests, FadeIn)
{
    initialize_sound_manager();

    // Test 1: fade in a sound
    {
        auto handle = m_sound_manager.fade_in_sound("beep.wav", 0.1f, 1.0f);
        ASSERT_TRUE(handle);

        m_sound_manager.update();
        auto playing = m_sound_manager.is_sound_playing(*handle);
        ASSERT_TRUE(playing);
        EXPECT_TRUE(*playing);

        wait_for_fade(0.1f);
        auto still_playing = m_sound_manager.is_sound_playing(*handle);
        ASSERT_TRUE(still_playing);
        EXPECT_TRUE(*still_playing);
    }

    // Test 2: fade in music
    {
        auto handle = m_sound_manager.fade_in_music("background.wav", 0.1f, 0.8f);
        ASSERT_TRUE(handle);

        m_sound_manager.update();
        auto playing = m_sound_manager.is_music_playing(*handle);
        ASSERT_TRUE(playing);
        EXPECT_TRUE(*playing);

        wait_for_fade(0.1f);
        auto still_playing = m_sound_manager.is_music_playing(*handle);
        ASSERT_TRUE(still_playing);
        EXPECT_TRUE(*still_playing);
    }

    // Test 3: fade sound and music to a volume
    {
        auto sound_handle_ = m_sound_manager.play_sound("beep.wav", 1.0f);
        ASSERT_TRUE(sound_handle_);

        auto music_handle_ = m_sound_manager.play_music("background.wav", 0.5f);
        ASSERT_TRUE(music_handle_);

        m_sound_manager.update();

        EXPECT_TRUE(m_sound_manager.fade_to_volume_sound(*sound_handle_, 0.3f, 0.1f));
        EXPECT_TRUE(m_sound_manager.fade_to_volume_music(*music_handle_, 0.8f, 0.1f));

        wait_for_fade(0.1f);

        auto sound_playing = m_sound_manager.is_sound_playing(*sound_handle_);
        ASSERT_TRUE(sound_playing);
        EXPECT_TRUE(*sound_playing);
        auto music_playing = m_sound_manager.is_music_playing(*music_handle_);
        ASSERT_TRUE(music_playing);
        EXPECT_TRUE(*music_playing);
    }

    // Test 4: sound gain ramps up from silence and ends at the target
    {
        ASSERT_TRUE(m_sound_manager.stop_all());
        ASSERT_TRUE(m_sound_manager.fade_in_sound("beep.wav", 5.0f, 0.8f, 1.0f, true));
        EXPECT_FLOAT_EQ(source_value(AL_GAIN), 0.0f);

        step_fade();
        EXPECT_GT(source_value(AL_GAIN), 0.0f);
        EXPECT_LT(source_value(AL_GAIN), 0.8f);

        ASSERT_TRUE(m_sound_manager.stop_all());
        ASSERT_TRUE(m_sound_manager.fade_in_sound("beep.wav", 0.1f, 0.8f, 1.0f, true));
        wait_for_fade(0.1f);
        EXPECT_FLOAT_EQ(source_value(AL_GAIN), 0.8f);
    }

    // Test 5: music gain ramps up from silence and ends at the target
    {
        ASSERT_TRUE(m_sound_manager.stop_all());
        ASSERT_TRUE(m_sound_manager.fade_in_music("background.wav", 5.0f, 0.8f));
        EXPECT_FLOAT_EQ(source_value(AL_GAIN), 0.0f);

        step_fade();
        EXPECT_GT(source_value(AL_GAIN), 0.0f);
        EXPECT_LT(source_value(AL_GAIN), 0.8f);

        ASSERT_TRUE(m_sound_manager.stop_all());
        ASSERT_TRUE(m_sound_manager.fade_in_music("background.wav", 0.1f, 0.8f));
        wait_for_fade(0.1f);
        EXPECT_FLOAT_EQ(source_value(AL_GAIN), 0.8f);
    }

    // Test 6: fade_to_volume_sound moves the gain between the two values
    {
        ASSERT_TRUE(m_sound_manager.stop_all());
        auto handle = m_sound_manager.play_sound("beep.wav", 1.0f, 1.0f, true);
        ASSERT_TRUE(handle);

        m_sound_manager.update();
        ASSERT_TRUE(m_sound_manager.fade_to_volume_sound(*handle, 0.2f, 5.0f));
        step_fade();
        EXPECT_GT(source_value(AL_GAIN), 0.2f);
        EXPECT_LT(source_value(AL_GAIN), 1.0f);

        ASSERT_TRUE(m_sound_manager.fade_to_volume_sound(*handle, 0.5f, 0.1f));
        wait_for_fade(0.1f);
        EXPECT_FLOAT_EQ(source_value(AL_GAIN), 0.5f);
    }

    // Test 7: fade_to_volume_music moves the gain between the two values
    {
        ASSERT_TRUE(m_sound_manager.stop_all());
        auto handle = m_sound_manager.play_music("background.wav", 0.2f);
        ASSERT_TRUE(handle);

        m_sound_manager.update();
        ASSERT_TRUE(m_sound_manager.fade_to_volume_music(*handle, 1.0f, 5.0f));
        step_fade();
        EXPECT_GT(source_value(AL_GAIN), 0.2f);
        EXPECT_LT(source_value(AL_GAIN), 1.0f);

        ASSERT_TRUE(m_sound_manager.fade_to_volume_music(*handle, 0.5f, 0.1f));
        wait_for_fade(0.1f);
        EXPECT_FLOAT_EQ(source_value(AL_GAIN), 0.5f);
    }
}

//==============================================================================
//                              Update And Idle Time
//==============================================================================

TEST_F(SoundManagerTests, UpdateAndIdleTime)
{
    initialize_sound_manager();

    // Test 1: update() tells if anything is playing or fading
    {
        EXPECT_FALSE(m_sound_manager.update());

        auto sound = m_sound_manager.play_sound("beep.wav", 1.0f, 1.0f, true);
        ASSERT_TRUE(sound);
        EXPECT_TRUE(m_sound_manager.update());
        ASSERT_TRUE(m_sound_manager.pause_sound(*sound));
        EXPECT_FALSE(m_sound_manager.update());
        ASSERT_TRUE(m_sound_manager.stop_all());

        auto music = m_sound_manager.fade_in_music("background.wav", 5.0f);
        ASSERT_TRUE(music);
        ASSERT_TRUE(m_sound_manager.pause_music(*music));
        EXPECT_TRUE(m_sound_manager.update());
        ASSERT_TRUE(m_sound_manager.stop_all());
        EXPECT_FALSE(m_sound_manager.update());
    }

    // Test 2: a fade started after a long time without update() starts from the beginning
    {
        m_sound_manager.update();
        std::this_thread::sleep_for(std::chrono::milliseconds(300));
        ASSERT_TRUE(m_sound_manager.fade_in_sound("beep.wav", 5.0f, 1.0f, 1.0f, true));
        m_sound_manager.update();

        // Counting the 300 ms before the fade would give at least 0.06
        EXPECT_LT(source_value(AL_GAIN), 0.05f);
    }
}

//==============================================================================
//                                   Fade Out
//==============================================================================

TEST_F(SoundManagerTests, FadeOut)
{
    initialize_sound_manager();

    // Test 1: fade out a sound
    {
        auto handle = m_sound_manager.play_sound("beep.wav");
        ASSERT_TRUE(handle);

        m_sound_manager.update();
        auto r = m_sound_manager.is_sound_playing(*handle);
        ASSERT_TRUE(r);
        EXPECT_TRUE(*r);

        EXPECT_TRUE(m_sound_manager.fade_out_sound(*handle, 0.1f));
        wait_for_fade(1.0f);

        EXPECT_EQ(m_sound_manager.get_active_sounds_count(), 0);
    }

    // Test 2: fade out music
    {
        auto handle = m_sound_manager.play_music("background.wav");
        ASSERT_TRUE(handle);

        m_sound_manager.update();
        auto r = m_sound_manager.is_music_playing(*handle);
        ASSERT_TRUE(r);
        EXPECT_TRUE(*r);

        EXPECT_TRUE(m_sound_manager.fade_out_music(*handle, 0.1f));
        wait_for_fade(1.0f);

        EXPECT_EQ(m_sound_manager.get_active_music_count(), 0);
    }

    // Test 3: sound gain falls, then the handle is gone
    {
        auto handle = m_sound_manager.play_sound("beep.wav", 1.0f, 1.0f, true);
        ASSERT_TRUE(handle);

        m_sound_manager.update();
        ASSERT_TRUE(m_sound_manager.fade_out_sound(*handle, 5.0f));
        step_fade();
        float gain = source_value(AL_GAIN);
        EXPECT_LT(gain, 1.0f);
        EXPECT_GT(gain, 0.0f);

        step_fade();
        EXPECT_LT(source_value(AL_GAIN), gain);

        ASSERT_TRUE(m_sound_manager.fade_out_sound(*handle, 0.1f));
        wait_for_fade(0.1f);
        auto playing = m_sound_manager.is_sound_playing(*handle);
        ASSERT_FALSE(playing);
        EXPECT_EQ(playing.error().code, error_code::invalid_handle);
    }

    // Test 4: music gain falls, then the handle is gone
    {
        auto handle = m_sound_manager.play_music("background.wav");
        ASSERT_TRUE(handle);

        m_sound_manager.update();
        ASSERT_TRUE(m_sound_manager.fade_out_music(*handle, 5.0f));
        step_fade();
        float gain = source_value(AL_GAIN);
        EXPECT_LT(gain, 1.0f);
        EXPECT_GT(gain, 0.0f);

        step_fade();
        EXPECT_LT(source_value(AL_GAIN), gain);

        ASSERT_TRUE(m_sound_manager.fade_out_music(*handle, 0.1f));
        wait_for_fade(0.1f);
        auto playing = m_sound_manager.is_music_playing(*handle);
        ASSERT_FALSE(playing);
        EXPECT_EQ(playing.error().code, error_code::invalid_handle);
    }
}

//==============================================================================
//                              Volume and Pitch
//==============================================================================

TEST_F(SoundManagerTests, VolumeAndPitchStacking)
{
    initialize_sound_manager();

    // Test 1: sound volume and pitch are per-sound x category x master, on play and on every master change
    {
        m_sound_manager.set_master_volume(0.8f);
        m_sound_manager.set_master_sounds_volume(0.5f);
        m_sound_manager.set_master_pitch(1.2f);
        m_sound_manager.set_master_sounds_pitch(0.9f);

        ASSERT_TRUE(m_sound_manager.play_sound("beep.wav", 0.5f, 1.5f, true));
        EXPECT_FLOAT_EQ(source_value(AL_GAIN), 0.5f * 0.8f * 0.5f);
        EXPECT_FLOAT_EQ(source_value(AL_PITCH), 1.5f * 1.2f * 0.9f);

        m_sound_manager.set_master_volume(0.6f);
        EXPECT_FLOAT_EQ(source_value(AL_GAIN), 0.5f * 0.6f * 0.5f);

        m_sound_manager.set_master_sounds_volume(0.7f);
        EXPECT_FLOAT_EQ(source_value(AL_GAIN), 0.5f * 0.6f * 0.7f);

        m_sound_manager.set_master_pitch(0.8f);
        EXPECT_FLOAT_EQ(source_value(AL_PITCH), 1.5f * 0.8f * 0.9f);

        m_sound_manager.set_master_sounds_pitch(1.1f);
        EXPECT_FLOAT_EQ(source_value(AL_PITCH), 1.5f * 0.8f * 1.1f);
    }

    // Test 2: music stacks the same way with its own category
    {
        ASSERT_TRUE(m_sound_manager.stop_all());
        m_sound_manager.set_master_volume(0.8f);
        m_sound_manager.set_master_music_volume(0.5f);
        m_sound_manager.set_master_pitch(1.2f);
        m_sound_manager.set_master_music_pitch(0.9f);

        ASSERT_TRUE(m_sound_manager.play_music("background.wav", 0.5f, 1.5f));
        EXPECT_FLOAT_EQ(source_value(AL_GAIN), 0.5f * 0.8f * 0.5f);
        EXPECT_FLOAT_EQ(source_value(AL_PITCH), 1.5f * 1.2f * 0.9f);

        m_sound_manager.set_master_volume(0.6f);
        EXPECT_FLOAT_EQ(source_value(AL_GAIN), 0.5f * 0.6f * 0.5f);

        m_sound_manager.set_master_music_volume(0.7f);
        EXPECT_FLOAT_EQ(source_value(AL_GAIN), 0.5f * 0.6f * 0.7f);

        m_sound_manager.set_master_pitch(0.8f);
        EXPECT_FLOAT_EQ(source_value(AL_PITCH), 1.5f * 0.8f * 0.9f);

        m_sound_manager.set_master_music_pitch(1.1f);
        EXPECT_FLOAT_EQ(source_value(AL_PITCH), 1.5f * 0.8f * 1.1f);
    }
}

//==============================================================================
//                                Mute Playing
//==============================================================================

TEST_F(SoundManagerTests, MutePlaying)
{
    initialize_sound_manager();
    m_sound_manager.set_master_volume(0.8f);

    // Test 1: mute and unmute a playing sound
    {
        m_sound_manager.set_master_sounds_volume(0.5f);
        ASSERT_TRUE(m_sound_manager.play_sound("beep.wav", 0.5f, 1.0f, true));

        m_sound_manager.mute_all_sounds();
        EXPECT_FLOAT_EQ(source_value(AL_GAIN), 0.0f);
        m_sound_manager.unmute_all_sounds();
        EXPECT_FLOAT_EQ(source_value(AL_GAIN), 0.5f * 0.8f * 0.5f);

        m_sound_manager.mute_all();
        EXPECT_FLOAT_EQ(source_value(AL_GAIN), 0.0f);
        m_sound_manager.unmute_all();
        EXPECT_FLOAT_EQ(source_value(AL_GAIN), 0.5f * 0.8f * 0.5f);
    }

    // Test 2: mute and unmute playing music
    {
        ASSERT_TRUE(m_sound_manager.stop_all());
        m_sound_manager.set_master_music_volume(0.5f);
        ASSERT_TRUE(m_sound_manager.play_music("background.wav", 0.5f));

        m_sound_manager.mute_all_music();
        EXPECT_FLOAT_EQ(source_value(AL_GAIN), 0.0f);
        m_sound_manager.unmute_all_music();
        EXPECT_FLOAT_EQ(source_value(AL_GAIN), 0.5f * 0.8f * 0.5f);

        m_sound_manager.mute_all();
        EXPECT_FLOAT_EQ(source_value(AL_GAIN), 0.0f);
        m_sound_manager.unmute_all();
        EXPECT_FLOAT_EQ(source_value(AL_GAIN), 0.5f * 0.8f * 0.5f);
    }
}

//==============================================================================
//                              Mute New Audio
//==============================================================================

TEST_F(SoundManagerTests, MuteNewAudio)
{
    initialize_sound_manager();
    m_sound_manager.set_master_volume(0.8f);
    m_sound_manager.set_master_sounds_volume(0.5f);
    m_sound_manager.set_master_music_volume(0.5f);
    const float unmuted = 0.5f * 0.8f * 0.5f;

    // Test 1: a sound played while muted is silent, unmute restores it
    {
        m_sound_manager.mute_all_sounds();
        ASSERT_TRUE(m_sound_manager.play_sound("beep.wav", 0.5f, 1.0f, true));
        EXPECT_FLOAT_EQ(source_value(AL_GAIN), 0.0f);
        m_sound_manager.unmute_all_sounds();
        EXPECT_FLOAT_EQ(source_value(AL_GAIN), unmuted);

        ASSERT_TRUE(m_sound_manager.stop_all());
        m_sound_manager.mute_all();
        ASSERT_TRUE(m_sound_manager.play_sound("beep.wav", 0.5f, 1.0f, true));
        EXPECT_FLOAT_EQ(source_value(AL_GAIN), 0.0f);
        m_sound_manager.unmute_all();
        EXPECT_FLOAT_EQ(source_value(AL_GAIN), unmuted);
    }

    // Test 2: a 3D sound played while muted is silent
    {
        ASSERT_TRUE(m_sound_manager.stop_all());
        m_sound_manager.mute_all_sounds();
        ASSERT_TRUE(m_sound_manager.play_sound3d("beep.wav", vec3(1.0f, 2.0f, 3.0f), vec3::zero(), 0.5f, 1.0f, true));
        EXPECT_FLOAT_EQ(source_value(AL_GAIN), 0.0f);
        m_sound_manager.unmute_all_sounds();
        EXPECT_FLOAT_EQ(source_value(AL_GAIN), unmuted);
    }

    // Test 3: music played while muted is silent, unmute restores it
    {
        ASSERT_TRUE(m_sound_manager.stop_all());
        m_sound_manager.mute_all_music();
        ASSERT_TRUE(m_sound_manager.play_music("background.wav", 0.5f, 1.0f, true));
        EXPECT_FLOAT_EQ(source_value(AL_GAIN), 0.0f);
        m_sound_manager.unmute_all_music();
        EXPECT_FLOAT_EQ(source_value(AL_GAIN), unmuted);

        ASSERT_TRUE(m_sound_manager.stop_all());
        m_sound_manager.mute_all();
        ASSERT_TRUE(m_sound_manager.play_music("background.wav", 0.5f, 1.0f, true));
        EXPECT_FLOAT_EQ(source_value(AL_GAIN), 0.0f);
        m_sound_manager.unmute_all();
        EXPECT_FLOAT_EQ(source_value(AL_GAIN), unmuted);
    }

    // Test 4: each mute only silences its own category
    {
        ASSERT_TRUE(m_sound_manager.stop_all());
        m_sound_manager.mute_all_sounds();
        ASSERT_TRUE(m_sound_manager.play_music("background.wav", 0.5f, 1.0f, true));
        EXPECT_FLOAT_EQ(source_value(AL_GAIN), unmuted);
        m_sound_manager.unmute_all_sounds();

        ASSERT_TRUE(m_sound_manager.stop_all());
        m_sound_manager.mute_all_music();
        ASSERT_TRUE(m_sound_manager.play_sound("beep.wav", 0.5f, 1.0f, true));
        EXPECT_FLOAT_EQ(source_value(AL_GAIN), unmuted);
        m_sound_manager.unmute_all_music();
    }
}

//==============================================================================
//                               Mute During Fades
//==============================================================================

TEST_F(SoundManagerTests, MuteDuringFades)
{
    initialize_sound_manager();

    // Test 1: fade in a sound while muted stays silent, unmute after it ends restores the target
    {
        m_sound_manager.mute_all_sounds();
        ASSERT_TRUE(m_sound_manager.fade_in_sound("beep.wav", 0.2f, 0.7f, 1.0f, true));
        EXPECT_FLOAT_EQ(source_value(AL_GAIN), 0.0f);
        step_fade();
        EXPECT_FLOAT_EQ(source_value(AL_GAIN), 0.0f);
        step_fade();
        EXPECT_FLOAT_EQ(source_value(AL_GAIN), 0.0f);

        wait_for_fade(0.2f);
        EXPECT_FLOAT_EQ(source_value(AL_GAIN), 0.0f);
        m_sound_manager.unmute_all_sounds();
        EXPECT_FLOAT_EQ(source_value(AL_GAIN), 0.7f);
    }

    // Test 2: fade in music while muted stays silent
    {
        ASSERT_TRUE(m_sound_manager.stop_all());
        m_sound_manager.mute_all_music();
        ASSERT_TRUE(m_sound_manager.fade_in_music("background.wav", 5.0f, 0.7f, 1.0f, true));
        step_fade();
        EXPECT_FLOAT_EQ(source_value(AL_GAIN), 0.0f);
        step_fade();
        EXPECT_FLOAT_EQ(source_value(AL_GAIN), 0.0f);
        m_sound_manager.unmute_all_music();
    }

    // Test 3: mute during a running fade, the next update keeps it silent, unmute gives the current fade level
    {
        ASSERT_TRUE(m_sound_manager.stop_all());
        ASSERT_TRUE(m_sound_manager.fade_in_sound("beep.wav", 5.0f, 0.7f, 1.0f, true));
        step_fade();
        EXPECT_GT(source_value(AL_GAIN), 0.0f);

        m_sound_manager.mute_all_sounds();
        EXPECT_FLOAT_EQ(source_value(AL_GAIN), 0.0f);
        step_fade();
        EXPECT_FLOAT_EQ(source_value(AL_GAIN), 0.0f);

        // Right after unmute, before any update, the gain is near the start of the 5s fade, not the 0.7 target
        m_sound_manager.unmute_all_sounds();
        EXPECT_GT(source_value(AL_GAIN), 0.0f);
        EXPECT_LT(source_value(AL_GAIN), 0.35f);
    }

    // Test 4: a fade that finishes while muted, unmute gives the target volume
    {
        ASSERT_TRUE(m_sound_manager.stop_all());
        auto handle = m_sound_manager.play_sound("beep.wav", 1.0f, 1.0f, true);
        ASSERT_TRUE(handle);
        ASSERT_TRUE(m_sound_manager.fade_to_volume_sound(*handle, 0.4f, 0.1f));
        m_sound_manager.mute_all_sounds();
        wait_for_fade(0.1f);
        EXPECT_FLOAT_EQ(source_value(AL_GAIN), 0.0f);

        m_sound_manager.unmute_all_sounds();
        EXPECT_FLOAT_EQ(source_value(AL_GAIN), 0.4f);
    }

    // Test 5: a fade out that finishes while muted releases the sound, gain stays 0
    {
        ASSERT_TRUE(m_sound_manager.stop_all());
        auto handle = m_sound_manager.play_sound("beep.wav", 1.0f, 1.0f, true);
        ASSERT_TRUE(handle);
        ALuint source = active_source();
        ASSERT_TRUE(m_sound_manager.fade_out_sound(*handle, 0.1f));
        m_sound_manager.mute_all_sounds();
        wait_for_fade(0.1f);

        EXPECT_EQ(m_sound_manager.get_active_sounds_count(), 0);
        float gain = -1.0f;
        alGetSourcef(source, AL_GAIN, &gain);
        EXPECT_FLOAT_EQ(gain, 0.0f);
        m_sound_manager.unmute_all_sounds();
    }
}

//==============================================================================
//                            Setters Keep The Base
//==============================================================================

TEST_F(SoundManagerTests, SetterVolumeAndPitch)
{
    initialize_sound_manager();
    m_sound_manager.set_master_volume(0.8f);
    m_sound_manager.set_master_sounds_volume(0.5f);
    m_sound_manager.set_master_music_volume(0.5f);
    m_sound_manager.set_master_pitch(1.2f);
    m_sound_manager.set_master_sounds_pitch(0.9f);
    m_sound_manager.set_master_music_pitch(0.9f);

    // Test 1: a volume set on a sound is kept when the master volume or the mute changes
    {
        auto handle = m_sound_manager.play_sound("beep.wav", 1.0f, 1.0f, true);
        ASSERT_TRUE(handle);
        ASSERT_TRUE(m_sound_manager.set_sound_volume(*handle, 0.5f));
        EXPECT_FLOAT_EQ(source_value(AL_GAIN), 0.5f * 0.8f * 0.5f);

        m_sound_manager.set_master_volume(0.6f);
        EXPECT_FLOAT_EQ(source_value(AL_GAIN), 0.5f * 0.6f * 0.5f);
        m_sound_manager.set_master_sounds_volume(0.7f);
        EXPECT_FLOAT_EQ(source_value(AL_GAIN), 0.5f * 0.6f * 0.7f);

        m_sound_manager.mute_all();
        EXPECT_FLOAT_EQ(source_value(AL_GAIN), 0.0f);
        m_sound_manager.unmute_all();
        EXPECT_FLOAT_EQ(source_value(AL_GAIN), 0.5f * 0.6f * 0.7f);
        m_sound_manager.set_master_volume(0.8f);
        m_sound_manager.set_master_sounds_volume(0.5f);
    }

    // Test 2: a volume set on music is kept when the master volume or the mute changes
    {
        ASSERT_TRUE(m_sound_manager.stop_all());
        auto handle = m_sound_manager.play_music("background.wav", 1.0f, 1.0f, true);
        ASSERT_TRUE(handle);
        ASSERT_TRUE(m_sound_manager.set_music_volume(*handle, 0.5f));
        EXPECT_FLOAT_EQ(source_value(AL_GAIN), 0.5f * 0.8f * 0.5f);

        m_sound_manager.set_master_volume(0.6f);
        EXPECT_FLOAT_EQ(source_value(AL_GAIN), 0.5f * 0.6f * 0.5f);
        m_sound_manager.set_master_music_volume(0.7f);
        EXPECT_FLOAT_EQ(source_value(AL_GAIN), 0.5f * 0.6f * 0.7f);

        m_sound_manager.mute_all_music();
        EXPECT_FLOAT_EQ(source_value(AL_GAIN), 0.0f);
        m_sound_manager.unmute_all_music();
        EXPECT_FLOAT_EQ(source_value(AL_GAIN), 0.5f * 0.6f * 0.7f);
        m_sound_manager.set_master_volume(0.8f);
        m_sound_manager.set_master_music_volume(0.5f);
    }

    // Test 3: a pitch set on a sound is kept when the master pitch changes
    {
        ASSERT_TRUE(m_sound_manager.stop_all());
        auto handle = m_sound_manager.play_sound("beep.wav", 1.0f, 1.0f, true);
        ASSERT_TRUE(handle);
        ASSERT_TRUE(m_sound_manager.set_sound_pitch(*handle, 1.5f));
        EXPECT_FLOAT_EQ(source_value(AL_PITCH), 1.5f * 1.2f * 0.9f);

        m_sound_manager.set_master_pitch(0.8f);
        EXPECT_FLOAT_EQ(source_value(AL_PITCH), 1.5f * 0.8f * 0.9f);
        m_sound_manager.set_master_sounds_pitch(1.1f);
        EXPECT_FLOAT_EQ(source_value(AL_PITCH), 1.5f * 0.8f * 1.1f);
        m_sound_manager.set_master_pitch(1.2f);
        m_sound_manager.set_master_sounds_pitch(0.9f);
    }

    // Test 4: a pitch set on music is kept when the master pitch changes
    {
        ASSERT_TRUE(m_sound_manager.stop_all());
        auto handle = m_sound_manager.play_music("background.wav", 1.0f, 1.0f, true);
        ASSERT_TRUE(handle);
        ASSERT_TRUE(m_sound_manager.set_music_pitch(*handle, 1.5f));
        EXPECT_FLOAT_EQ(source_value(AL_PITCH), 1.5f * 1.2f * 0.9f);

        m_sound_manager.set_master_pitch(0.8f);
        EXPECT_FLOAT_EQ(source_value(AL_PITCH), 1.5f * 0.8f * 0.9f);
        m_sound_manager.set_master_music_pitch(1.1f);
        EXPECT_FLOAT_EQ(source_value(AL_PITCH), 1.5f * 0.8f * 1.1f);
        m_sound_manager.set_master_pitch(1.2f);
        m_sound_manager.set_master_music_pitch(0.9f);
    }

    // Test 5: a volume set while muted stays silent, unmute restores it
    {
        ASSERT_TRUE(m_sound_manager.stop_all());
        auto sound = m_sound_manager.play_sound("beep.wav", 0.2f, 1.0f, true);
        ASSERT_TRUE(sound);

        m_sound_manager.mute_all();
        ASSERT_TRUE(m_sound_manager.set_sound_volume(*sound, 1.0f));
        EXPECT_FLOAT_EQ(source_value(AL_GAIN), 0.0f);
        m_sound_manager.unmute_all();
        EXPECT_FLOAT_EQ(source_value(AL_GAIN), 1.0f * 0.8f * 0.5f);

        m_sound_manager.mute_all_sounds();
        ASSERT_TRUE(m_sound_manager.set_sound_volume(*sound, 0.5f));
        EXPECT_FLOAT_EQ(source_value(AL_GAIN), 0.0f);
        m_sound_manager.unmute_all_sounds();
        EXPECT_FLOAT_EQ(source_value(AL_GAIN), 0.5f * 0.8f * 0.5f);
    }

    // Test 6: a mute of the other category does not silence the setter, a pitch set while muted still applies
    {
        ASSERT_TRUE(m_sound_manager.stop_all());
        auto sound = m_sound_manager.play_sound("beep.wav", 0.2f, 1.0f, true);
        ASSERT_TRUE(sound);

        m_sound_manager.mute_all_music();
        ASSERT_TRUE(m_sound_manager.set_sound_volume(*sound, 1.0f));
        EXPECT_FLOAT_EQ(source_value(AL_GAIN), 1.0f * 0.8f * 0.5f);
        m_sound_manager.unmute_all_music();

        m_sound_manager.mute_all();
        ASSERT_TRUE(m_sound_manager.set_sound_pitch(*sound, 1.5f));
        EXPECT_FLOAT_EQ(source_value(AL_PITCH), 1.5f * 1.2f * 0.9f);
        m_sound_manager.unmute_all();
    }

    // Test 7: a rejected value leaves the base unchanged, also while muted
    {
        ASSERT_TRUE(m_sound_manager.stop_all());
        auto sound = m_sound_manager.play_sound("beep.wav", 0.5f, 1.5f, true);
        ASSERT_TRUE(sound);

        m_sound_manager.mute_all();
        auto bad_volume = m_sound_manager.set_sound_volume(*sound, -1.0f);
        ASSERT_FALSE(bad_volume);
        EXPECT_EQ(bad_volume.error().code, error_code::invalid_argument);
        auto bad_pitch = m_sound_manager.set_sound_pitch(*sound, 0.0f);
        ASSERT_FALSE(bad_pitch);
        EXPECT_EQ(bad_pitch.error().code, error_code::invalid_argument);
        m_sound_manager.unmute_all();
        EXPECT_FLOAT_EQ(source_value(AL_GAIN), 0.5f * 0.8f * 0.5f);
        EXPECT_FLOAT_EQ(source_value(AL_PITCH), 1.5f * 1.2f * 0.9f);

        ASSERT_TRUE(m_sound_manager.stop_all());
        auto music = m_sound_manager.play_music("background.wav", 0.5f, 1.5f, true);
        ASSERT_TRUE(music);
        EXPECT_EQ(m_sound_manager.set_music_volume(*music, -1.0f).error().code, error_code::invalid_argument);
        EXPECT_EQ(m_sound_manager.set_music_pitch(*music, 0.0f).error().code, error_code::invalid_argument);
        EXPECT_FLOAT_EQ(source_value(AL_GAIN), 0.5f * 0.8f * 0.5f);
        EXPECT_FLOAT_EQ(source_value(AL_PITCH), 1.5f * 1.2f * 0.9f);
    }
}

//==============================================================================
//                            Setters During Fades
//==============================================================================

TEST_F(SoundManagerTests, SetterDuringFades)
{
    initialize_sound_manager();

    // Test 1: a volume set during a fade in cancels it
    {
        auto handle = m_sound_manager.fade_in_sound("beep.wav", 5.0f, 1.0f, 1.0f, true);
        ASSERT_TRUE(handle);
        step_fade();
        ASSERT_TRUE(m_sound_manager.set_sound_volume(*handle, 0.6f));
        EXPECT_FLOAT_EQ(source_value(AL_GAIN), 0.6f);
        step_fade();
        EXPECT_FLOAT_EQ(source_value(AL_GAIN), 0.6f);
    }

    // Test 2: a volume set during a fade to a volume cancels it
    {
        ASSERT_TRUE(m_sound_manager.stop_all());
        auto handle = m_sound_manager.play_sound("beep.wav", 1.0f, 1.0f, true);
        ASSERT_TRUE(handle);
        ASSERT_TRUE(m_sound_manager.fade_to_volume_sound(*handle, 0.8f, 5.0f));
        step_fade();
        ASSERT_TRUE(m_sound_manager.set_sound_volume(*handle, 0.3f));
        EXPECT_FLOAT_EQ(source_value(AL_GAIN), 0.3f);
        step_fade();
        EXPECT_FLOAT_EQ(source_value(AL_GAIN), 0.3f);
    }

    // Test 3: a volume set during a fade out keeps the fade running, the sound still stops
    {
        ASSERT_TRUE(m_sound_manager.stop_all());
        auto handle = m_sound_manager.play_sound("beep.wav", 1.0f, 1.0f, true);
        ASSERT_TRUE(handle);
        ASSERT_TRUE(m_sound_manager.fade_out_sound(*handle, 1.0f));
        step_fade();
        ASSERT_TRUE(m_sound_manager.set_sound_volume(*handle, 0.6f));
        step_fade();
        EXPECT_EQ(m_sound_manager.get_active_sounds_count(), 1);
        EXPECT_LT(source_value(AL_GAIN), 1.0f);

        wait_for_fade(1.0f);
        EXPECT_EQ(m_sound_manager.get_active_sounds_count(), 0);
    }

    // Test 4: a pitch set during a fade changes the pitch only, the fade finishes unchanged
    {
        ASSERT_TRUE(m_sound_manager.stop_all());
        auto handle = m_sound_manager.play_sound("beep.wav", 1.0f, 1.0f, true);
        ASSERT_TRUE(handle) << handle.error().message;
        ASSERT_TRUE(m_sound_manager.fade_to_volume_sound(*handle, 0.4f, 0.2f));
        ASSERT_TRUE(m_sound_manager.set_sound_pitch(*handle, 1.5f));
        EXPECT_FLOAT_EQ(source_value(AL_PITCH), 1.5f);

        wait_for_fade(0.2f);
        EXPECT_FLOAT_EQ(source_value(AL_GAIN), 0.4f);
        EXPECT_FLOAT_EQ(source_value(AL_PITCH), 1.5f);
    }
}

//==============================================================================
//                                  3D Sound
//==============================================================================

TEST_F(SoundManagerTests, SpatialProperties)
{
    initialize_sound_manager();

    // Test 1: play_sound3d sets position and velocity, the setters change them
    {
        vec3 position(1.0f, 2.0f, 3.0f);
        vec3 velocity(0.1f, 0.2f, 0.3f);
        auto handle = m_sound_manager.play_sound3d("beep.wav", position, velocity, 1.0f, 1.0f, true);
        ASSERT_TRUE(handle);
        expect_vec3_near(source_vector(AL_POSITION), position);
        expect_vec3_near(source_vector(AL_VELOCITY), velocity);

        vec3 new_position(4.0f, 5.0f, 6.0f);
        ASSERT_TRUE(m_sound_manager.set_sound_position(*handle, new_position));
        expect_vec3_near(source_vector(AL_POSITION), new_position);

        vec3 new_velocity(0.4f, 0.5f, 0.6f);
        ASSERT_TRUE(m_sound_manager.set_sound_velocity(*handle, new_velocity));
        expect_vec3_near(source_vector(AL_VELOCITY), new_velocity);
    }
}

//==============================================================================
//                                    Scenes
//==============================================================================

TEST_F(SoundManagerTests, SceneManagement)
{
    initialize_sound_manager();

    // Test 1: load and unload a scene
    {
        EXPECT_TRUE(m_sound_manager.is_scene_loaded("general"));

        EXPECT_TRUE(m_sound_manager.load_scene("scene1"));
        EXPECT_TRUE(m_sound_manager.is_scene_loaded("scene1"));

        auto handle = m_sound_manager.play_sound("explosion.wav");
        EXPECT_TRUE(handle);

        EXPECT_TRUE(m_sound_manager.unload_scene("scene1"));
        EXPECT_FALSE(m_sound_manager.is_scene_loaded("scene1"));
    }

    // Test 2: unload_scene stops that scene's sound only, update() drops its handle
    {
        ASSERT_TRUE(m_sound_manager.stop_all());
        m_sound_manager.update();
        ASSERT_TRUE(m_sound_manager.load_scene("scene1"));
        ASSERT_TRUE(m_sound_manager.play_sound("explosion.wav", 1.0f, 1.0f, true));
        ASSERT_TRUE(m_sound_manager.play_sound("beep.wav", 0.5f, 1.0f, true));

        ASSERT_TRUE(m_sound_manager.unload_scene("scene1"));
        EXPECT_FLOAT_EQ(source_value(AL_GAIN), 0.5f); // only beep.wav is still playing

        // No handle queries here, they would drop the entry themselves
        EXPECT_EQ(m_sound_manager.get_active_sounds_count(), 2);
        m_sound_manager.update();
        EXPECT_EQ(m_sound_manager.get_active_sounds_count(), 1);
    }
}

//==============================================================================
//                               Scene Edge Cases
//==============================================================================

TEST_F(SoundManagerTests, SceneEdgeCases)
{
    // Test 1: scene calls before initialize
    {
        auto load = m_sound_manager.load_scene("scene1");
        ASSERT_FALSE(load);
        EXPECT_EQ(load.error().code, error_code::not_initialized);

        auto unload = m_sound_manager.unload_scene("scene1");
        ASSERT_FALSE(unload);
        EXPECT_EQ(unload.error().code, error_code::not_initialized);

        EXPECT_FALSE(m_sound_manager.is_scene_loaded("scene1"));
    }

    initialize_sound_manager();

    // Test 2: a scene with no audio files is loaded
    {
        std::filesystem::create_directories(test_audio_files::s_test_root_dir / "empty");
        EXPECT_TRUE(m_sound_manager.load_scene("empty"));
        EXPECT_TRUE(m_sound_manager.is_scene_loaded("empty"));
    }

    // Test 3: loading a loaded scene again changes nothing, unloading an unknown one succeeds
    {
        ASSERT_TRUE(m_sound_manager.load_scene("scene1"));
        EXPECT_TRUE(m_sound_manager.load_scene("scene1"));
        EXPECT_TRUE(m_sound_manager.unload_scene("scene1"));
        EXPECT_FALSE(m_sound_manager.is_scene_loaded("scene1"));
        EXPECT_TRUE(m_sound_manager.unload_scene("unknown"));
        EXPECT_TRUE(m_sound_manager.unload_scene(""));
    }

    // Test 4: a bad file is skipped, and playing it gives its own error
    {
        auto directory = test_audio_files::s_test_root_dir / "corrupt" / "sfx";
        std::filesystem::create_directories(directory);
        std::ofstream(directory / "bad.wav") << "not audio";
        EXPECT_TRUE(m_sound_manager.load_scene("corrupt"));
        EXPECT_TRUE(m_sound_manager.is_scene_loaded("corrupt"));

        auto handle = m_sound_manager.play_sound("bad.wav");
        ASSERT_FALSE(handle);
        EXPECT_EQ(handle.error().code, error_code::unsupported_format);
    }
}

//==============================================================================
//                                  Small Cache
//==============================================================================

TEST_F(SoundManagerTests, SmallCache)
{
    // Two of these don't fit in a 1 MB cache
    constexpr std::uint32_t LARGE_WAV_BYTES = 600000;
    auto directory = test_audio_files::s_test_root_dir / "large" / "sfx";
    std::filesystem::create_directories(directory);
    test_audio_files::create_wav_file(directory / "big1.wav", LARGE_WAV_BYTES);
    test_audio_files::create_wav_file(directory / "big2.wav", LARGE_WAV_BYTES);
    ASSERT_TRUE(m_sound_manager.initialize(test_audio_files::s_test_root_dir.string(), 4, 1));
    ASSERT_TRUE(m_sound_manager.load_scene("large"));

    // Test 1: a file that isn't in use makes room for the next one
    {
        for (const char *file : {"big1.wav", "big2.wav", "big1.wav"})
        {
            SCOPED_TRACE(file);
            ASSERT_TRUE(m_sound_manager.play_sound(file));
            ASSERT_TRUE(m_sound_manager.stop_all());
        }
    }

    // Test 2: a file in use is kept, and the new one is refused
    {
        auto playing = m_sound_manager.play_sound("big1.wav", 1.0f, 1.0f, true);
        ASSERT_TRUE(playing);

        auto refused = m_sound_manager.play_sound("big2.wav");
        ASSERT_FALSE(refused);
        EXPECT_EQ(refused.error().code, error_code::resource_exhausted);

        auto still_playing = m_sound_manager.is_sound_playing(*playing);
        ASSERT_TRUE(still_playing);
        EXPECT_TRUE(*still_playing);
    }

    // Test 3: a file whose upload failed is loaded again by the next play
    {
        ASSERT_TRUE(m_sound_manager.stop_all());
        ASSERT_TRUE(m_sound_manager.unload_scene("large"));
        {
            // The first file fails to upload
            fail_point_guard guard(fail_point::al_get_error, 1);
            ASSERT_TRUE(m_sound_manager.load_scene("large"));
        }

        EXPECT_TRUE(m_sound_manager.play_sound("big1.wav"));
        ASSERT_TRUE(m_sound_manager.stop_all());
        EXPECT_TRUE(m_sound_manager.play_sound("big2.wav"));
    }
}

//==============================================================================
//                                Reused Sources
//==============================================================================

TEST_F(SoundManagerTests, ReusedSource)
{
    // One source, so every play takes over the previous one
    ASSERT_TRUE(m_sound_manager.initialize(test_audio_files::s_test_root_dir.string(), 1, 32));

    // Test 1: a sound taking a sound's source drops the old handle
    {
        auto first = m_sound_manager.play_sound("beep.wav", 1.0f, 1.0f, true);
        ASSERT_TRUE(first);
        auto second = m_sound_manager.play_sound("click.wav", 1.0f, 1.0f, true);
        ASSERT_TRUE(second);

        auto playing = m_sound_manager.is_sound_playing(*first);
        ASSERT_FALSE(playing);
        EXPECT_EQ(playing.error().code, error_code::invalid_handle);

        auto stop = m_sound_manager.stop_sound(*first);
        ASSERT_FALSE(stop);
        EXPECT_EQ(stop.error().code, error_code::invalid_handle);

        auto still_playing = m_sound_manager.is_sound_playing(*second);
        ASSERT_TRUE(still_playing);
        EXPECT_TRUE(*still_playing);
        EXPECT_EQ(m_sound_manager.get_active_sounds_count(), 1);
    }

    // Test 2: music taking a sound's source drops the sound handle
    {
        ASSERT_TRUE(m_sound_manager.stop_all());
        auto sound = m_sound_manager.play_sound("beep.wav", 1.0f, 1.0f, true);
        ASSERT_TRUE(sound);
        ASSERT_TRUE(m_sound_manager.play_music("background.wav"));

        auto playing = m_sound_manager.is_sound_playing(*sound);
        ASSERT_FALSE(playing);
        EXPECT_EQ(playing.error().code, error_code::invalid_handle);
        EXPECT_EQ(m_sound_manager.get_active_sounds_count(), 0);
        EXPECT_EQ(m_sound_manager.get_active_music_count(), 1);
    }

    // Test 3: a source freed by unload_scene and taken again, with no update() in between
    {
        ASSERT_TRUE(m_sound_manager.stop_all());
        ASSERT_TRUE(m_sound_manager.load_scene("scene1"));
        auto first = m_sound_manager.play_sound("explosion.wav", 1.0f, 1.0f, true);
        ASSERT_TRUE(first);
        ASSERT_TRUE(m_sound_manager.unload_scene("scene1"));
        ASSERT_TRUE(m_sound_manager.play_sound("beep.wav", 1.0f, 1.0f, true));

        auto playing = m_sound_manager.is_sound_playing(*first);
        ASSERT_FALSE(playing);
        EXPECT_EQ(playing.error().code, error_code::invalid_handle);
    }

    // Test 4: the same file taken again after a reload still gets stopped by unload_scene
    {
        ASSERT_TRUE(m_sound_manager.stop_all());
        ASSERT_TRUE(m_sound_manager.load_scene("scene1"));
        ASSERT_TRUE(m_sound_manager.play_sound("explosion.wav", 1.0f, 1.0f, true));
        ASSERT_TRUE(m_sound_manager.unload_scene("scene1"));
        ASSERT_TRUE(m_sound_manager.load_scene("scene1"));
        ASSERT_TRUE(m_sound_manager.play_sound("explosion.wav", 1.0f, 1.0f, true));
        ASSERT_TRUE(m_sound_manager.unload_scene("scene1"));

        m_sound_manager.update();
        EXPECT_EQ(m_sound_manager.get_active_sounds_count(), 0);
    }

    // Test 5: two scenes with the same file name, the first one unloaded while it plays
    {
        ASSERT_TRUE(m_sound_manager.stop_all());
        for (const char *scene : {"scene_a", "scene_b"})
        {
            auto directory = test_audio_files::s_test_root_dir / scene / "sfx";
            std::filesystem::create_directories(directory);
            std::filesystem::copy_file(test_audio_files::s_general_dir / "beep.wav", directory / "shot.wav");
            ASSERT_TRUE(m_sound_manager.load_scene(scene));
        }

        ASSERT_TRUE(m_sound_manager.play_sound("shot.wav", 1.0f, 1.0f, true));
        ASSERT_TRUE(m_sound_manager.unload_scene("scene_a"));
        ASSERT_TRUE(m_sound_manager.play_sound("shot.wav", 1.0f, 1.0f, true));
        ASSERT_TRUE(m_sound_manager.unload_scene("scene_b"));

        m_sound_manager.update();
        EXPECT_EQ(m_sound_manager.get_active_sounds_count(), 0);
    }
}

TEST_F(SoundManagerTests, ReleaseByFile)
{
    initialize_sound_manager();

    // Test 1: stopping a sound releases the file it took, not the one its name points to now
    {
        auto first_dir = test_audio_files::s_test_root_dir / "scene_a" / "sfx";
        auto second_dir = test_audio_files::s_test_root_dir / "scene_b" / "sfx";
        std::filesystem::create_directories(first_dir);
        std::filesystem::create_directories(second_dir);
        std::filesystem::copy_file(test_audio_files::s_general_dir / "beep.wav", first_dir / "other.wav");
        std::filesystem::copy_file(test_audio_files::s_general_dir / "beep.wav", second_dir / "shot.wav");
        ASSERT_TRUE(m_sound_manager.load_scene("scene_a"));
        ASSERT_TRUE(m_sound_manager.load_scene("scene_b"));

        auto first = m_sound_manager.play_sound("shot.wav", 1.0f, 1.0f, true);
        ASSERT_TRUE(first);

        // scene_a was loaded first, so the name now points to its copy
        std::filesystem::copy_file(second_dir / "shot.wav", first_dir / "shot.wav");
        ASSERT_TRUE(m_sound_manager.play_sound("shot.wav", 1.0f, 1.0f, true));

        ASSERT_TRUE(m_sound_manager.stop_sound(*first));
        ASSERT_TRUE(m_sound_manager.unload_scene("scene_a"));

        m_sound_manager.update();
        EXPECT_EQ(m_sound_manager.get_active_sounds_count(), 0);
    }
}

//==============================================================================
//                          Multiple Sounds and Music
//==============================================================================

TEST_F(SoundManagerTests, MultipleSoundsAndMusic)
{
    initialize_sound_manager();

    std::vector<sound_handle> sound_handles;
    std::vector<music_handle> music_handles;

    for (int i = 0; i < 3; ++i)
    {
        auto sound_handle_ = m_sound_manager.play_sound("beep.wav");
        ASSERT_TRUE(sound_handle_);
        sound_handles.push_back(*sound_handle_);

        auto music_handle_ = m_sound_manager.play_music("background.wav");
        ASSERT_TRUE(music_handle_);
        music_handles.push_back(*music_handle_);
    }

    m_sound_manager.update();
    EXPECT_EQ(m_sound_manager.get_active_sounds_count(), 3);
    EXPECT_EQ(m_sound_manager.get_active_music_count(), 3);

    EXPECT_TRUE(m_sound_manager.pause_all_sounds());
    EXPECT_TRUE(m_sound_manager.pause_all_music());

    m_sound_manager.update();
    for (auto handle : sound_handles)
    {
        auto r = m_sound_manager.is_sound_paused(handle);
        ASSERT_TRUE(r);
        EXPECT_TRUE(*r);
    }
    for (auto handle : music_handles)
    {
        auto r = m_sound_manager.is_music_paused(handle);
        ASSERT_TRUE(r);
        EXPECT_TRUE(*r);
    }

    EXPECT_TRUE(m_sound_manager.stop_all());
    m_sound_manager.update();
    EXPECT_EQ(m_sound_manager.get_active_sounds_count(), 0);
    EXPECT_EQ(m_sound_manager.get_active_music_count(), 0);
}

//==============================================================================
//                           Playback Control Errors
//==============================================================================

TEST_F(SoundManagerTests, PlaybackControlErrors)
{
    initialize_sound_manager();

    // Test 1: stop_sound with an invalid handle
    {
        auto r = m_sound_manager.stop_sound(INVALID_SOUND_HANDLE);
        ASSERT_FALSE(r);
        EXPECT_EQ(r.error().code, error_code::invalid_handle);
    }

    // Test 2: resume_sound on a sound that is playing
    {
        auto handle = m_sound_manager.play_sound("beep.wav");
        ASSERT_TRUE(handle);

        auto r = m_sound_manager.resume_sound(*handle);
        ASSERT_FALSE(r);
        EXPECT_EQ(r.error().code, error_code::invalid_state);
    }

    // Test 3: is_sound_playing with an invalid handle
    {
        auto r = m_sound_manager.is_sound_playing(INVALID_SOUND_HANDLE);
        ASSERT_FALSE(r);
        EXPECT_EQ(r.error().code, error_code::invalid_handle);
    }

    // Test 4: is_sound_playing on a sound that was stopped and released
    {
        auto handle = m_sound_manager.play_sound("beep.wav");
        ASSERT_TRUE(handle);
        ASSERT_TRUE(m_sound_manager.stop_sound(*handle));

        auto r = m_sound_manager.is_sound_playing(*handle);
        ASSERT_FALSE(r);
        EXPECT_EQ(r.error().code, error_code::invalid_handle);
    }
}

//==============================================================================
//                                Invalid States
//==============================================================================

TEST_F(SoundManagerTests, InvalidStates)
{
    initialize_sound_manager();

    // Test 1: fading a paused sound
    {
        auto handle = m_sound_manager.play_sound("beep.wav", 1.0f, 1.0f, true);
        ASSERT_TRUE(handle);
        ASSERT_TRUE(m_sound_manager.pause_sound(*handle));

        auto to_volume = m_sound_manager.fade_to_volume_sound(*handle, 0.5f, 1.0f);
        ASSERT_FALSE(to_volume);
        EXPECT_EQ(to_volume.error().code, error_code::invalid_state);

        auto out = m_sound_manager.fade_out_sound(*handle, 1.0f);
        ASSERT_FALSE(out);
        EXPECT_EQ(out.error().code, error_code::invalid_state);

        ASSERT_TRUE(m_sound_manager.stop_sound(*handle));
    }

    // Test 2: resume_music on music that is playing
    {
        auto handle = m_sound_manager.play_music("background.wav");
        ASSERT_TRUE(handle);

        auto r = m_sound_manager.resume_music(*handle);
        ASSERT_FALSE(r);
        EXPECT_EQ(r.error().code, error_code::invalid_state);
    }

    // Test 3: resume_all_sounds skips a sound that isn't paused
    {
        auto handle = m_sound_manager.play_sound("beep.wav", 1.0f, 1.0f, true);
        ASSERT_TRUE(handle);

        EXPECT_TRUE(m_sound_manager.resume_all_sounds());

        auto playing = m_sound_manager.is_sound_playing(*handle);
        ASSERT_TRUE(playing);
        EXPECT_TRUE(*playing);
    }
}

//==============================================================================
//                                Pool Exhausted
//==============================================================================

TEST_F(SoundManagerTests, PoolExhausted)
{
    // One source, so a low priority sound can't take the critical one
    ASSERT_TRUE(m_sound_manager.initialize(test_audio_files::s_test_root_dir.string(), 1, 32));

    auto first = m_sound_manager.play_sound("beep.wav", 1.0f, 1.0f, true, sound_priority::critical);
    ASSERT_TRUE(first);

    auto second = m_sound_manager.play_sound("click.wav", 1.0f, 1.0f, true, sound_priority::low);
    ASSERT_FALSE(second);
    EXPECT_EQ(second.error().code, error_code::resource_exhausted);

    auto playing = m_sound_manager.is_sound_playing(*first);
    ASSERT_TRUE(playing);
    EXPECT_TRUE(*playing);
    EXPECT_EQ(m_sound_manager.get_active_sounds_count(), 1);
}

//==============================================================================
//                                Stale Sources
//==============================================================================

TEST_F(SoundManagerTests, StaleSources)
{
    initialize_sound_manager();

    // unload_scene frees the source but leaves the handle in the map until something reaps it
    auto stale_sound = [&]()
    {
        ASSERT_TRUE(m_sound_manager.load_scene("scene1"));
        ASSERT_TRUE(m_sound_manager.play_sound("explosion.wav", 1.0f, 1.0f, true));
        ASSERT_TRUE(m_sound_manager.unload_scene("scene1"));
        ASSERT_EQ(m_sound_manager.get_active_sounds_count(), 1);
    };
    auto stale_music = [&]()
    {
        ASSERT_TRUE(m_sound_manager.load_scene("scene1"));
        ASSERT_TRUE(m_sound_manager.play_music("battle.wav"));
        ASSERT_TRUE(m_sound_manager.unload_scene("scene1"));
        ASSERT_EQ(m_sound_manager.get_active_music_count(), 1);
    };

    // Test 1: a control call on a stale handle fails and drops it
    {
        ASSERT_TRUE(m_sound_manager.load_scene("scene1"));
        auto handle = m_sound_manager.play_sound("explosion.wav", 1.0f, 1.0f, true);
        ASSERT_TRUE(handle);
        ASSERT_TRUE(m_sound_manager.unload_scene("scene1"));

        auto r = m_sound_manager.is_sound_playing(*handle);
        ASSERT_FALSE(r);
        EXPECT_EQ(r.error().code, error_code::source_inactive);
        EXPECT_EQ(m_sound_manager.get_active_sounds_count(), 0);
    }

    // Test 2: a master sounds volume change drops a stale sound
    {
        stale_sound();
        m_sound_manager.set_master_sounds_volume(0.5f);
        EXPECT_EQ(m_sound_manager.get_active_sounds_count(), 0);
    }

    // Test 3: a master sounds pitch change drops a stale sound
    {
        stale_sound();
        m_sound_manager.set_master_sounds_pitch(0.5f);
        EXPECT_EQ(m_sound_manager.get_active_sounds_count(), 0);
    }

    // Test 4: a master music volume change drops a stale music
    {
        stale_music();
        m_sound_manager.set_master_music_volume(0.5f);
        EXPECT_EQ(m_sound_manager.get_active_music_count(), 0);
    }

    // Test 5: a master music pitch change drops a stale music
    {
        stale_music();
        m_sound_manager.set_master_music_pitch(0.5f);
        EXPECT_EQ(m_sound_manager.get_active_music_count(), 0);
    }

    // Test 6: a fade in progress on a stale sound is dropped by update()
    {
        ASSERT_TRUE(m_sound_manager.load_scene("scene1"));
        ASSERT_TRUE(m_sound_manager.fade_in_sound("explosion.wav", 5.0f, 1.0f, true));
        ASSERT_TRUE(m_sound_manager.unload_scene("scene1"));
        ASSERT_EQ(m_sound_manager.get_active_sounds_count(), 1);

        step_fade();
        EXPECT_EQ(m_sound_manager.get_active_sounds_count(), 0);
    }
}

//==============================================================================
//                              Control Failures
//==============================================================================

TEST_F(SoundManagerTests, ControlFailures)
{
    initialize_sound_manager();

    auto sound = m_sound_manager.play_sound("beep.wav", 1.0f, 1.0f, true);
    ASSERT_TRUE(sound);
    auto music = m_sound_manager.play_music("background.wav");
    ASSERT_TRUE(music);

    // Test 1: a failed volume or pitch write is an error
    {
        fail_point_guard guard(fail_point::al_get_error, 1);
        auto volume = m_sound_manager.set_sound_volume(*sound, 0.5f);
        ASSERT_FALSE(volume);
        EXPECT_EQ(volume.error().code, error_code::openal_error);
    }
    {
        fail_point_guard guard(fail_point::al_get_error, 1);
        auto pitch = m_sound_manager.set_sound_pitch(*sound, 0.5f);
        ASSERT_FALSE(pitch);
        EXPECT_EQ(pitch.error().code, error_code::openal_error);
    }

    // Test 2: a failed master change is logged and the master value is kept
    {
        fail_point_guard guard(fail_point::al_get_error, 1);
        m_sound_manager.set_master_sounds_volume(0.5f);
        EXPECT_NEAR(m_sound_manager.get_master_sounds_volume(), 0.5f, 1e-5f);
    }
    {
        fail_point_guard guard(fail_point::al_get_error, 1);
        m_sound_manager.set_master_music_volume(0.5f);
        EXPECT_NEAR(m_sound_manager.get_master_music_volume(), 0.5f, 1e-5f);
    }
    {
        fail_point_guard guard(fail_point::al_get_error, 1);
        m_sound_manager.set_master_sounds_pitch(0.5f);
        EXPECT_NEAR(m_sound_manager.get_master_sounds_pitch(), 0.5f, 1e-5f);
    }
    {
        fail_point_guard guard(fail_point::al_get_error, 1);
        m_sound_manager.set_master_music_pitch(0.5f);
        EXPECT_NEAR(m_sound_manager.get_master_music_pitch(), 0.5f, 1e-5f);
    }

    // Test 3: update_listener reports a failure at each call, a failed velocity or forward write keeps the old value
    {
        const vec3 position(1.0f, 2.0f, 3.0f);
        const vec3 velocity(4.0f, 5.0f, 6.0f);
        const vec3 forward(0.0f, 0.0f, -1.0f);

        for (int nth_call = 1; nth_call <= 3; ++nth_call)
        {
            fail_point_guard guard(fail_point::al_get_error, nth_call);
            auto r = m_sound_manager.update_listener(position, velocity, forward);
            ASSERT_FALSE(r);
            EXPECT_EQ(r.error().code, error_code::openal_error);
        }

        const vec3 kept_velocity = m_sound_manager.get_listener_velocity();
        {
            fail_point_guard guard(fail_point::al_get_error, 1);
            EXPECT_FALSE(m_sound_manager.set_listener_velocity(vec3(7.0f, 8.0f, 9.0f)));
        }
        {
            fail_point_guard guard(fail_point::al_get_error, 1);
            EXPECT_FALSE(m_sound_manager.set_listener_forward(forward));
        }
        expect_vec3_near(m_sound_manager.get_listener_velocity(), kept_velocity);
        expect_vec3_near(m_sound_manager.get_listener_forward(), vec3::zero());
    }

    // Test 4: a failed pause is logged and the bulk call still succeeds
    {
        // The first check is the state query, the second is the pause
        fail_point_guard guard(fail_point::al_get_error, 2);
        EXPECT_TRUE(m_sound_manager.pause_all_sounds());
    }
}

//==============================================================================
//                                Stop Failures
//==============================================================================

TEST_F(SoundManagerTests, StopFailures)
{
    initialize_sound_manager();

    // Test 1: a failed stop keeps the sound
    {
        auto handle = m_sound_manager.play_sound("beep.wav", 1.0f, 1.0f, true);
        ASSERT_TRUE(handle);

        // The first check is the state query, the second is the stop
        fail_point_guard guard(fail_point::al_get_error, 2);
        auto r = m_sound_manager.stop_sound(*handle);
        ASSERT_FALSE(r);
        EXPECT_EQ(r.error().code, error_code::openal_error);
        EXPECT_EQ(m_sound_manager.get_active_sounds_count(), 1);
    }

    // Test 2: a failed bulk stop keeps the sound and still succeeds
    {
        m_sound_manager.shutdown();
        initialize_sound_manager();
        ASSERT_TRUE(m_sound_manager.play_sound("beep.wav", 1.0f, 1.0f, true));

        fail_point_guard guard(fail_point::al_get_error, 2);
        EXPECT_TRUE(m_sound_manager.stop_all_sounds());
        EXPECT_EQ(m_sound_manager.get_active_sounds_count(), 1);
    }
}

//==============================================================================
//                                Play Failures
//==============================================================================

TEST_F(SoundManagerTests, PlayFailures)
{
    // One source, so a source that isn't given back makes the next play fail
    ASSERT_TRUE(m_sound_manager.initialize(test_audio_files::s_test_root_dir.string(), 1, 32));

    // Test 1: play_sound3d with each OpenAL check failing in turn
    {
        // The source is created on its first use, so use it once before arming
        ASSERT_TRUE(m_sound_manager.play_sound("beep.wav"));
        ASSERT_TRUE(m_sound_manager.stop_all_sounds());

        int failed_runs = count_failed_runs(12, [&](int nth_call)
        {
            std::expected<sound_handle, error> handle;
            {
                fail_point_guard guard(fail_point::al_get_error, nth_call);
                handle = m_sound_manager.play_sound3d("beep.wav", vec3(1.0f, 2.0f, 3.0f), vec3(0.1f, 0.2f, 0.3f));
            }

            EXPECT_EQ(m_sound_manager.get_active_sounds_count(), handle ? 1 : 0) << "nth_call " << nth_call;
            EXPECT_TRUE(m_sound_manager.stop_all_sounds());
            return handle.has_value();
        });

        EXPECT_EQ(failed_runs, 2);
        EXPECT_TRUE(m_sound_manager.play_sound("beep.wav"));
    }
}

//==============================================================================
//                                Fade Failures
//==============================================================================

TEST_F(SoundManagerTests, FadeFailures)
{
    initialize_sound_manager();

    // Test 1: a failed volume write during a fade is logged and the fade goes on
    {
        auto handle = m_sound_manager.fade_in_sound("beep.wav", 5.0f, 1.0f, true);
        ASSERT_TRUE(handle);

        {
            fail_point_guard guard(fail_point::al_get_error, 1);
            step_fade();
        }

        auto playing = m_sound_manager.is_sound_playing(*handle);
        ASSERT_TRUE(playing);
        EXPECT_TRUE(*playing);
        ASSERT_TRUE(m_sound_manager.stop_all());
    }

    // Test 2: a fade out that can't stop its sound still drops the handle
    {
        auto handle = m_sound_manager.play_sound("beep.wav", 1.0f, 1.0f, true);
        ASSERT_TRUE(handle);
        ASSERT_TRUE(m_sound_manager.fade_out_sound(*handle, 0.05f));
        std::this_thread::sleep_for(std::chrono::milliseconds(100));

        {
            // The checks are the volume write, the state query and the stop
            fail_point_guard guard(fail_point::al_get_error, 3);
            m_sound_manager.update();
        }

        EXPECT_EQ(m_sound_manager.get_active_sounds_count(), 0);
    }
}

//==============================================================================
//                              Initialize Errors
//==============================================================================

TEST_F(SoundManagerTests, InitializeErrors)
{
    // Test 1: root path is a file
    {
        sound_manager manager;
        auto r = manager.initialize((test_audio_files::s_test_sub_dir1 / "test1.wav").string());
        ASSERT_FALSE(r);
        EXPECT_EQ(r.error().code, error_code::directory_not_found);
        EXPECT_FALSE(manager.is_initialized());
    }

    // Test 2: the audio device doesn't open
    {
        sound_manager manager;
        {
            fail_point_guard guard(fail_point::alc_open_device, 1);
            auto r = manager.initialize(test_audio_files::s_test_root_dir.string());
            ASSERT_FALSE(r);
        }
        EXPECT_FALSE(manager.is_initialized());
        EXPECT_TRUE(manager.initialize(test_audio_files::s_test_root_dir.string()));
    }

    // Test 3: no general directory, and a file named general
    {
        sound_manager manager;
        EXPECT_TRUE(manager.initialize((test_audio_files::s_test_root_dir / "scene1").string()));
        EXPECT_TRUE(manager.is_initialized());
        manager.shutdown();

        auto root = test_audio_files::s_test_root_dir / "file_general";
        std::filesystem::create_directories(root);
        std::ofstream(root / "general").put('x');
        EXPECT_TRUE(manager.initialize(root.string()));
        EXPECT_TRUE(manager.is_initialized());
    }

    // Test 4: an empty general directory is loaded
    {
        sound_manager manager;
        auto root = test_audio_files::s_test_root_dir / "empty_general";
        std::filesystem::create_directories(root / "general");
        EXPECT_TRUE(manager.initialize(root.string()));
        EXPECT_TRUE(manager.is_scene_loaded("general"));
    }
}

//==============================================================================
//                                 Concurrency
//==============================================================================

TEST_F(SoundManagerTests, ConcurrentAccess)
{
    initialize_sound_manager();

    std::vector<std::future<void>> futures;
    std::atomic<int> success_count{0};

    for (int i = 0; i < 4; ++i)
    {
        futures.emplace_back(std::async(std::launch::async, [this, &success_count]()
        {
            for (int j = 0; j < 10; ++j)
            {
                auto handle = m_sound_manager.play_sound("beep.wav");
                if (handle)
                {
                    success_count++;
                    m_sound_manager.update();
                    static_cast<void>(m_sound_manager.stop_sound(*handle));
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
        }));
    }

    for (auto &future : futures)
    {
        future.wait();
    }

    EXPECT_GT(success_count.load(), 0);
}
