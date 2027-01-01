#include <soundcoe/core/error.hpp>
#include <soundcoe/core/types.hpp>
#include <soundcoe/playback/sound_manager.hpp>
#include <soundcoe/resources/audio_data.hpp>
#include <AL/al.h>
#include <core/fail_point.hpp>
#include <gtest/gtest.h>
#include <testcoe.hpp>
#include <utils/test_audio_files.hpp>
#include <utils/test_fail_points.hpp>
#include <utils/test_helpers.hpp>
#include <chrono>
#include <cstddef>
#include <expected>
#include <filesystem>
#include <initializer_list>
#include <optional>
#include <set>
#include <string>
#include <thread>
#include <vector>

using namespace soundcoe;
using namespace soundcoe::internal;

//==============================================================================
//             SoundManagerTests - SoundManager functionality tests
//==============================================================================

TESTCOE_DESCRIBE_SUITE(SoundManagerTests, "SoundManager high-level audio management tests");

class SoundManagerTests : public ::testing::Test
{
protected:
    sound_manager m_sound_manager;
    std::set<std::string> m_uploaded;
    std::size_t m_next_handle = 1;

    void SetUp() override { test_audio_files::create_test_files(); }

    void TearDown() override
    {
        m_sound_manager.shutdown();
        test_audio_files::cleanup();
    }

    void initialize_sound_manager(std::size_t max_sources = 8) { ASSERT_TRUE(m_sound_manager.initialize(max_sources)); }

    // Decodes and uploads the file on its first use. The file name works as the key.
    [[nodiscard]] std::expected<void, error> upload(const std::string &filename)
    {
        if (m_uploaded.contains(filename)) return {};

        const auto root = test_audio_files::s_test_root_dir;
        for (const char *directory : {"general/sfx", "general/music", "scene1/sfx", "scene1/music"})
        {
            const auto path = root / directory / filename;
            if (!std::filesystem::exists(path)) continue;

            auto data = audio_data::load_from_file(path.string());
            if (!data) return std::unexpected(data.error());
            if (auto r = m_sound_manager.upload_file(filename, *data); !r) return r;
            m_uploaded.insert(filename);
            return {};
        }
        return std::unexpected(error{error_code::file_not_found, filename});
    }

    void unload(const std::string &filename)
    {
        m_sound_manager.unload_file(filename);
        m_uploaded.erase(filename);
    }

    template <typename start_function>
    [[nodiscard]] std::expected<std::size_t, error> start(const std::string &filename, start_function start_audio)
    {
        if (auto r = upload(filename); !r) return std::unexpected(r.error());

        const std::size_t handle = m_next_handle++;
        if (auto r = start_audio(handle); !r) return std::unexpected(r.error());
        return handle;
    }

    [[nodiscard]] std::expected<std::size_t, error> play_sound(const std::string &filename,
                                                               float volume = 1.0f,
                                                               float pitch = 1.0f,
                                                               bool loop = false,
                                                               sound_priority priority = sound_priority::medium)
    {
        return start(filename, [&](std::size_t handle)
        { return m_sound_manager.play_sound(handle, filename, volume, pitch, loop, priority); });
    }

    [[nodiscard]] std::expected<std::size_t, error> play_sound3d(const std::string &filename,
                                                                 const vec3 &position,
                                                                 const vec3 &velocity = vec3::zero(),
                                                                 float volume = 1.0f,
                                                                 float pitch = 1.0f,
                                                                 bool loop = false)
    {
        return start(filename, [&](std::size_t handle)
        { return m_sound_manager.play_sound3d(handle, filename, position, velocity, volume, pitch, loop); });
    }

    [[nodiscard]] std::expected<std::size_t, error> play_music(const std::string &filename,
                                                               float volume = 1.0f,
                                                               float pitch = 1.0f,
                                                               bool loop = true)
    {
        return start(filename, [&](std::size_t handle)
        { return m_sound_manager.play_music(handle, filename, volume, pitch, loop); });
    }

    [[nodiscard]] std::expected<std::size_t, error> fade_in_sound(
        const std::string &filename, float duration, float volume = 1.0f, float pitch = 1.0f, bool loop = false)
    {
        return start(filename, [&](std::size_t handle)
        { return m_sound_manager.fade_in_sound(handle, filename, duration, volume, pitch, loop); });
    }

    [[nodiscard]] std::expected<std::size_t, error> fade_in_music(
        const std::string &filename, float duration, float volume = 1.0f, float pitch = 1.0f, bool loop = true)
    {
        return start(filename, [&](std::size_t handle)
        { return m_sound_manager.fade_in_music(handle, filename, duration, volume, pitch, loop); });
    }

    // Nothing when the handle is gone.
    std::optional<sound_state> sound_state_of(std::size_t handle)
    {
        auto states = m_sound_manager.snapshot().m_sounds;
        auto it = states.find(handle);
        return it == states.end() ? std::nullopt : std::optional(it->second);
    }

    std::optional<sound_state> music_state_of(std::size_t handle)
    {
        auto states = m_sound_manager.snapshot().m_music;
        auto it = states.find(handle);
        return it == states.end() ? std::nullopt : std::optional(it->second);
    }

    std::size_t get_active_sounds_count() { return m_sound_manager.snapshot().m_sounds.size(); }
    std::size_t get_active_music_count() { return m_sound_manager.snapshot().m_music.size(); }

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

    // The one source that is playing or paused.
    static ALuint active_source()
    {
        const auto active = sources_in_state({AL_PLAYING, AL_PAUSED});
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

    static bool source_relative()
    {
        ALint value = -1;
        alGetSourcei(active_source(), AL_SOURCE_RELATIVE, &value);
        return value == AL_TRUE;
    }

    static void expect_orientation(const vec3 &forward, const vec3 &up)
    {
        ALfloat orientation[6] = {};
        alGetListenerfv(AL_ORIENTATION, orientation);
        expect_vec3_near(vec3(orientation[0], orientation[1], orientation[2]), forward);
        expect_vec3_near(vec3(orientation[3], orientation[4], orientation[5]), up);
    }
};

//==============================================================================
//                                   Playing
//==============================================================================

TEST_F(SoundManagerTests, Playing)
{
    initialize_sound_manager();

    // Test 1: play a sound
    {
        auto handle = play_sound("beep.wav");
        ASSERT_TRUE(handle);

        m_sound_manager.update();
        EXPECT_EQ(sound_state_of(*handle), sound_state::playing);
        EXPECT_EQ(get_active_sounds_count(), 1);
    }

    // Test 2: play music
    {
        auto handle = play_music("background.wav");
        ASSERT_TRUE(handle);

        m_sound_manager.update();
        EXPECT_EQ(music_state_of(*handle), sound_state::playing);
        EXPECT_EQ(get_active_music_count(), 1);
    }

    // Test 3: play a 3D sound
    {
        vec3 position(1.0f, 2.0f, 3.0f);
        vec3 velocity(0.1f, 0.2f, 0.3f);

        auto handle = play_sound3d("beep.wav", position, velocity);
        ASSERT_TRUE(handle);

        m_sound_manager.update();
        EXPECT_EQ(sound_state_of(*handle), sound_state::playing);
    }
}

//==============================================================================
//                                Sound Controls
//==============================================================================

TEST_F(SoundManagerTests, SoundControls)
{
    initialize_sound_manager();

    // Test 1: pause, resume and stop
    {
        auto handle = play_sound("beep.wav");
        ASSERT_TRUE(handle);

        m_sound_manager.update();
        EXPECT_EQ(sound_state_of(*handle), sound_state::playing);

        EXPECT_TRUE(m_sound_manager.pause_sound(*handle));
        m_sound_manager.update();
        EXPECT_EQ(sound_state_of(*handle), sound_state::paused);

        EXPECT_TRUE(m_sound_manager.resume_sound(*handle));
        m_sound_manager.update();
        EXPECT_EQ(sound_state_of(*handle), sound_state::playing);

        EXPECT_TRUE(m_sound_manager.stop_sound(*handle));
        m_sound_manager.update();
        EXPECT_EQ(get_active_sounds_count(), 0);
    }

    // Test 2: volume, pitch, position and velocity
    {
        auto handle = play_sound("beep.wav", 0.5f, 1.2f);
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
//                                   Fade In
//==============================================================================

TEST_F(SoundManagerTests, FadeIn)
{
    initialize_sound_manager();

    // Test 1: fade in a sound
    {
        auto handle = fade_in_sound("beep.wav", 0.1f, 1.0f);
        ASSERT_TRUE(handle);

        m_sound_manager.update();
        EXPECT_EQ(sound_state_of(*handle), sound_state::playing);

        wait_for_fade(0.1f);
        EXPECT_EQ(sound_state_of(*handle), sound_state::playing);
    }

    // Test 2: fade in music
    {
        auto handle = fade_in_music("background.wav", 0.1f, 0.8f);
        ASSERT_TRUE(handle);

        m_sound_manager.update();
        EXPECT_EQ(music_state_of(*handle), sound_state::playing);

        wait_for_fade(0.1f);
        EXPECT_EQ(music_state_of(*handle), sound_state::playing);
    }

    // Test 3: fade sound and music to a volume
    {
        auto sound_handle_ = play_sound("beep.wav", 1.0f);
        ASSERT_TRUE(sound_handle_);

        auto music_handle_ = play_music("background.wav", 0.5f);
        ASSERT_TRUE(music_handle_);

        m_sound_manager.update();

        EXPECT_TRUE(m_sound_manager.fade_to_volume_sound(*sound_handle_, 0.3f, 0.1f));
        EXPECT_TRUE(m_sound_manager.fade_to_volume_music(*music_handle_, 0.8f, 0.1f));

        wait_for_fade(0.1f);

        EXPECT_EQ(sound_state_of(*sound_handle_), sound_state::playing);
        EXPECT_EQ(music_state_of(*music_handle_), sound_state::playing);
    }

    // Test 4: sound gain ramps up from silence and ends at the target
    {
        m_sound_manager.stop_all();
        ASSERT_TRUE(fade_in_sound("beep.wav", 5.0f, 0.8f, 1.0f, true));
        EXPECT_FLOAT_EQ(source_value(AL_GAIN), 0.0f);

        step_fade();
        EXPECT_GT(source_value(AL_GAIN), 0.0f);
        EXPECT_LT(source_value(AL_GAIN), 0.8f);

        m_sound_manager.stop_all();
        ASSERT_TRUE(fade_in_sound("beep.wav", 0.1f, 0.8f, 1.0f, true));
        wait_for_fade(0.1f);
        EXPECT_FLOAT_EQ(source_value(AL_GAIN), 0.8f);
    }

    // Test 5: music gain ramps up from silence and ends at the target
    {
        m_sound_manager.stop_all();
        ASSERT_TRUE(fade_in_music("background.wav", 5.0f, 0.8f));
        EXPECT_FLOAT_EQ(source_value(AL_GAIN), 0.0f);

        step_fade();
        EXPECT_GT(source_value(AL_GAIN), 0.0f);
        EXPECT_LT(source_value(AL_GAIN), 0.8f);

        m_sound_manager.stop_all();
        ASSERT_TRUE(fade_in_music("background.wav", 0.1f, 0.8f));
        wait_for_fade(0.1f);
        EXPECT_FLOAT_EQ(source_value(AL_GAIN), 0.8f);
    }

    // Test 6: fade_to_volume_sound moves the gain between the two values
    {
        m_sound_manager.stop_all();
        auto handle = play_sound("beep.wav", 1.0f, 1.0f, true);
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
        m_sound_manager.stop_all();
        auto handle = play_music("background.wav", 0.2f);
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

        auto sound = play_sound("beep.wav", 1.0f, 1.0f, true);
        ASSERT_TRUE(sound);
        EXPECT_TRUE(m_sound_manager.update());
        ASSERT_TRUE(m_sound_manager.pause_sound(*sound));
        EXPECT_FALSE(m_sound_manager.update());
        m_sound_manager.stop_all();

        auto music = fade_in_music("background.wav", 5.0f);
        ASSERT_TRUE(music);
        ASSERT_TRUE(m_sound_manager.pause_music(*music));
        EXPECT_FALSE(m_sound_manager.update());
        ASSERT_TRUE(m_sound_manager.resume_music(*music));
        EXPECT_TRUE(m_sound_manager.update());
        m_sound_manager.stop_all();
        EXPECT_FALSE(m_sound_manager.update());
    }

    // Test 2: a fade started after a long time without update() starts from the beginning
    {
        m_sound_manager.update();
        std::this_thread::sleep_for(std::chrono::milliseconds(300));

        constexpr float DURATION = 5.0f;
        const auto start = std::chrono::steady_clock::now();
        ASSERT_TRUE(fade_in_sound("beep.wav", DURATION, 1.0f, 1.0f, true));
        m_sound_manager.update();
        const std::chrono::duration<float> elapsed = std::chrono::steady_clock::now() - start;

        // The gain can't be ahead of the time since the call. Counting the 300 ms before it would be 0.06 ahead.
        EXPECT_LE(source_value(AL_GAIN), elapsed.count() / DURATION + 1e-3f);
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
        auto handle = play_sound("beep.wav");
        ASSERT_TRUE(handle);

        m_sound_manager.update();
        EXPECT_EQ(sound_state_of(*handle), sound_state::playing);

        EXPECT_TRUE(m_sound_manager.fade_out_sound(*handle, 0.1f));
        wait_for_fade(1.0f);

        EXPECT_EQ(get_active_sounds_count(), 0);
    }

    // Test 2: fade out music
    {
        auto handle = play_music("background.wav");
        ASSERT_TRUE(handle);

        m_sound_manager.update();
        EXPECT_EQ(music_state_of(*handle), sound_state::playing);

        EXPECT_TRUE(m_sound_manager.fade_out_music(*handle, 0.1f));
        wait_for_fade(1.0f);

        EXPECT_EQ(get_active_music_count(), 0);
    }

    // Test 3: sound gain falls, then the handle is gone
    {
        auto handle = play_sound("beep.wav", 1.0f, 1.0f, true);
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
        EXPECT_FALSE(sound_state_of(*handle));
    }

    // Test 4: music gain falls, then the handle is gone
    {
        auto handle = play_music("background.wav");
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
        EXPECT_FALSE(music_state_of(*handle));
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

        ASSERT_TRUE(play_sound("beep.wav", 0.5f, 1.5f, true));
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
        m_sound_manager.stop_all();
        m_sound_manager.set_master_volume(0.8f);
        m_sound_manager.set_master_music_volume(0.5f);
        m_sound_manager.set_master_pitch(1.2f);
        m_sound_manager.set_master_music_pitch(0.9f);

        ASSERT_TRUE(play_music("background.wav", 0.5f, 1.5f));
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
        ASSERT_TRUE(play_sound("beep.wav", 0.5f, 1.0f, true));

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
        m_sound_manager.stop_all();
        m_sound_manager.set_master_music_volume(0.5f);
        ASSERT_TRUE(play_music("background.wav", 0.5f));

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
        ASSERT_TRUE(play_sound("beep.wav", 0.5f, 1.0f, true));
        EXPECT_FLOAT_EQ(source_value(AL_GAIN), 0.0f);
        m_sound_manager.unmute_all_sounds();
        EXPECT_FLOAT_EQ(source_value(AL_GAIN), unmuted);

        m_sound_manager.stop_all();
        m_sound_manager.mute_all();
        ASSERT_TRUE(play_sound("beep.wav", 0.5f, 1.0f, true));
        EXPECT_FLOAT_EQ(source_value(AL_GAIN), 0.0f);
        m_sound_manager.unmute_all();
        EXPECT_FLOAT_EQ(source_value(AL_GAIN), unmuted);
    }

    // Test 2: a 3D sound played while muted is silent
    {
        m_sound_manager.stop_all();
        m_sound_manager.mute_all_sounds();
        ASSERT_TRUE(play_sound3d("beep.wav", vec3(1.0f, 2.0f, 3.0f), vec3::zero(), 0.5f, 1.0f, true));
        EXPECT_FLOAT_EQ(source_value(AL_GAIN), 0.0f);
        m_sound_manager.unmute_all_sounds();
        EXPECT_FLOAT_EQ(source_value(AL_GAIN), unmuted);
    }

    // Test 3: music played while muted is silent, unmute restores it
    {
        m_sound_manager.stop_all();
        m_sound_manager.mute_all_music();
        ASSERT_TRUE(play_music("background.wav", 0.5f, 1.0f, true));
        EXPECT_FLOAT_EQ(source_value(AL_GAIN), 0.0f);
        m_sound_manager.unmute_all_music();
        EXPECT_FLOAT_EQ(source_value(AL_GAIN), unmuted);

        m_sound_manager.stop_all();
        m_sound_manager.mute_all();
        ASSERT_TRUE(play_music("background.wav", 0.5f, 1.0f, true));
        EXPECT_FLOAT_EQ(source_value(AL_GAIN), 0.0f);
        m_sound_manager.unmute_all();
        EXPECT_FLOAT_EQ(source_value(AL_GAIN), unmuted);
    }

    // Test 4: each mute only silences its own category
    {
        m_sound_manager.stop_all();
        m_sound_manager.mute_all_sounds();
        ASSERT_TRUE(play_music("background.wav", 0.5f, 1.0f, true));
        EXPECT_FLOAT_EQ(source_value(AL_GAIN), unmuted);
        m_sound_manager.unmute_all_sounds();

        m_sound_manager.stop_all();
        m_sound_manager.mute_all_music();
        ASSERT_TRUE(play_sound("beep.wav", 0.5f, 1.0f, true));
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
        ASSERT_TRUE(fade_in_sound("beep.wav", 0.2f, 0.7f, 1.0f, true));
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
        m_sound_manager.stop_all();
        m_sound_manager.mute_all_music();
        ASSERT_TRUE(fade_in_music("background.wav", 5.0f, 0.7f, 1.0f, true));
        step_fade();
        EXPECT_FLOAT_EQ(source_value(AL_GAIN), 0.0f);
        step_fade();
        EXPECT_FLOAT_EQ(source_value(AL_GAIN), 0.0f);
        m_sound_manager.unmute_all_music();
    }

    // Test 3: mute during a running fade, the next update keeps it silent, unmute gives the current fade level
    {
        m_sound_manager.stop_all();
        ASSERT_TRUE(fade_in_sound("beep.wav", 5.0f, 0.7f, 1.0f, true));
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
        m_sound_manager.stop_all();
        auto handle = play_sound("beep.wav", 1.0f, 1.0f, true);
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
        m_sound_manager.stop_all();
        auto handle = play_sound("beep.wav", 1.0f, 1.0f, true);
        ASSERT_TRUE(handle);
        ALuint source = active_source();
        ASSERT_TRUE(m_sound_manager.fade_out_sound(*handle, 0.1f));
        m_sound_manager.mute_all_sounds();
        wait_for_fade(0.1f);

        EXPECT_EQ(get_active_sounds_count(), 0);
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
        auto handle = play_sound("beep.wav", 1.0f, 1.0f, true);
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
        m_sound_manager.stop_all();
        auto handle = play_music("background.wav", 1.0f, 1.0f, true);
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
        m_sound_manager.stop_all();
        auto handle = play_sound("beep.wav", 1.0f, 1.0f, true);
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
        m_sound_manager.stop_all();
        auto handle = play_music("background.wav", 1.0f, 1.0f, true);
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
        m_sound_manager.stop_all();
        auto sound = play_sound("beep.wav", 0.2f, 1.0f, true);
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
        m_sound_manager.stop_all();
        auto sound = play_sound("beep.wav", 0.2f, 1.0f, true);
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
}

//==============================================================================
//                            Setters During Fades
//==============================================================================

TEST_F(SoundManagerTests, SetterDuringFades)
{
    initialize_sound_manager();

    // Test 1: a volume set during a fade in cancels it
    {
        auto handle = fade_in_sound("beep.wav", 5.0f, 1.0f, 1.0f, true);
        ASSERT_TRUE(handle);
        step_fade();
        ASSERT_TRUE(m_sound_manager.set_sound_volume(*handle, 0.6f));
        EXPECT_FLOAT_EQ(source_value(AL_GAIN), 0.6f);
        step_fade();
        EXPECT_FLOAT_EQ(source_value(AL_GAIN), 0.6f);
    }

    // Test 2: a volume set during a fade to a volume cancels it
    {
        m_sound_manager.stop_all();
        auto handle = play_sound("beep.wav", 1.0f, 1.0f, true);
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
        m_sound_manager.stop_all();
        auto handle = play_sound("beep.wav", 1.0f, 1.0f, true);
        ASSERT_TRUE(handle);
        ASSERT_TRUE(m_sound_manager.fade_out_sound(*handle, 1.0f));
        step_fade();
        ASSERT_TRUE(m_sound_manager.set_sound_volume(*handle, 0.6f));
        step_fade();
        EXPECT_EQ(get_active_sounds_count(), 1);
        EXPECT_LT(source_value(AL_GAIN), 1.0f);

        wait_for_fade(1.0f);
        EXPECT_EQ(get_active_sounds_count(), 0);
    }

    // Test 4: a pitch set during a fade changes the pitch only, the fade finishes unchanged
    {
        m_sound_manager.stop_all();
        auto handle = play_sound("beep.wav", 1.0f, 1.0f, true);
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
//                                  Fade Start
//==============================================================================

TEST_F(SoundManagerTests, FadeStartsFromCurrentVolume)
{
    initialize_sound_manager();

    // Test 1: a fade out partway into a fade in doesn't jump up to the fade in's target
    {
        auto handle = fade_in_sound("beep.wav", 5.0f, 1.0f, 1.0f, true);
        ASSERT_TRUE(handle);
        step_fade();
        const float gain = source_value(AL_GAIN);

        ASSERT_TRUE(m_sound_manager.fade_out_sound(*handle, 5.0f));
        step_fade();
        EXPECT_LE(source_value(AL_GAIN), gain);
    }
}

//==============================================================================
//                                 Paused Fades
//==============================================================================

TEST_F(SoundManagerTests, PausedFades)
{
    initialize_sound_manager();

    // Test 1: a paused fade keeps its gain through time, mute and unmute, and resume finishes it
    {
        auto handle = fade_in_sound("beep.wav", 0.5f, 0.8f, 1.0f, true);
        ASSERT_TRUE(handle);
        step_fade();
        ASSERT_TRUE(m_sound_manager.pause_sound(*handle));
        m_sound_manager.update();
        const float gain = source_value(AL_GAIN);

        wait_for_fade(0.5f);
        EXPECT_FLOAT_EQ(source_value(AL_GAIN), gain);
        EXPECT_EQ(sound_state_of(*handle), sound_state::paused);

        m_sound_manager.mute_all_sounds();
        m_sound_manager.unmute_all_sounds();
        EXPECT_FLOAT_EQ(source_value(AL_GAIN), gain);

        ASSERT_TRUE(m_sound_manager.resume_sound(*handle));
        m_sound_manager.update();
        EXPECT_LT(source_value(AL_GAIN), 0.8f);

        wait_for_fade(0.5f);
        EXPECT_FLOAT_EQ(source_value(AL_GAIN), 0.8f);
    }

    // Test 2: a paused fade out doesn't stop the music until it's resumed
    {
        m_sound_manager.stop_all();
        auto handle = play_music("background.wav");
        ASSERT_TRUE(handle);
        ASSERT_TRUE(m_sound_manager.fade_out_music(*handle, 0.3f));
        step_fade();

        m_sound_manager.pause_all();
        wait_for_fade(0.3f);
        EXPECT_EQ(music_state_of(*handle), sound_state::paused);

        m_sound_manager.resume_all();
        wait_for_fade(0.3f);
        EXPECT_FALSE(music_state_of(*handle));
    }

#ifndef __EMSCRIPTEN__
    // Web sees that a sound ended only when the page is idle, which never happens during a test
    // Test 3: pause_all after a sound ended during its fade out still removes the handle
    {
        test_audio_files::create_wav_file(test_audio_files::s_general_dir / "short.wav", 4410);
        auto handle = play_sound("short.wav");
        ASSERT_TRUE(handle);
        ASSERT_TRUE(m_sound_manager.fade_out_sound(*handle, 1.0f));
        ASSERT_TRUE(wait_until([&]() { return sound_state_of(*handle) == sound_state::stopped; }));

        m_sound_manager.pause_all();
        wait_for_fade(1.0f);
        EXPECT_FALSE(sound_state_of(*handle));
    }
#endif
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
        auto handle = play_sound3d("beep.wav", position, velocity, 1.0f, 1.0f, true);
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

    // Test 2: a 2D sound stays on the listener until it gets a position
    {
        m_sound_manager.stop_all();
        auto handle = play_sound("beep.wav", 1.0f, 1.0f, true);
        ASSERT_TRUE(handle);
        EXPECT_TRUE(source_relative());

        ASSERT_TRUE(m_sound_manager.set_listener_position(vec3(10.0f, 0.0f, 0.0f)));
        ASSERT_TRUE(m_sound_manager.set_sound_velocity(*handle, vec3(1.0f, 0.0f, 0.0f)));
        EXPECT_TRUE(source_relative());
        expect_vec3_near(source_vector(AL_POSITION), vec3::zero());

        ASSERT_TRUE(m_sound_manager.set_sound_position(*handle, vec3(1.0f, 2.0f, 3.0f)));
        EXPECT_FALSE(source_relative());
    }
}

//==============================================================================
//                              Listener Defaults
//==============================================================================

TEST_F(SoundManagerTests, ListenerDefaults)
{
    const vec3 default_forward(0.0f, 0.0f, -1.0f);
    const vec3 custom(1.0f, 0.0f, 0.0f);

    // Test 1: setting only forward keeps the default up
    {
        initialize_sound_manager();
        ASSERT_TRUE(m_sound_manager.set_listener_forward(custom));
        expect_orientation(custom, vec3::up());
    }

    // Test 2: setting only up keeps the default forward, also after shutdown()
    {
        m_sound_manager.shutdown();
        initialize_sound_manager();
        ASSERT_TRUE(m_sound_manager.set_listener_up(custom));
        expect_orientation(default_forward, custom);
    }

    // Test 3: the up set before shutdown() is gone too
    {
        m_sound_manager.shutdown();
        initialize_sound_manager();
        ASSERT_TRUE(m_sound_manager.set_listener_forward(custom));
        expect_orientation(custom, vec3::up());
    }
}

//==============================================================================
//                                Reused Sources
//==============================================================================

TEST_F(SoundManagerTests, ReusedSource)
{
    // One source, so every play takes over the previous one
    initialize_sound_manager(1);

    // Test 1: a sound taking a sound's source drops the old handle
    {
        auto first = play_sound("beep.wav", 1.0f, 1.0f, true);
        ASSERT_TRUE(first);
        auto second = play_sound("click.wav", 1.0f, 1.0f, true);
        ASSERT_TRUE(second);

        EXPECT_FALSE(sound_state_of(*first));

        auto stop = m_sound_manager.stop_sound(*first);
        ASSERT_FALSE(stop);
        EXPECT_EQ(stop.error().code, error_code::invalid_handle);

        EXPECT_EQ(sound_state_of(*second), sound_state::playing);
        EXPECT_EQ(get_active_sounds_count(), 1);
    }

    // Test 2: music taking a sound's source drops the sound handle
    {
        m_sound_manager.stop_all();
        auto sound = play_sound("beep.wav", 1.0f, 1.0f, true);
        ASSERT_TRUE(sound);
        ASSERT_TRUE(play_music("background.wav"));

        EXPECT_FALSE(sound_state_of(*sound));
        EXPECT_EQ(get_active_sounds_count(), 0);
        EXPECT_EQ(get_active_music_count(), 1);
    }

    // Test 3: a source freed by unload_file and taken again, with no update() in between
    {
        m_sound_manager.stop_all();
        auto first = play_sound("explosion.wav", 1.0f, 1.0f, true);
        ASSERT_TRUE(first);
        unload("explosion.wav");
        auto second = play_sound("beep.wav", 1.0f, 1.0f, true);
        ASSERT_TRUE(second);

        EXPECT_FALSE(sound_state_of(*first));
        EXPECT_EQ(sound_state_of(*second), sound_state::playing);
    }

    // Test 4: the same file taken again after a reload still gets stopped by unload_file
    {
        m_sound_manager.stop_all();
        for (int i = 0; i < 2; ++i)
        {
            ASSERT_TRUE(play_sound("explosion.wav", 1.0f, 1.0f, true));
            unload("explosion.wav");
        }
        EXPECT_EQ(get_active_sounds_count(), 0);
    }

    // Test 5: a reused source doesn't keep the position and velocity of the sound before
    {
        m_sound_manager.stop_all();
        const vec3 position(1.0f, 2.0f, 3.0f);
        const vec3 velocity(0.1f, 0.2f, 0.3f);
        ASSERT_TRUE(play_sound3d("beep.wav", position, velocity, 1.0f, 1.0f, true));
        EXPECT_FALSE(source_relative());

        ASSERT_TRUE(play_sound("beep.wav", 1.0f, 1.0f, true));
        expect_vec3_near(source_vector(AL_POSITION), vec3::zero());
        expect_vec3_near(source_vector(AL_VELOCITY), vec3::zero());
        EXPECT_TRUE(source_relative());

        ASSERT_TRUE(play_sound3d("beep.wav", position, velocity, 1.0f, 1.0f, true));
        EXPECT_FALSE(source_relative());
    }
}

//==============================================================================
//                          Multiple Sounds and Music
//==============================================================================

TEST_F(SoundManagerTests, MultipleSoundsAndMusic)
{
    initialize_sound_manager();

    std::vector<std::size_t> sound_handles;
    std::vector<std::size_t> music_handles;

    for (int i = 0; i < 3; ++i)
    {
        auto sound_handle_ = play_sound("beep.wav");
        ASSERT_TRUE(sound_handle_);
        sound_handles.push_back(*sound_handle_);

        auto music_handle_ = play_music("background.wav");
        ASSERT_TRUE(music_handle_);
        music_handles.push_back(*music_handle_);
    }

    m_sound_manager.update();
    EXPECT_EQ(get_active_sounds_count(), 3);
    EXPECT_EQ(get_active_music_count(), 3);

    m_sound_manager.pause_all_sounds();
    m_sound_manager.pause_all_music();

    m_sound_manager.update();
    for (auto handle : sound_handles)
    {
        EXPECT_EQ(sound_state_of(handle), sound_state::paused);
    }
    for (auto handle : music_handles)
    {
        EXPECT_EQ(music_state_of(handle), sound_state::paused);
    }

    m_sound_manager.stop_all();
    m_sound_manager.update();
    EXPECT_EQ(get_active_sounds_count(), 0);
    EXPECT_EQ(get_active_music_count(), 0);
}

//==============================================================================
//                           Playback Control Errors
//==============================================================================

TEST_F(SoundManagerTests, PlaybackControlErrors)
{
    initialize_sound_manager();

    // Test 1: an unknown handle
    {
        auto stop = m_sound_manager.stop_sound(0);
        ASSERT_FALSE(stop);
        EXPECT_EQ(stop.error().code, error_code::invalid_handle);

        auto pitch = m_sound_manager.set_music_pitch(999, 1.2f);
        ASSERT_FALSE(pitch);
        EXPECT_EQ(pitch.error().code, error_code::invalid_handle);
    }

    // Test 2: resume_sound on a sound that is playing
    {
        auto handle = play_sound("beep.wav");
        ASSERT_TRUE(handle);

        auto r = m_sound_manager.resume_sound(*handle);
        ASSERT_FALSE(r);
        EXPECT_EQ(r.error().code, error_code::invalid_state);
    }

    // Test 3: playing a file that was never uploaded
    {
        auto r = m_sound_manager.play_sound(500, "never_uploaded");
        ASSERT_FALSE(r);
        EXPECT_EQ(r.error().code, error_code::file_not_found);
        EXPECT_FALSE(sound_state_of(500));

        auto fade = m_sound_manager.fade_in_music(500, "never_uploaded", 1.0f);
        ASSERT_FALSE(fade);
        EXPECT_FALSE(music_state_of(500));
    }

#ifndef __EMSCRIPTEN__
    // Web sees that a sound ended only when the page is idle, which never happens during a test
    // Test 4: pause and resume on a sound that ended don't start it again
    {
        test_audio_files::create_wav_file(test_audio_files::s_general_dir / "short.wav", 4410);
        auto handle = play_sound("short.wav");
        ASSERT_TRUE(handle);
        ASSERT_TRUE(wait_until([&]() { return sound_state_of(*handle) == sound_state::stopped; }));

        EXPECT_TRUE(m_sound_manager.pause_sound(*handle));
        auto r = m_sound_manager.resume_sound(*handle);
        ASSERT_FALSE(r);
        EXPECT_EQ(r.error().code, error_code::invalid_state);
        EXPECT_EQ(sound_state_of(*handle), sound_state::stopped);
    }
#endif
}

//==============================================================================
//                                Invalid States
//==============================================================================

TEST_F(SoundManagerTests, InvalidStates)
{
    initialize_sound_manager();

    // Test 1: fading a paused sound
    {
        auto handle = play_sound("beep.wav", 1.0f, 1.0f, true);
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
        auto handle = play_music("background.wav");
        ASSERT_TRUE(handle);

        auto r = m_sound_manager.resume_music(*handle);
        ASSERT_FALSE(r);
        EXPECT_EQ(r.error().code, error_code::invalid_state);
    }

    // Test 3: resume_all_sounds skips a sound that isn't paused
    {
        auto handle = play_sound("beep.wav", 1.0f, 1.0f, true);
        ASSERT_TRUE(handle);

        m_sound_manager.resume_all_sounds();

        EXPECT_EQ(sound_state_of(*handle), sound_state::playing);
    }
}

//==============================================================================
//                                Pool Exhausted
//==============================================================================

TEST_F(SoundManagerTests, PoolExhausted)
{
    // One source, so a low priority sound can't take the critical one
    initialize_sound_manager(1);

    auto first = play_sound("beep.wav", 1.0f, 1.0f, true, sound_priority::critical);
    ASSERT_TRUE(first);

    auto second = play_sound("click.wav", 1.0f, 1.0f, true, sound_priority::low);
    ASSERT_FALSE(second);
    EXPECT_EQ(second.error().code, error_code::resource_exhausted);

    EXPECT_EQ(sound_state_of(*first), sound_state::playing);
    EXPECT_EQ(get_active_sounds_count(), 1);
}

//==============================================================================
//                                Unload File
//==============================================================================

TEST_F(SoundManagerTests, UnloadFile)
{
    initialize_sound_manager();

    // Test 1: the handles of the unloaded file are dropped at once, also one that is fading
    {
        auto sound = play_sound("explosion.wav", 1.0f, 1.0f, true);
        auto fading = fade_in_sound("explosion.wav", 5.0f, 1.0f, 1.0f, true);
        auto music = play_music("battle.wav");
        ASSERT_TRUE(sound);
        ASSERT_TRUE(fading);
        ASSERT_TRUE(music);

        unload("explosion.wav");
        EXPECT_EQ(m_sound_manager.pause_sound(*sound).error().code, error_code::invalid_handle);
        EXPECT_EQ(m_sound_manager.pause_sound(*fading).error().code, error_code::invalid_handle);
        EXPECT_EQ(get_active_sounds_count(), 0);
        EXPECT_EQ(music_state_of(*music), sound_state::playing);

        unload("battle.wav");
        EXPECT_EQ(m_sound_manager.pause_music(*music).error().code, error_code::invalid_handle);
    }

    // Test 2: other files keep playing, and the freed source can be used again
    {
        auto kept = play_sound("beep.wav", 1.0f, 1.0f, true);
        auto unloaded = play_sound("explosion.wav", 1.0f, 1.0f, true);
        ASSERT_TRUE(kept);
        ASSERT_TRUE(unloaded);

        unload("explosion.wav");
        auto next = play_sound("explosion.wav", 1.0f, 1.0f, true);
        ASSERT_TRUE(next);
        m_sound_manager.update();
        EXPECT_EQ(sound_state_of(*kept), sound_state::playing);
        EXPECT_EQ(sound_state_of(*next), sound_state::playing);
        EXPECT_EQ(get_active_sounds_count(), 2);
    }
}

//==============================================================================
//                             Initialize Failures
//==============================================================================

TEST_F(SoundManagerTests, InitializeFailures)
{
    // Test 1: a failed listener gain write fails initialize, and the next one works
    {
        {
            fail_point_guard guard("Set Listener Gain", 1);
            arm_fail_point("Close Device", 1);
            auto r = m_sound_manager.initialize();
            ASSERT_FALSE(r);
            EXPECT_EQ(r.error().code, error_code::openal_error);
            EXPECT_FALSE(is_armed("Close Device"));
        }

        initialize_sound_manager();
        EXPECT_TRUE(play_sound("beep.wav"));
    }
}

//==============================================================================
//                              Control Failures
//==============================================================================

TEST_F(SoundManagerTests, ControlFailures)
{
    initialize_sound_manager();

    auto sound = play_sound("beep.wav", 1.0f, 1.0f, true);
    ASSERT_TRUE(sound);
    auto music = play_music("background.wav");
    ASSERT_TRUE(music);

    // Test 1: a failed volume or pitch write is an error
    {
        fail_point_guard guard("Set Volume", 1);
        auto volume = m_sound_manager.set_sound_volume(*sound, 0.5f);
        ASSERT_FALSE(volume);
        EXPECT_EQ(volume.error().code, error_code::openal_error);
    }
    {
        fail_point_guard guard("Set Pitch", 1);
        auto pitch = m_sound_manager.set_sound_pitch(*sound, 0.5f);
        ASSERT_FALSE(pitch);
        EXPECT_EQ(pitch.error().code, error_code::openal_error);
    }

    // Test 2: a failed listener write is an error, a failed forward write keeps the old value
    {
        const vec3 position(1.0f, 2.0f, 3.0f);
        const vec3 velocity(4.0f, 5.0f, 6.0f);
        const vec3 forward(0.0f, 0.0f, -1.0f);

        for (const char *point :
             {"Set Listener Position", "Set Listener Velocity", "Set Listener Forward and Up Vectors"})
        {
            SCOPED_TRACE(point);
            fail_point_guard guard(point, 1);
            auto r = m_sound_manager.update_listener(position, velocity, forward);
            ASSERT_FALSE(r);
            EXPECT_EQ(r.error().code, error_code::openal_error);
        }

        ASSERT_TRUE(m_sound_manager.update_listener(position, velocity, forward));
        {
            fail_point_guard guard("Set Listener Forward and Up Vectors", 1);
            EXPECT_FALSE(m_sound_manager.set_listener_forward(vec3(1.0f, 0.0f, 0.0f)));
        }
        // set_listener_up() sends the stored forward again
        ASSERT_TRUE(m_sound_manager.set_listener_up(vec3::up()));
        ALfloat orientation[6] = {};
        alGetListenerfv(AL_ORIENTATION, orientation);
        expect_vec3_near(vec3(orientation[0], orientation[1], orientation[2]), forward);
    }

    // Test 3: a failed master change is logged and the master value is kept, so the next mute change applies it
    {
        m_sound_manager.stop_all_music();
        {
            fail_point_guard guard("Set Volume", 1);
            m_sound_manager.set_master_sounds_volume(0.5f);
        }
        m_sound_manager.unmute_all_sounds();
        EXPECT_FLOAT_EQ(source_value(AL_GAIN), 0.5f);
        {
            fail_point_guard guard("Set Pitch", 1);
            m_sound_manager.set_master_sounds_pitch(0.5f);
        }
        m_sound_manager.set_master_pitch(1.0f);
        EXPECT_FLOAT_EQ(source_value(AL_PITCH), 0.5f);

        m_sound_manager.stop_all();
        ASSERT_TRUE(play_music("background.wav"));
        {
            fail_point_guard guard("Set Volume", 1);
            m_sound_manager.set_master_music_volume(0.5f);
        }
        m_sound_manager.unmute_all_music();
        EXPECT_FLOAT_EQ(source_value(AL_GAIN), 0.5f);
        {
            fail_point_guard guard("Set Pitch", 1);
            m_sound_manager.set_master_music_pitch(0.5f);
        }
        m_sound_manager.set_master_pitch(1.0f);
        EXPECT_FLOAT_EQ(source_value(AL_PITCH), 0.5f);
        m_sound_manager.stop_all();
        ASSERT_TRUE(play_sound("beep.wav", 1.0f, 1.0f, true));
    }

    // Test 4: a failed bulk pause keeps the sound
    {
        fail_point_guard guard("Pause Source", 1);
        m_sound_manager.pause_all_sounds();
        EXPECT_EQ(get_active_sounds_count(), 1);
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
        auto handle = play_sound("beep.wav", 1.0f, 1.0f, true);
        ASSERT_TRUE(handle);

        fail_point_guard guard("Stop Source", 1);
        auto r = m_sound_manager.stop_sound(*handle);
        ASSERT_FALSE(r);
        EXPECT_EQ(r.error().code, error_code::openal_error);
        EXPECT_EQ(get_active_sounds_count(), 1);
    }

    // Test 2: a failed bulk stop keeps the sound and still succeeds
    {
        m_sound_manager.shutdown();
        m_uploaded.clear();
        initialize_sound_manager();
        ASSERT_TRUE(play_sound("beep.wav", 1.0f, 1.0f, true));

        fail_point_guard guard("Stop Source", 1);
        m_sound_manager.stop_all_sounds();
        EXPECT_EQ(get_active_sounds_count(), 1);
    }
}

//==============================================================================
//                                Play Failures
//==============================================================================

TEST_F(SoundManagerTests, PlayFailures)
{
    // One source, so a source that isn't given back makes the next play fail
    initialize_sound_manager(1);

    // Test 1: play_sound3d fails only when the buffer can't be attached or the source can't play
    {
        // The source is created on its first use, so use it once before arming
        ASSERT_TRUE(play_sound("beep.wav"));
        m_sound_manager.stop_all_sounds();

        for (const char *point : {"Get Attached Buffer", "Attach Buffer to Source", "Play Source"})
        {
            SCOPED_TRACE(point);
            fail_point_guard guard(point, 1);
            EXPECT_FALSE(play_sound3d("beep.wav", vec3(1.0f, 2.0f, 3.0f), vec3(0.1f, 0.2f, 0.3f)));
            EXPECT_EQ(get_active_sounds_count(), 0);
        }

        for (const char *point :
             {"Set Volume", "Set Pitch", "Set Looping", "Set Position", "Set Velocity", "Set Relative"})
        {
            SCOPED_TRACE(point);
            fail_point_guard guard(point, 1);
            EXPECT_TRUE(play_sound3d("beep.wav", vec3(1.0f, 2.0f, 3.0f), vec3(0.1f, 0.2f, 0.3f)));
            m_sound_manager.stop_all_sounds();
        }

        EXPECT_TRUE(play_sound("beep.wav"));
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
        auto handle = fade_in_sound("beep.wav", 5.0f, 1.0f, 1.0f, true);
        ASSERT_TRUE(handle);

        {
            fail_point_guard guard("Set Volume", 1);
            step_fade();
        }

        EXPECT_EQ(sound_state_of(*handle), sound_state::playing);
        m_sound_manager.stop_all();
    }

    // Test 2: a fade out that can't stop its sound still drops the handle
    {
        auto handle = play_sound("beep.wav", 1.0f, 1.0f, true);
        ASSERT_TRUE(handle);
        ASSERT_TRUE(m_sound_manager.fade_out_sound(*handle, 0.05f));
        std::this_thread::sleep_for(std::chrono::milliseconds(100));

        {
            fail_point_guard guard("Stop Source", 1);
            m_sound_manager.update();
        }

        EXPECT_EQ(get_active_sounds_count(), 0);
    }

    // Test 3: that fade out also frees the source
    {
        m_sound_manager.shutdown();
        m_uploaded.clear();
        initialize_sound_manager(1);
        auto handle = play_sound("beep.wav", 1.0f, 1.0f, true);
        ASSERT_TRUE(handle);
        ASSERT_TRUE(m_sound_manager.fade_out_sound(*handle, 0.05f));
        std::this_thread::sleep_for(std::chrono::milliseconds(100));

        {
            fail_point_guard guard("Stop Source", 1);
            m_sound_manager.update();
        }

        // A lower priority can't take a source that is still in use
        EXPECT_TRUE(play_sound("beep.wav", 1.0f, 1.0f, false, sound_priority::low));
    }
}
