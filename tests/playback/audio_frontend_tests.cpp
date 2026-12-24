#include <soundcoe/core/error.hpp>
#include <soundcoe/core/fail_point.hpp>
#include <soundcoe/core/types.hpp>
#include <soundcoe/playback/audio_frontend.hpp>
#include <AL/al.h>
#include <gtest/gtest.h>
#include <utils/test_audio_files.hpp>
#include <utils/test_fail_points.hpp>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <format>
#include <fstream>
#include <string>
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

    template <typename value_type>
    void expect_error(const std::expected<value_type, error> &result, error_code expected_code)
    {
        ASSERT_FALSE(result);
        EXPECT_EQ(result.error().code, expected_code);
    }

    void expect_state(const std::expected<bool, error> &result)
    {
        ASSERT_TRUE(result);
        EXPECT_TRUE(*result);
    }
} // namespace

//==============================================================================
//      AudioFrontendTests - handles, scenes and calls from several threads
//==============================================================================

class AudioFrontendTests : public ::testing::Test
{
protected:
    audio_frontend m_frontend;

    void SetUp() override { test_audio_files::create_test_files(); }

    void TearDown() override
    {
        m_frontend.shutdown();
        test_audio_files::cleanup();
    }

    void initialize_frontend(std::size_t max_sources = 8, std::size_t max_cache_size_mb = 32)
    {
        ASSERT_TRUE(m_frontend.initialize(test_audio_files::s_test_root_dir.string(), max_sources, max_cache_size_mb));
    }

    // Creates <scene>/sfx under the test root.
    static std::filesystem::path create_scene(const std::string &scene_name)
    {
        auto directory = test_audio_files::s_test_root_dir / scene_name / "sfx";
        std::filesystem::create_directories(directory);
        return directory;
    }

    // Never calls update(), so it only passes when the audio thread does the work. False after five seconds.
    template <typename condition> [[nodiscard]] static bool wait_until(condition &&is_met)
    {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        while (std::chrono::steady_clock::now() < deadline)
        {
            if (is_met()) return true;
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        return false;
    }

    [[nodiscard]] bool wait_until_sound_is_gone(sound_handle handle)
    {
        return wait_until([&]() { return !m_frontend.is_sound_playing(handle); });
    }

    // Checks the condition for a few steps of the audio thread. False as soon as it fails once.
    template <typename condition> [[nodiscard]] static bool stays_true(condition &&is_met)
    {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(50);
        while (std::chrono::steady_clock::now() < deadline)
        {
            if (!is_met()) return false;
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        return true;
    }

    [[nodiscard]] bool stays_playing(sound_handle handle)
    {
        return stays_true([&]() { return m_frontend.is_sound_playing(handle).value_or(false); });
    }

    [[nodiscard]] bool stays_paused(sound_handle handle)
    {
        return stays_true([&]() { return m_frontend.is_sound_paused(handle).value_or(false); });
    }

    // The gain of every source that is playing. Relies on OpenAL-Soft giving sources small ids.
    [[nodiscard]] static std::vector<float> playing_gains()
    {
        std::vector<float> gains;
        for (ALuint id = 1; id <= 256; ++id)
        {
            if (!alIsSource(id)) continue;

            ALint state = 0;
            alGetSourcei(id, AL_SOURCE_STATE, &state);
            if (state != AL_PLAYING) continue;

            float gain = -1.0f;
            alGetSourcef(id, AL_GAIN, &gain);
            gains.push_back(gain);
        }
        return gains;
    }

    // Waits until exactly one source plays, with this gain.
    static void expect_playing_gain(float expected)
    {
        std::vector<float> gains;
        const bool reached = wait_until([&]()
        {
            gains = playing_gains();
            return gains.size() == 1 && std::abs(gains.front() - expected) < 1e-5f;
        });
        EXPECT_TRUE(reached) << "expected " << expected << ", got " << ::testing::PrintToString(gains);
    }
};

//==============================================================================
//                                  Lifecycle
//==============================================================================

TEST_F(AudioFrontendTests, Lifecycle)
{
    const std::string root = test_audio_files::s_test_root_dir.string();

    // Test 1: initialize, shutdown and a second initialize
    {
        initialize_frontend();
        EXPECT_TRUE(m_frontend.is_initialized());
        expect_error(m_frontend.initialize(root), error_code::already_initialized);
        EXPECT_TRUE(m_frontend.is_initialized());

        m_frontend.shutdown();
        EXPECT_FALSE(m_frontend.is_initialized());
        m_frontend.shutdown();

        EXPECT_TRUE(m_frontend.initialize(root));
        EXPECT_TRUE(m_frontend.is_initialized());
    }

    // Test 2: an old handle stays invalid after shutdown and initialize
    {
        auto old_sound = m_frontend.play_sound("beep.wav", 1.0f, 1.0f, true);
        auto old_music = m_frontend.play_music("background.wav");
        ASSERT_TRUE(old_sound);
        ASSERT_TRUE(old_music);

        m_frontend.shutdown();
        expect_error(m_frontend.is_sound_playing(*old_sound), error_code::invalid_handle);
        initialize_frontend();

        auto sound = m_frontend.play_sound("beep.wav", 1.0f, 1.0f, true);
        auto music = m_frontend.play_music("background.wav");
        ASSERT_TRUE(sound);
        ASSERT_TRUE(music);
        EXPECT_NE(*sound, *old_sound);
        EXPECT_NE(*music, *old_music);
        expect_error(m_frontend.stop_sound(*old_sound), error_code::invalid_handle);
        expect_error(m_frontend.stop_music(*old_music), error_code::invalid_handle);
        expect_state(m_frontend.is_sound_playing(*sound));
    }
}

//==============================================================================
//                              Initialize Errors
//==============================================================================

TEST_F(AudioFrontendTests, InitializeErrors)
{
    const auto root = test_audio_files::s_test_root_dir;

    // Test 1: an empty root, a missing one and a file
    {
        expect_error(m_frontend.initialize(""), error_code::invalid_argument);
        expect_error(m_frontend.initialize("/nonexistent/path"), error_code::directory_not_found);
        expect_error(m_frontend.initialize((test_audio_files::s_test_sub_dir1 / "test1.wav").string()),
                     error_code::directory_not_found);
        EXPECT_FALSE(m_frontend.is_initialized());
    }

    // Test 2: the audio device doesn't open, then it does
    {
        {
            fail_point_guard guard(fail_point::alc_open_device, 1);
            EXPECT_FALSE(m_frontend.initialize(root.string()));
        }
        EXPECT_FALSE(m_frontend.is_initialized());
        expect_error(m_frontend.play_sound("beep.wav"), error_code::not_initialized);

        ASSERT_TRUE(m_frontend.initialize(root.string()));
        EXPECT_TRUE(m_frontend.play_sound("beep.wav"));
        m_frontend.shutdown();
    }

    // Test 3: no general directory, and a file named general
    {
        EXPECT_TRUE(m_frontend.initialize((root / "scene1").string()));
        EXPECT_FALSE(m_frontend.is_scene_loaded("general"));
        m_frontend.shutdown();

        std::filesystem::create_directories(root / "file_general");
        std::ofstream(root / "file_general" / "general").put('x');
        EXPECT_TRUE(m_frontend.initialize((root / "file_general").string()));
        m_frontend.shutdown();
    }

    // Test 4: an empty general directory is loaded
    {
        std::filesystem::create_directories(root / "empty_general" / "general");
        EXPECT_TRUE(m_frontend.initialize((root / "empty_general").string()));
        EXPECT_TRUE(m_frontend.is_scene_loaded("general"));
    }
}

//==============================================================================
//                              Before Initialize
//==============================================================================

TEST_F(AudioFrontendTests, BeforeInitialize)
{
    // Test 1: calls that need soundcoe to be initialized
    {
        expect_error(m_frontend.play_sound("beep.wav"), error_code::not_initialized);
        expect_error(m_frontend.play_music("background.wav"), error_code::not_initialized);
        expect_error(m_frontend.load_scene("scene1"), error_code::not_initialized);
        expect_error(m_frontend.unload_scene("scene1"), error_code::not_initialized);
        EXPECT_FALSE(m_frontend.is_scene_loaded("scene1"));

        expect_error(m_frontend.update_listener(vec3::zero(), vec3::zero(), vec3::up()), error_code::not_initialized);
        expect_error(m_frontend.set_listener_position(vec3::up()), error_code::not_initialized);
        expect_vec3_near(m_frontend.get_listener_position(), vec3::zero());
    }

    // Test 2: bulk calls and update() do nothing
    {
        m_frontend.pause_all();
        m_frontend.resume_all();
        m_frontend.stop_all();
        m_frontend.update();
        EXPECT_EQ(m_frontend.get_active_sounds_count(), 0);
    }

    // Test 3: master values and mute set before initialize() apply after it
    {
        m_frontend.set_master_volume(0.8f);
        m_frontend.set_master_sounds_volume(0.5f);
        m_frontend.mute_all_music();
        initialize_frontend();
        EXPECT_NEAR(m_frontend.get_master_volume(), 0.8f, 1e-5f);
        EXPECT_TRUE(m_frontend.is_music_muted());

        ASSERT_TRUE(m_frontend.play_sound("beep.wav", 0.5f, 1.0f, true));
        expect_playing_gain(0.5f * 0.8f * 0.5f);
        m_frontend.stop_all();
        ASSERT_TRUE(m_frontend.play_music("background.wav"));
        expect_playing_gain(0.0f);
    }

    // Test 4: mute_all and mute_all_sounds set before initialize(), shutdown() resets them
    {
        m_frontend.shutdown();
        EXPECT_NEAR(m_frontend.get_master_volume(), 1.0f, 1e-5f);
        EXPECT_FALSE(m_frontend.is_music_muted());

        m_frontend.mute_all();
        m_frontend.mute_all_sounds();
        initialize_frontend();
        ASSERT_TRUE(m_frontend.play_sound("beep.wav", 0.5f, 1.0f, true));
        expect_playing_gain(0.0f);
        m_frontend.unmute_all();
        EXPECT_FALSE(m_frontend.is_sounds_muted());
        expect_playing_gain(0.5f);
    }
}

//==============================================================================
//                            State Right After A Call
//==============================================================================

TEST_F(AudioFrontendTests, StateAfterCall)
{
    initialize_frontend();

    // Test 1: play, pause, resume and stop show at once, and the audio thread agrees
    {
        auto sound = m_frontend.play_sound("beep.wav", 1.0f, 1.0f, true);
        ASSERT_TRUE(sound);
        expect_state(m_frontend.is_sound_playing(*sound));
        EXPECT_TRUE(stays_playing(*sound));

        ASSERT_TRUE(m_frontend.pause_sound(*sound));
        expect_state(m_frontend.is_sound_paused(*sound));
        EXPECT_TRUE(stays_paused(*sound));

        ASSERT_TRUE(m_frontend.resume_sound(*sound));
        expect_state(m_frontend.is_sound_playing(*sound));
        EXPECT_TRUE(stays_playing(*sound));

        ASSERT_TRUE(m_frontend.stop_sound(*sound));
        expect_error(m_frontend.is_sound_playing(*sound), error_code::invalid_handle);
        EXPECT_EQ(m_frontend.get_active_sounds_count(), 0);
    }

    // Test 2: bulk calls
    {
        auto sound = m_frontend.play_sound("beep.wav", 1.0f, 1.0f, true);
        auto music = m_frontend.play_music("background.wav");
        ASSERT_TRUE(sound);
        ASSERT_TRUE(music);

        m_frontend.pause_all();
        expect_state(m_frontend.is_sound_paused(*sound));
        expect_state(m_frontend.is_music_paused(*music));

        m_frontend.resume_all_music();
        expect_state(m_frontend.is_sound_paused(*sound));
        expect_state(m_frontend.is_music_playing(*music));
        EXPECT_TRUE(stays_paused(*sound));
        expect_state(m_frontend.is_music_playing(*music));

        m_frontend.stop_all();
        EXPECT_EQ(m_frontend.get_active_sounds_count(), 0);
        EXPECT_EQ(m_frontend.get_active_music_count(), 0);
    }

    // Test 3: a sound that ends by itself shows as stopped, pause and resume don't start it again
    {
        test_audio_files::create_wav_file(test_audio_files::s_general_dir / "short.wav", 4410);
        auto sound = m_frontend.play_sound("short.wav");
        ASSERT_TRUE(sound);
        EXPECT_TRUE(wait_until([&]() { return m_frontend.is_sound_stopped(*sound).value_or(false); }));
        EXPECT_EQ(m_frontend.get_active_sounds_count(), 1);
        EXPECT_TRUE(m_frontend.pause_sound(*sound));
        expect_state(m_frontend.is_sound_stopped(*sound));
        expect_error(m_frontend.resume_sound(*sound), error_code::invalid_state);
        m_frontend.stop_all();
    }

    // Test 4: the handle is gone once a fade out ends
    {
        auto sound = m_frontend.play_sound("beep.wav", 1.0f, 1.0f, true);
        ASSERT_TRUE(sound);
        ASSERT_TRUE(m_frontend.fade_out_sound(*sound, 0.05f));
        EXPECT_TRUE(wait_until_sound_is_gone(*sound));
    }
}

//==============================================================================
//                                Invalid Inputs
//==============================================================================

TEST_F(AudioFrontendTests, InvalidInputs)
{
    initialize_frontend();

    // Test 1: missing files and bad fade in durations leave nothing active
    {
        expect_error(m_frontend.play_sound("nonexistent/file.wav"), error_code::file_not_found);
        expect_error(m_frontend.play_music(""), error_code::file_not_found);
        expect_error(m_frontend.fade_in_sound("beep.wav", 0.0f), error_code::invalid_argument);
        expect_error(m_frontend.fade_in_music("background.wav", -1.0f), error_code::invalid_argument);
        EXPECT_EQ(m_frontend.get_active_sounds_count(), 0);
        EXPECT_EQ(m_frontend.get_active_music_count(), 0);
    }

    // Test 2: invalid and unknown handles
    {
        for (std::size_t handle : {INVALID_SOUND_HANDLE, std::size_t{999}})
        {
            SCOPED_TRACE(handle);
            expect_error(m_frontend.pause_sound(handle), error_code::invalid_handle);
            expect_error(m_frontend.resume_music(handle), error_code::invalid_handle);
            expect_error(m_frontend.stop_sound(handle), error_code::invalid_handle);
            expect_error(m_frontend.is_sound_playing(handle), error_code::invalid_handle);
            expect_error(m_frontend.set_sound_volume(handle, 0.5f), error_code::invalid_handle);
            expect_error(m_frontend.set_music_pitch(handle, 1.2f), error_code::invalid_handle);
            expect_error(m_frontend.set_sound_position(handle, vec3::zero()), error_code::invalid_handle);
            expect_error(m_frontend.fade_out_music(handle, 1.0f), error_code::invalid_handle);
        }
        EXPECT_FALSE(audio_frontend::is_handle_valid(INVALID_SOUND_HANDLE));
        EXPECT_TRUE(audio_frontend::is_handle_valid(999));
    }

    // Test 3: bad values on a playing sound change nothing
    {
        auto handle = m_frontend.play_sound("beep.wav", 0.5f, 1.0f, true);
        ASSERT_TRUE(handle);

        expect_error(m_frontend.set_sound_volume(*handle, -1.0f), error_code::invalid_argument);
        expect_error(m_frontend.set_sound_pitch(*handle, 0.0f), error_code::invalid_argument);
        expect_error(m_frontend.fade_out_sound(*handle, 0.0f), error_code::invalid_argument);
        expect_error(m_frontend.fade_to_volume_sound(*handle, -0.5f, 1.0f), error_code::invalid_argument);
        expect_error(m_frontend.fade_to_volume_sound(*handle, 1.0f, 0.0f), error_code::invalid_argument);
        expect_playing_gain(0.5f);
        EXPECT_TRUE(stays_true([]() { return playing_gains() == std::vector<float>{0.5f}; }));
    }

    // Test 4: wrong state
    {
        auto handle = m_frontend.play_music("background.wav");
        ASSERT_TRUE(handle);
        expect_error(m_frontend.resume_music(*handle), error_code::invalid_state);

        ASSERT_TRUE(m_frontend.pause_music(*handle));
        expect_error(m_frontend.fade_out_music(*handle, 1.0f), error_code::invalid_state);
        expect_error(m_frontend.fade_to_volume_music(*handle, 0.5f, 1.0f), error_code::invalid_state);
    }
}

//==============================================================================
//                             Master and Listener
//==============================================================================

TEST_F(AudioFrontendTests, MasterAndListener)
{
    initialize_frontend();

    // Test 1: every master setter reaches the engine
    {
        ASSERT_TRUE(m_frontend.play_sound("beep.wav", 0.5f, 1.0f, true));
        m_frontend.set_master_volume(0.8f);
        m_frontend.set_master_sounds_volume(0.5f);
        m_frontend.set_master_music_volume(0.1f);
        expect_playing_gain(0.5f * 0.8f * 0.5f);

        m_frontend.mute_all_sounds();
        expect_playing_gain(0.0f);
        m_frontend.unmute_all_sounds();
        expect_playing_gain(0.5f * 0.8f * 0.5f);
    }

    // Test 2: the listener reaches OpenAL, and each setter keeps the other values
    {
        const vec3 position(1.0f, 2.0f, 3.0f);
        const vec3 velocity(0.1f, 0.2f, 0.3f);
        const vec3 forward(0.0f, 0.0f, -1.0f);
        ASSERT_TRUE(m_frontend.update_listener(position, velocity, forward));

        const vec3 new_forward(1.0f, 0.0f, 0.0f);
        ASSERT_TRUE(m_frontend.set_listener_forward(new_forward));
        expect_vec3_near(m_frontend.get_listener_position(), position);
        expect_vec3_near(m_frontend.get_listener_velocity(), velocity);
        expect_vec3_near(m_frontend.get_listener_forward(), new_forward);
        expect_vec3_near(m_frontend.get_listener_up(), vec3::up());

        ALfloat orientation[6] = {};
        EXPECT_TRUE(wait_until([&]()
        {
            alGetListenerfv(AL_ORIENTATION, orientation);
            return std::abs(orientation[0] - new_forward.x) < 1e-5f;
        }));
        vec3 actual;
        alGetListener3f(AL_POSITION, &actual.x, &actual.y, &actual.z);
        expect_vec3_near(actual, position);
        expect_vec3_near(vec3(orientation[0], orientation[1], orientation[2]), new_forward);
        expect_vec3_near(vec3(orientation[3], orientation[4], orientation[5]), vec3::up());
    }
}

//==============================================================================
//                                Late Failures
//==============================================================================

TEST_F(AudioFrontendTests, LateFailures)
{
    // One source, so a low priority sound can't take the critical one
    initialize_frontend(1);

    // Test 1: play on a full pool gives a handle that becomes invalid
    {
        auto first = m_frontend.play_sound("beep.wav", 1.0f, 1.0f, true, sound_priority::critical);
        ASSERT_TRUE(first);
        auto second = m_frontend.play_sound("click.wav", 1.0f, 1.0f, true, sound_priority::low);
        ASSERT_TRUE(second);

        EXPECT_TRUE(wait_until_sound_is_gone(*second));
        expect_state(m_frontend.is_sound_playing(*first));
        EXPECT_EQ(m_frontend.get_active_sounds_count(), 1);
    }

    // Test 2: a replaced sound loses its handle, also when music takes its source
    {
        m_frontend.stop_all();
        auto first = m_frontend.play_sound("beep.wav", 1.0f, 1.0f, true);
        auto second = m_frontend.play_sound("click.wav", 1.0f, 1.0f, true);
        ASSERT_TRUE(first);
        ASSERT_TRUE(second);
        EXPECT_TRUE(wait_until_sound_is_gone(*first));
        expect_state(m_frontend.is_sound_playing(*second));

        auto music = m_frontend.play_music("background.wav");
        ASSERT_TRUE(music);
        EXPECT_TRUE(wait_until_sound_is_gone(*second));
        expect_state(m_frontend.is_music_playing(*music));
    }

    // Test 3: a file whose upload failed is loaded again by the next play
    {
        // Its own root with an empty general, so nothing is queued or playing and the upload makes the first check
        m_frontend.shutdown();
        const auto directory = create_scene("late_root/general");
        ASSERT_TRUE(m_frontend.initialize((test_audio_files::s_test_root_dir / "late_root").string(), 1));
        // Added after general was loaded, so the first play has to upload it
        std::filesystem::copy_file(test_audio_files::s_general_dir / "beep.wav", directory / "late.wav");
        {
            fail_point_guard guard(fail_point::al_get_error, 1);
            auto failed = m_frontend.play_sound("late.wav", 1.0f, 1.0f, true);
            ASSERT_TRUE(failed);
            EXPECT_TRUE(wait_until_sound_is_gone(*failed));
        }

        auto handle = m_frontend.play_sound("late.wav", 1.0f, 1.0f, true);
        ASSERT_TRUE(handle);
        EXPECT_TRUE(stays_playing(*handle));
    }
}

//==============================================================================
//                                    Scenes
//==============================================================================

TEST_F(AudioFrontendTests, Scenes)
{
    initialize_frontend();

    // Test 1: bad scene names
    {
        expect_error(m_frontend.load_scene(""), error_code::invalid_argument);
        expect_error(m_frontend.load_scene("nonexistent"), error_code::directory_not_found);
        EXPECT_FALSE(m_frontend.is_scene_loaded(""));
        EXPECT_FALSE(m_frontend.is_scene_loaded("nonexistent"));
        EXPECT_TRUE(m_frontend.unload_scene("unknown"));
        EXPECT_TRUE(m_frontend.unload_scene(""));
    }

    // Test 2: unload_scene stops that scene's audio only, its handles are gone at once
    {
        EXPECT_TRUE(m_frontend.is_scene_loaded("general"));
        ASSERT_TRUE(m_frontend.load_scene("scene1"));
        EXPECT_TRUE(m_frontend.load_scene("scene1"));
        EXPECT_TRUE(m_frontend.is_scene_loaded("scene1"));

        auto sound = m_frontend.play_sound("explosion.wav", 1.0f, 1.0f, true);
        auto music = m_frontend.play_music("battle.wav");
        auto kept = m_frontend.play_sound("beep.wav", 0.5f, 1.0f, true);
        ASSERT_TRUE(sound);
        ASSERT_TRUE(music);
        ASSERT_TRUE(kept);

        ASSERT_TRUE(m_frontend.unload_scene("scene1"));
        EXPECT_FALSE(m_frontend.is_scene_loaded("scene1"));
        expect_error(m_frontend.is_sound_playing(*sound), error_code::invalid_handle);
        expect_error(m_frontend.is_music_playing(*music), error_code::invalid_handle);
        expect_state(m_frontend.is_sound_playing(*kept));
        expect_playing_gain(0.5f); // only beep.wav is still playing
        expect_error(m_frontend.play_sound("explosion.wav"), error_code::file_not_found);
        m_frontend.stop_all();
    }

    // Test 3: a scene with no audio files is loaded
    {
        std::filesystem::create_directories(test_audio_files::s_test_root_dir / "empty");
        EXPECT_TRUE(m_frontend.load_scene("empty"));
        EXPECT_TRUE(m_frontend.is_scene_loaded("empty"));
    }

    // Test 4: a bad file is skipped, and playing it gives its own error
    {
        std::ofstream(create_scene("corrupt") / "bad.wav") << "not audio";
        EXPECT_TRUE(m_frontend.load_scene("corrupt"));
        EXPECT_TRUE(m_frontend.is_scene_loaded("corrupt"));
        expect_error(m_frontend.play_sound("bad.wav"), error_code::unsupported_format);
    }
}

TEST_F(AudioFrontendTests, SameNameInTwoScenes)
{
    initialize_frontend();
    const auto first_dir = create_scene("scene_a");
    const auto second_dir = create_scene("scene_b");
    std::filesystem::copy_file(test_audio_files::s_general_dir / "beep.wav", second_dir / "shot.wav");
    ASSERT_TRUE(m_frontend.load_scene("scene_a"));
    ASSERT_TRUE(m_frontend.load_scene("scene_b"));

    // Test 1: each handle belongs to the file it plays, not to the one its name points to now
    {
        auto from_b = m_frontend.play_sound("shot.wav", 1.0f, 1.0f, true);
        ASSERT_TRUE(from_b);

        // scene_a was loaded first, so the name now points to its copy
        std::filesystem::copy_file(second_dir / "shot.wav", first_dir / "shot.wav");
        auto from_a = m_frontend.play_sound("shot.wav", 1.0f, 1.0f, true);
        ASSERT_TRUE(from_a);

        ASSERT_TRUE(m_frontend.unload_scene("scene_a"));
        expect_error(m_frontend.is_sound_playing(*from_a), error_code::invalid_handle);
        expect_state(m_frontend.is_sound_playing(*from_b));
    }
}

//==============================================================================
//                                  Small Cache
//==============================================================================

TEST_F(AudioFrontendTests, SmallCache)
{
    // Its own root, so nothing else is cached. Two of these files fit in 1 MB, three don't.
    constexpr std::uint32_t WAV_BYTES = 400000;
    const auto directory = create_scene("small_cache/scene");
    for (const char *file : {"a.wav", "b.wav", "c.wav"})
        test_audio_files::create_wav_file(directory / file, WAV_BYTES);
    test_audio_files::create_wav_file(directory / "too_big.wav", 1200000);
    ASSERT_TRUE(m_frontend.initialize((test_audio_files::s_test_root_dir / "small_cache").string(), 4, 1));
    ASSERT_TRUE(m_frontend.load_scene("scene"));

    // Test 1: a.wav evicts b.wav, then b.wav is played in the same frame, and both play
    {
        for (const char *file : {"b.wav", "c.wav"})
        {
            ASSERT_TRUE(m_frontend.play_sound(file));
            m_frontend.stop_all();
        }

        auto a = m_frontend.play_sound("a.wav", 1.0f, 1.0f, true);
        auto b = m_frontend.play_sound("b.wav", 1.0f, 1.0f, true);
        ASSERT_TRUE(a);
        ASSERT_TRUE(b);
        EXPECT_TRUE(stays_playing(*a));
        EXPECT_TRUE(stays_playing(*b));

        // Files in use are kept, and the new one is refused
        expect_error(m_frontend.play_sound("c.wav"), error_code::resource_exhausted);
        EXPECT_TRUE(stays_playing(*a));
        EXPECT_TRUE(stays_playing(*b));
    }

    // Test 2: a file larger than the whole cache
    {
        expect_error(m_frontend.play_sound("too_big.wav"), error_code::resource_exhausted);
    }
}

//==============================================================================
//                                    Fades
//==============================================================================

TEST_F(AudioFrontendTests, FadesWithoutUpdate)
{
    initialize_frontend();

    // Test 1: fade outs end and drop their handles
    {
        auto sound = m_frontend.play_sound("beep.wav", 1.0f, 1.0f, true);
        auto music = m_frontend.play_music("background.wav");
        ASSERT_TRUE(sound);
        ASSERT_TRUE(music);
        ASSERT_TRUE(m_frontend.fade_out_sound(*sound, 0.1f));
        ASSERT_TRUE(m_frontend.fade_out_music(*music, 0.1f));
        EXPECT_TRUE(wait_until_sound_is_gone(*sound));
        EXPECT_TRUE(wait_until([&]() { return !m_frontend.is_music_playing(*music); }));
    }

    // Test 2: a fade started after a long idle time starts from silence
    {
        m_frontend.stop_all();
        std::this_thread::sleep_for(std::chrono::milliseconds(400));

        constexpr float DURATION = 1.0f;
        const auto start = std::chrono::steady_clock::now();
        ASSERT_TRUE(m_frontend.fade_in_sound("beep.wav", DURATION, 1.0f, 1.0f, true));

        // The gain can't be ahead of the time since the call. A jump over the idle time would be 0.4 ahead.
        float last_gain = 0.0f;
        EXPECT_TRUE(wait_until([&]()
        {
            const auto gains = playing_gains();
            const std::chrono::duration<float> elapsed = std::chrono::steady_clock::now() - start;
            if (gains.size() != 1) return false;

            last_gain = gains.front();
            EXPECT_LE(last_gain, elapsed.count() / DURATION + 1e-3f);
            return last_gain > 0.2f;
        }));
        m_frontend.stop_all();
    }

    // Test 3: music keeps fading while another thread loads a scene
    {
        const auto directory = create_scene("fade_scene");
        for (int i = 0; i < 5; ++i)
            test_audio_files::create_wav_file(directory / std::format("{}.wav", i), 10000);

        std::atomic<bool> done{false};
        std::jthread loader([&]()
        {
            while (!done)
            {
                EXPECT_TRUE(m_frontend.load_scene("fade_scene"));
                EXPECT_TRUE(m_frontend.unload_scene("fade_scene"));
                // Nonstop loads would queue uploads faster than the audio thread takes them
                std::this_thread::sleep_for(std::chrono::milliseconds(20));
            }
        });
        EXPECT_TRUE(m_frontend.fade_in_music("background.wav", 1.0f, 0.5f));
        bool seen_middle = false;
        EXPECT_TRUE(wait_until([&]()
        {
            const auto gains = playing_gains();
            if (gains.size() != 1) return false;

            seen_middle |= gains.front() > 0.05f && gains.front() < 0.45f;
            return std::abs(gains.front() - 0.5f) < 1e-5f;
        }));
        EXPECT_TRUE(seen_middle);
        done = true;
    }
}

//==============================================================================
//                                 Concurrency
//==============================================================================

TEST_F(AudioFrontendTests, ConcurrentPlays)
{
    initialize_frontend();

    // Test 1: four threads play and stop at once
    {
        std::atomic<int> success_count{0};
        {
            std::vector<std::jthread> threads;
            for (int i = 0; i < 4; ++i)
            {
                threads.emplace_back([&]()
                {
                    for (int j = 0; j < 10; ++j)
                    {
                        if (auto handle = m_frontend.play_sound("beep.wav"))
                        {
                            ++success_count;
                            static_cast<void>(m_frontend.stop_sound(*handle));
                        }
                        std::this_thread::sleep_for(std::chrono::milliseconds(1));
                    }
                });
            }
        }

        EXPECT_EQ(success_count.load(), 40);
        EXPECT_EQ(m_frontend.get_active_sounds_count(), 0);
    }
}

TEST_F(AudioFrontendTests, ConcurrentScenes)
{
    // Only one of the two files fits in 1 MB, so a play often has to decode
    constexpr std::uint32_t LARGE_WAV_BYTES = 600000;
    for (const char *scene : {"concurrent/scene_a", "concurrent/scene_b"})
        test_audio_files::create_wav_file(create_scene(scene) / "shot.wav", LARGE_WAV_BYTES);
    ASSERT_TRUE(m_frontend.initialize((test_audio_files::s_test_root_dir / "concurrent").string(), 4, 1));

    // Test 1: a scene is unloaded while another thread plays from it
    {
        std::atomic<bool> done{false};
        std::jthread loader([&]()
        {
            for (int i = 0; i < 20; ++i)
            {
                EXPECT_TRUE(m_frontend.load_scene("scene_a"));
                EXPECT_TRUE(m_frontend.unload_scene("scene_a"));
            }
            done = true;
        });

        while (!done)
        {
            auto handle = m_frontend.play_sound("shot.wav");
            if (handle)
                static_cast<void>(m_frontend.stop_sound(*handle));
            else
                EXPECT_EQ(handle.error().code, error_code::file_not_found);
        }
    }

    // Test 2: with scene_b loaded the name always points to a file, so every play works
    {
        ASSERT_TRUE(m_frontend.load_scene("scene_b"));
        std::atomic<bool> done{false};
        std::jthread loader([&]()
        {
            for (int i = 0; i < 20; ++i)
            {
                EXPECT_TRUE(m_frontend.load_scene("scene_a"));
                EXPECT_TRUE(m_frontend.unload_scene("scene_a"));
            }
            done = true;
        });

        while (!done)
        {
            auto handle = m_frontend.play_sound("shot.wav");
            EXPECT_TRUE(handle);
            m_frontend.stop_all();
        }
    }

    // Test 3: two threads load the same scene, and one unload removes it
    {
        {
            std::jthread first([&]() { EXPECT_TRUE(m_frontend.load_scene("scene_a")); });
            std::jthread second([&]() { EXPECT_TRUE(m_frontend.load_scene("scene_a")); });
        }
        EXPECT_TRUE(m_frontend.is_scene_loaded("scene_a"));
        EXPECT_TRUE(m_frontend.unload_scene("scene_a"));
        EXPECT_FALSE(m_frontend.is_scene_loaded("scene_a"));
    }
}

TEST_F(AudioFrontendTests, ShutdownDuringLoad)
{
    const auto directory = create_scene("many");
    for (int i = 0; i < 20; ++i)
        test_audio_files::create_wav_file(directory / std::format("{}.wav", i), 200000);

    // Test 1: load_scene and play stop with not_initialized, and nothing of them is left after the next initialize()
    for (int delay_ms : {0, 1, 3, 6})
    {
        SCOPED_TRACE(delay_ms);
        initialize_frontend();
        {
            std::atomic<bool> loading{false};
            std::jthread loader([&]()
            {
                loading = true;
                auto r = m_frontend.load_scene("many");
                EXPECT_TRUE(r || r.error().code == error_code::not_initialized);
            });
            while (!loading)
                std::this_thread::yield();
            std::this_thread::sleep_for(std::chrono::milliseconds(delay_ms));
            m_frontend.shutdown();
        }
        EXPECT_FALSE(m_frontend.is_initialized());

        initialize_frontend();
        EXPECT_FALSE(m_frontend.is_scene_loaded("many"));
        auto handle = m_frontend.play_sound("beep.wav", 1.0f, 1.0f, true);
        ASSERT_TRUE(handle);
        EXPECT_TRUE(stays_playing(*handle));
        m_frontend.shutdown();
    }
}

TEST_F(AudioFrontendTests, ConcurrentCalls)
{
    initialize_frontend();

    // Test 1: threads play, stop, pause, load scenes and read state at once, and soundcoe still works after it
    {
        {
            std::vector<std::jthread> threads;
            threads.emplace_back([&]()
            {
                for (int i = 0; i < 50; ++i)
                {
                    auto handle = m_frontend.play_sound("beep.wav", 1.0f, 1.0f, true);
                    EXPECT_TRUE(handle);
                    // stop_all() on another thread may have dropped it already
                    if (handle) static_cast<void>(m_frontend.stop_sound(*handle));
                }
            });
            threads.emplace_back([&]()
            {
                for (int i = 0; i < 50; ++i)
                {
                    EXPECT_TRUE(m_frontend.fade_in_music("background.wav", 0.01f));
                    m_frontend.stop_all();
                }
            });
            threads.emplace_back([&]()
            {
                for (int i = 0; i < 20; ++i)
                {
                    EXPECT_TRUE(m_frontend.load_scene("scene1"));
                    static_cast<void>(m_frontend.play_sound("explosion.wav"));
                    EXPECT_TRUE(m_frontend.unload_scene("scene1"));
                }
            });
            threads.emplace_back([&]()
            {
                for (int i = 0; i < 50; ++i)
                {
                    m_frontend.pause_all();
                    m_frontend.set_master_volume(0.5f);
                    m_frontend.resume_all();
                    m_frontend.update();
                    static_cast<void>(m_frontend.get_active_sounds_count());
                }
            });
        }

        m_frontend.stop_all();
        EXPECT_EQ(m_frontend.get_active_sounds_count(), 0);
        ASSERT_TRUE(m_frontend.play_sound("beep.wav", 1.0f, 1.0f, true));
        expect_playing_gain(0.5f);
    }
}

TEST_F(AudioFrontendTests, ShutdownWithQueuedCommands)
{
    // Test 1: shutdown right after many calls, then soundcoe starts clean
    {
        for (int i = 0; i < 10; ++i)
        {
            SCOPED_TRACE(i);
            initialize_frontend();
            ASSERT_TRUE(m_frontend.load_scene("scene1"));
            for (int j = 0; j < 20; ++j)
            {
                ASSERT_TRUE(m_frontend.play_sound("explosion.wav", 1.0f, 1.0f, true));
                ASSERT_TRUE(m_frontend.fade_in_music("battle.wav", 0.5f));
            }
            m_frontend.shutdown();
            EXPECT_FALSE(m_frontend.is_initialized());
            EXPECT_EQ(m_frontend.get_active_sounds_count(), 0);
        }

        initialize_frontend();
        ASSERT_TRUE(m_frontend.play_sound("beep.wav", 0.5f, 1.0f, true));
        expect_playing_gain(0.5f);
    }

    // Test 2: the destructor also ends the audio thread, with no shutdown() before it
    {
        m_frontend.shutdown();
        audio_frontend frontend;
        ASSERT_TRUE(frontend.initialize(test_audio_files::s_test_root_dir.string()));
        ASSERT_TRUE(frontend.play_sound("beep.wav", 1.0f, 1.0f, true));
    }
}
