#include <soundcoe/core/error.hpp>
#include <soundcoe/core/types.hpp>
#include <soundcoe/playback/audio_frontend.hpp>
#include <soundcoe/resources/audio_data.hpp>
#include <soundcoe/utils/paths.hpp>
#include <AL/al.h>
#include <core/fail_point.hpp>
#include <gtest/gtest.h>
#include <testcoe.hpp>
#include <utils/test_audio_files.hpp>
#include <utils/test_buffers.hpp>
#include <utils/test_fail_points.hpp>
#include <utils/test_helpers.hpp>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <format>
#include <fstream>
#include <future>
#include <initializer_list>
#include <limits>
#include <string>
#include <thread>
#include <vector>

using namespace soundcoe;
using namespace soundcoe::internal;

namespace
{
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

    // Stops one decode of another thread until open(), so a test can act in the middle of it.
    class decode_gate
    {
        enum class progress
        {
            running,
            decoding,
            ended
        };

        std::atomic<int> m_decodes_left = 0;
        std::atomic<progress> m_progress = progress::running;
        std::atomic<bool> m_open = false;

    public:
        // The nth decode from now stops.
        void arm(int nth_decode) { m_decodes_left = nth_decode; }

        [[nodiscard]] std::expected<audio_data, error> decode(const std::filesystem::path &filename)
        {
            if (m_decodes_left > 0 && --m_decodes_left == 0)
            {
                m_progress = progress::decoding;
                m_progress.notify_all();
                m_open.wait(false);
            }
            return audio_data::load_from_file(filename);
        }

        // The other thread calls it at its end, so a call that never decodes can't leave wait_for_decode() hanging.
        void end()
        {
            m_progress = progress::ended;
            m_progress.notify_all();
        }

        // False when the other thread ended without the decode.
        [[nodiscard]] bool wait_for_decode()
        {
            m_progress.wait(progress::running);
            return m_progress == progress::decoding;
        }

        // For a decode on the loader thread, which never calls end(). Gives up after 5 seconds.
        [[nodiscard]] bool wait_for_loader_decode()
        {
            return wait_until([this]() { return m_progress == progress::decoding; });
        }

        void open()
        {
            m_open = true;
            m_open.notify_all();
        }
    };

    // Declared after the frontend, so a failed assertion doesn't leave its destructor waiting for a stopped decode.
    class gate_opener
    {
        decode_gate &m_gate;

    public:
        explicit gate_opener(decode_gate &gate) : m_gate(gate) { }
        ~gate_opener() { m_gate.open(); }

        gate_opener(const gate_opener &) = delete;
        gate_opener &operator=(const gate_opener &) = delete;
    };

    using load_future = std::future<std::expected<void, error>>;

    [[nodiscard]] bool is_ready(const load_future &future)
    {
        return future.wait_for(std::chrono::seconds(0)) == std::future_status::ready;
    }

    void expect_load_succeeds(load_future &future)
    {
        ASSERT_EQ(future.wait_for(std::chrono::seconds(5)), std::future_status::ready);
        EXPECT_TRUE(future.get());
    }

    void expect_load_error(load_future future, error_code expected_code)
    {
        ASSERT_EQ(future.wait_for(std::chrono::seconds(5)), std::future_status::ready);
        expect_error(future.get(), expected_code);
    }
} // namespace

//==============================================================================
//      AudioFrontendTests - handles, scenes and calls from several threads
//==============================================================================

TESTCOE_DESCRIBE_SUITE(AudioFrontendTests, "handles, scenes and calls from several threads tests");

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

    // Web has no audio thread, so each check has to call update().
    template <typename condition> [[nodiscard]] bool wait_until(condition &&is_met)
    {
        return ::wait_until([&]()
        {
#ifdef __EMSCRIPTEN__
            m_frontend.update();
#endif
            return is_met();
        });
    }

    [[nodiscard]] bool wait_until_sound_is_gone(std::size_t handle)
    {
        return wait_until([&]() { return !m_frontend.is_sound_playing(handle); });
    }

    // Checks the condition for a few steps of the audio thread. False as soon as it fails once.
    template <typename condition> [[nodiscard]] bool stays_true(condition &&is_met)
    {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(50);
        while (std::chrono::steady_clock::now() < deadline)
        {
#ifdef __EMSCRIPTEN__
            m_frontend.update();
#endif
            if (!is_met()) return false;
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        return true;
    }

    [[nodiscard]] bool stays_playing(std::size_t handle)
    {
        return stays_true([&]() { return m_frontend.is_sound_playing(handle).value_or(false); });
    }

    [[nodiscard]] bool stays_paused(std::size_t handle)
    {
        return stays_true([&]() { return m_frontend.is_sound_paused(handle).value_or(false); });
    }

    [[nodiscard]] static std::vector<float> playing_gains()
    {
        std::vector<float> gains;
        for (ALuint id : sources_in_state({AL_PLAYING}))
        {
            float gain = -1.0f;
            alGetSourcef(id, AL_GAIN, &gain);
            gains.push_back(gain);
        }
        return gains;
    }

    // Waits for a playing source other than known. Returns 0 when there is none.
    [[nodiscard]] ALuint wait_for_new_source(ALuint known = 0)
    {
        ALuint found = 0;
        static_cast<void>(wait_until([&]()
        {
            for (ALuint id : sources_in_state({AL_PLAYING}))
                if (id != known) found = id;
            return found != 0;
        }));
        return found;
    }

    void expect_source_value(ALuint source, ALenum property, float expected)
    {
        float actual = -1.0f;
        const bool reached = wait_until([&]()
        {
            alGetSourcef(source, property, &actual);
            return std::abs(actual - expected) < 1e-5f;
        });
        EXPECT_TRUE(reached) << "expected " << expected << ", got " << actual;
    }

    void expect_source_vector(ALuint source, ALenum property, const vec3 &expected)
    {
        vec3 actual;
        static_cast<void>(wait_until([&]()
        {
            alGetSource3f(source, property, &actual.x, &actual.y, &actual.z);
            return actual.distance(expected) < 1e-5f;
        }));
        expect_vec3_near(actual, expected);
    }

    void expect_source_state(ALuint source, ALint expected)
    {
        ALint actual = 0;
        const bool reached = wait_until([&]()
        {
            alGetSourcei(source, AL_SOURCE_STATE, &actual);
            return actual == expected;
        });
        EXPECT_TRUE(reached) << "expected " << expected << ", got " << actual;
    }

    // Waits until exactly one source plays, with this gain.
    void expect_playing_gain(float expected)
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
            fail_point_guard guard("Open Audio Device", 1);
            EXPECT_FALSE(m_frontend.initialize(root.string()));
        }
        EXPECT_FALSE(m_frontend.is_initialized());
        expect_error(m_frontend.play_sound("beep.wav"), error_code::not_initialized);

        ASSERT_TRUE(m_frontend.initialize(root.string()));
        EXPECT_TRUE(m_frontend.play_sound("beep.wav"));
        m_frontend.shutdown();
    }

    // Test 3: a failed load of general fails initialize, and a retry applies the new source count
    {
        {
            fail_point_guard guard("Scan Scene", 1);
            expect_error(m_frontend.initialize(root.string(), 1), error_code::filesystem_error);
        }
        EXPECT_FALSE(m_frontend.is_initialized());

        ASSERT_TRUE(m_frontend.initialize(root.string(), 2));
        auto first = m_frontend.play_sound("beep.wav", 1.0f, 1.0f, true);
        auto second = m_frontend.play_sound("beep.wav", 1.0f, 1.0f, true);
        ASSERT_TRUE(first);
        ASSERT_TRUE(second);
        EXPECT_TRUE(stays_playing(*first));
        EXPECT_TRUE(stays_playing(*second));
        m_frontend.shutdown();
    }

    // Test 4: no general directory, and a file named general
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

#ifndef __EMSCRIPTEN__
    // Web sees that a sound ended only when the page is idle, which never happens during a test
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
#endif

    // Test 4: the handle is gone once a fade out ends
    {
        auto sound = m_frontend.play_sound("beep.wav", 1.0f, 1.0f, true);
        ASSERT_TRUE(sound);
        ASSERT_TRUE(m_frontend.fade_out_sound(*sound, 0.05f));
        EXPECT_TRUE(wait_until_sound_is_gone(*sound));
    }

#ifndef __EMSCRIPTEN__
    // Web sees that a sound ended only when the page is idle, which never happens during a test
    // Test 5: a sound that ends shows as stopped while its volume is set nonstop
    {
        auto sound = m_frontend.play_sound("short.wav");
        ASSERT_TRUE(sound);
        std::atomic<bool> done{false};
        std::jthread setter([&]()
        {
            while (!done)
                EXPECT_TRUE(m_frontend.set_sound_volume(*sound, 0.5f));
        });
        EXPECT_TRUE(wait_until([&]() { return m_frontend.is_sound_stopped(*sound).value_or(false); }));
        done = true;
    }
#endif
}

//==============================================================================
//                               Without A Thread
//==============================================================================

TEST_F(AudioFrontendTests, WithoutThread)
{
    const std::string root = test_audio_files::s_test_root_dir.string();
    audio_frontend frontend(false);
    ASSERT_TRUE(frontend.initialize(root));

    // Test 1: play and stop have run when the call returns
    {
        auto sound = frontend.play_sound("beep.wav", 0.5f, 1.0f, true);
        ASSERT_TRUE(sound);
        EXPECT_EQ(playing_gains(), std::vector<float>{0.5f});

        ASSERT_TRUE(frontend.stop_sound(*sound));
        EXPECT_TRUE(playing_gains().empty());
    }

    // Test 2: a fade advances only in update()
    {
        ASSERT_TRUE(frontend.fade_in_sound("beep.wav", 0.1f, 0.5f, 1.0f, true));
        const auto start_gains = playing_gains();
        ASSERT_EQ(start_gains.size(), 1);
        EXPECT_LT(start_gains.front(), 0.5f);
        EXPECT_TRUE(stays_true([&]() { return playing_gains() == start_gains; }));

        EXPECT_TRUE(wait_until([&]()
        {
            frontend.update();
            return playing_gains() == std::vector<float>{0.5f};
        }));
        frontend.stop_all();
    }

#ifndef __EMSCRIPTEN__
    // Web sees that a sound ended only when the page is idle, which never happens during a test
    // Test 3: a sound that ended shows as stopped after update()
    {
        test_audio_files::create_wav_file(test_audio_files::s_general_dir / "short.wav", 4410);
        auto sound = frontend.play_sound("short.wav");
        ASSERT_TRUE(sound);
        ASSERT_TRUE(wait_until([]() { return playing_gains().empty(); }));
        expect_state(frontend.is_sound_playing(*sound));

        frontend.update();
        expect_state(frontend.is_sound_stopped(*sound));
    }
#endif

    // Test 4: shutdown and initialize again
    {
        frontend.shutdown();
        EXPECT_FALSE(frontend.is_initialized());
        ASSERT_TRUE(frontend.initialize(root));
        ASSERT_TRUE(frontend.play_sound("beep.wav", 0.5f, 1.0f, true));
        EXPECT_EQ(playing_gains(), std::vector<float>{0.5f});
    }

    // Test 5: load_scene_async loads the scene inside the call
    {
        auto future = frontend.load_scene_async("scene1");

        ASSERT_TRUE(is_ready(future));
        EXPECT_TRUE(future.get());
        EXPECT_TRUE(frontend.is_scene_loaded("scene1"));
        EXPECT_TRUE(frontend.play_sound("explosion.wav"));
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
        for (std::size_t handle : {std::size_t{0}, std::size_t{999}})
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

    // Test 1: the master volumes and the sounds mute reach a playing sound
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

    // Test 3: listener values that aren't finite are refused, and the old ones stay
    {
        const vec3 position(1.0f, 2.0f, 3.0f);
        const vec3 velocity(4.0f, 5.0f, 6.0f);
        const vec3 forward(0.0f, 0.0f, -1.0f);
        ASSERT_TRUE(m_frontend.update_listener(position, velocity, forward));

        for (float bad : {std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity()})
        {
            SCOPED_TRACE(bad);
            for (const vec3 &value : {vec3(bad, 0.0f, 0.0f), vec3(0.0f, bad, 0.0f), vec3(0.0f, 0.0f, bad)})
            {
                expect_error(m_frontend.update_listener(value, vec3(), vec3()), error_code::invalid_argument);
                expect_error(m_frontend.update_listener(vec3(), value, vec3()), error_code::invalid_argument);
                expect_error(m_frontend.update_listener(vec3(), vec3(), value), error_code::invalid_argument);
                expect_error(m_frontend.update_listener(vec3(), vec3(), vec3(), value), error_code::invalid_argument);
                expect_error(m_frontend.set_listener_position(value), error_code::invalid_argument);
                expect_error(m_frontend.set_listener_velocity(value), error_code::invalid_argument);
                expect_error(m_frontend.set_listener_forward(value), error_code::invalid_argument);
                expect_error(m_frontend.set_listener_up(value), error_code::invalid_argument);
            }
        }
        expect_vec3_near(m_frontend.get_listener_position(), position);
        expect_vec3_near(m_frontend.get_listener_velocity(), velocity);
        expect_vec3_near(m_frontend.get_listener_forward(), forward);
        expect_vec3_near(m_frontend.get_listener_up(), vec3::up());
    }
}

//==============================================================================
//                                   Controls
//==============================================================================

TEST_F(AudioFrontendTests, ControlsReachOpenAL)
{
    initialize_frontend();

    // The first sound and the first music have the same handle number, so a command sent to the wrong one still finds
    // a source. Their values always differ to show that.
    auto sound = m_frontend.play_sound("beep.wav", 1.0f, 1.0f, true);
    ASSERT_TRUE(sound);
    const ALuint sound_source = wait_for_new_source();
    ASSERT_NE(sound_source, 0);
    auto music = m_frontend.play_music("background.wav");
    ASSERT_TRUE(music);
    const ALuint music_source = wait_for_new_source(sound_source);
    ASSERT_NE(music_source, 0);

    // Test 1: volume and pitch
    {
        ASSERT_TRUE(m_frontend.set_sound_volume(*sound, 0.4f));
        ASSERT_TRUE(m_frontend.set_music_volume(*music, 0.6f));
        ASSERT_TRUE(m_frontend.set_sound_pitch(*sound, 1.2f));
        ASSERT_TRUE(m_frontend.set_music_pitch(*music, 0.8f));
        expect_source_value(sound_source, AL_GAIN, 0.4f);
        expect_source_value(music_source, AL_GAIN, 0.6f);
        expect_source_value(sound_source, AL_PITCH, 1.2f);
        expect_source_value(music_source, AL_PITCH, 0.8f);
    }

    // Test 2: position and velocity
    {
        ASSERT_TRUE(m_frontend.set_sound_position(*sound, vec3(1.0f, 2.0f, 3.0f)));
        ASSERT_TRUE(m_frontend.set_sound_velocity(*sound, vec3(4.0f, 5.0f, 6.0f)));
        expect_source_vector(sound_source, AL_POSITION, vec3(1.0f, 2.0f, 3.0f));
        expect_source_vector(sound_source, AL_VELOCITY, vec3(4.0f, 5.0f, 6.0f));
    }

    // Test 3: every master volume and pitch setter
    {
        m_frontend.set_master_sounds_volume(0.8f);
        m_frontend.set_master_music_volume(0.25f);
        expect_source_value(sound_source, AL_GAIN, 0.4f * 0.8f);
        expect_source_value(music_source, AL_GAIN, 0.6f * 0.25f);
        m_frontend.set_master_volume(0.5f);
        expect_source_value(sound_source, AL_GAIN, 0.4f * 0.8f * 0.5f);
        expect_source_value(music_source, AL_GAIN, 0.6f * 0.25f * 0.5f);

        m_frontend.set_master_sounds_pitch(0.5f);
        m_frontend.set_master_music_pitch(2.0f);
        expect_source_value(sound_source, AL_PITCH, 1.2f * 0.5f);
        expect_source_value(music_source, AL_PITCH, 0.8f * 2.0f);
        m_frontend.set_master_pitch(1.5f);
        expect_source_value(sound_source, AL_PITCH, 1.2f * 0.5f * 1.5f);
        expect_source_value(music_source, AL_PITCH, 0.8f * 2.0f * 1.5f);
    }

    // Test 4: fade to volume
    {
        ASSERT_TRUE(m_frontend.fade_to_volume_sound(*sound, 0.9f, 0.05f));
        ASSERT_TRUE(m_frontend.fade_to_volume_music(*music, 0.3f, 0.05f));
        expect_source_value(sound_source, AL_GAIN, 0.9f * 0.8f * 0.5f);
        expect_source_value(music_source, AL_GAIN, 0.3f * 0.25f * 0.5f);
    }

    // Test 5: pause_music, stop_sound and stop_music each change only their own source
    {
        ASSERT_TRUE(m_frontend.pause_music(*music));
        expect_source_state(music_source, AL_PAUSED);
        expect_source_state(sound_source, AL_PLAYING);

        ASSERT_TRUE(m_frontend.stop_sound(*sound));
        EXPECT_TRUE(wait_until([]() { return sources_in_state({AL_PLAYING}).empty(); }));
        expect_source_state(music_source, AL_PAUSED);

        ASSERT_TRUE(m_frontend.stop_music(*music));
        EXPECT_TRUE(wait_until([]() { return sources_in_state({AL_PLAYING, AL_PAUSED}).empty(); }));
    }

    // Test 6: play_sound3d
    {
        const vec3 position(-1.0f, -2.0f, -3.0f);
        const vec3 velocity(-4.0f, -5.0f, -6.0f);
        ASSERT_TRUE(m_frontend.play_sound3d("beep.wav", position, velocity, 1.0f, 1.0f, true));
        const ALuint source = wait_for_new_source();
        ASSERT_NE(source, 0);
        expect_source_vector(source, AL_POSITION, position);
        expect_source_vector(source, AL_VELOCITY, velocity);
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
        // Its own root with an empty general, so nothing is queued or playing and the next upload is the one that fails
        m_frontend.shutdown();
        const auto directory = create_scene("late_root/general");
        ASSERT_TRUE(m_frontend.initialize((test_audio_files::s_test_root_dir / "late_root").string(), 1));
        // Added after general was loaded, so the first play has to upload it
        std::filesystem::copy_file(test_audio_files::s_general_dir / "beep.wav", directory / "late.wav");
        {
            fail_point_guard guard("Generate buffer", 1);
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

    // Test 3: a scene with no audio files is loaded, and loading it again doesn't need its folder
    {
        const auto directory = test_audio_files::s_test_root_dir / "empty";
        std::filesystem::create_directories(directory);
        EXPECT_TRUE(m_frontend.load_scene("empty"));
        EXPECT_TRUE(m_frontend.is_scene_loaded("empty"));

        std::filesystem::remove(directory);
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

    // Test 1: each handle belongs to the file it plays, not to the one its name points to now
    {
        for (const char *scene : {"scene_a", "scene_b"})
        {
            std::filesystem::copy_file(test_audio_files::s_general_dir / "beep.wav", create_scene(scene) / "shot.wav");
            ASSERT_TRUE(m_frontend.load_scene(scene));
        }

        // scene_a was loaded first, so the name points to its copy
        auto from_a = m_frontend.play_sound("shot.wav", 1.0f, 1.0f, true);
        ASSERT_TRUE(from_a);
        ASSERT_TRUE(m_frontend.unload_scene("scene_a"));
        expect_error(m_frontend.is_sound_playing(*from_a), error_code::invalid_handle);

        auto from_b = m_frontend.play_sound("shot.wav", 1.0f, 1.0f, true);
        ASSERT_TRUE(from_b);
        ASSERT_TRUE(m_frontend.load_scene("scene_a"));
        ASSERT_TRUE(m_frontend.unload_scene("scene_a"));
        expect_state(m_frontend.is_sound_playing(*from_b));
    }

    // Test 2: a file added to a loaded earlier scene doesn't win
    {
        const auto earlier_dir = create_scene("scene_c");
        const auto later_dir = create_scene("scene_d");
        std::filesystem::copy_file(test_audio_files::s_general_dir / "beep.wav", later_dir / "added.wav");
        ASSERT_TRUE(m_frontend.load_scene("scene_c"));
        ASSERT_TRUE(m_frontend.load_scene("scene_d"));
        std::filesystem::copy_file(later_dir / "added.wav", earlier_dir / "added.wav");

        auto sound = m_frontend.play_sound("added.wav", 1.0f, 1.0f, true);
        ASSERT_TRUE(sound);
        ASSERT_TRUE(m_frontend.unload_scene("scene_c"));
        expect_state(m_frontend.is_sound_playing(*sound));
    }
}

//==============================================================================
//                                Async Loading
//==============================================================================

TEST_F(AudioFrontendTests, AsyncLoad)
{
    SKIP_WITHOUT_THREADS();

    // Its own root with no general, so the gate sees only the scenes
    const auto root = test_audio_files::s_test_root_dir / "async_root";
    test_audio_files::create_wav_file(create_scene("async_root/loaded") / "same.wav", 20000);
    for (const char *file : {"same.wav", "slow.wav"})
        test_audio_files::create_wav_file(create_scene("async_root/slow") / file, 20000);
    for (const char *scene : {"first", "second", "third"})
        test_audio_files::create_wav_file(
            create_scene(std::string("async_root/") + scene) / (std::string(scene) + ".wav"), 20000);

    // Test 1: the call returns while the scene loads, and its files play only after the load
    {
        decode_gate gate;
        audio_frontend frontend(true, [&gate](const std::filesystem::path &filename) { return gate.decode(filename); });
        gate_opener opener(gate);
        ASSERT_TRUE(frontend.initialize(root));
        ASSERT_TRUE(frontend.load_scene("loaded"));

        gate.arm(1);
        auto future = frontend.load_scene_async("slow");
        ASSERT_TRUE(gate.wait_for_loader_decode());
        EXPECT_FALSE(is_ready(future));
        EXPECT_FALSE(frontend.is_scene_loaded("slow"));
        expect_error(frontend.play_sound("slow.wav"), error_code::invalid_state);
        EXPECT_TRUE(frontend.play_sound("same.wav"));

        gate.open();
        expect_load_succeeds(future);
        EXPECT_TRUE(frontend.is_scene_loaded("slow"));
        EXPECT_TRUE(frontend.play_sound("slow.wav"));
    }

    // Test 2: async loads run one at a time, and a blocking load doesn't wait for them
    {
        decode_gate gate;
        std::atomic<int> second_decodes = 0;
        audio_frontend frontend(true, [&](const std::filesystem::path &filename)
        {
            if (filename.filename() == "second.wav") ++second_decodes;
            return gate.decode(filename);
        });
        gate_opener opener(gate);
        ASSERT_TRUE(frontend.initialize(root));

        gate.arm(1);
        auto first = frontend.load_scene_async("first");
        ASSERT_TRUE(gate.wait_for_loader_decode());
        auto second = frontend.load_scene_async("second");
        EXPECT_TRUE(frontend.load_scene("third"));
        EXPECT_TRUE(frontend.is_scene_loaded("third"));
        EXPECT_TRUE(stays_true([&]() { return second_decodes == 0; }));
        EXPECT_FALSE(is_ready(first));
        EXPECT_FALSE(is_ready(second));

        gate.open();
        expect_load_succeeds(first);
        expect_load_succeeds(second);
        EXPECT_EQ(second_decodes, 1);
        EXPECT_TRUE(frontend.is_scene_loaded("first"));
        EXPECT_TRUE(frontend.is_scene_loaded("second"));
    }
}

TEST_F(AudioFrontendTests, AsyncLoadOfALoadedScene)
{
    SKIP_WITHOUT_THREADS();

    const auto directory = create_scene("loaded_root/broken");
    test_audio_files::create_wav_file(directory / "good.wav", 20000);
    std::ofstream(directory / "bad.wav") << "not audio";
    std::atomic<int> decodes = 0;
    audio_frontend frontend(true, [&decodes](const std::filesystem::path &filename)
    {
        ++decodes;
        return audio_data::load_from_file(filename);
    });
    ASSERT_TRUE(frontend.initialize(test_audio_files::s_test_root_dir / "loaded_root"));

    // Test 1: a loaded scene is not decoded again, its broken file included
    {
        ASSERT_TRUE(frontend.load_scene("broken"));
        EXPECT_EQ(decodes, 2);

        auto again = frontend.load_scene_async("broken");
        expect_load_succeeds(again);
        EXPECT_EQ(decodes, 2);
        EXPECT_TRUE(frontend.is_scene_loaded("broken"));
    }

    // Test 2: two async calls for the same scene both succeed, and only the first one decodes
    {
        ASSERT_TRUE(frontend.unload_scene("broken"));
        decodes = 0;

        auto first = frontend.load_scene_async("broken");
        auto second = frontend.load_scene_async("broken");
        expect_load_succeeds(first);
        expect_load_succeeds(second);
        EXPECT_EQ(decodes, 2);
        EXPECT_TRUE(frontend.is_scene_loaded("broken"));
    }
}

TEST_F(AudioFrontendTests, AsyncLoadErrors)
{
    // Test 1: every error comes through the future
    {
        expect_load_error(m_frontend.load_scene_async("scene1"), error_code::not_initialized);

        initialize_frontend();
        expect_load_error(m_frontend.load_scene_async(""), error_code::invalid_argument);
        expect_load_error(m_frontend.load_scene_async("nonexistent"), error_code::directory_not_found);
        EXPECT_FALSE(m_frontend.is_scene_loaded("nonexistent"));
    }
}

TEST_F(AudioFrontendTests, UnloadDuringAsyncLoad)
{
    SKIP_WITHOUT_THREADS();

    // Its own root with no general, so every buffer belongs to the scenes
    for (const char *scene : {"async_unload_root/running", "async_unload_root/queued"})
        for (const char *file : {"0.wav", "1.wav"})
            test_audio_files::create_wav_file(create_scene(scene) / file, 20000);
    decode_gate gate;
    audio_frontend frontend(true, [&gate](const std::filesystem::path &filename) { return gate.decode(filename); });
    gate_opener opener(gate);
    ASSERT_TRUE(frontend.initialize(test_audio_files::s_test_root_dir / "async_unload_root"));

    // Test 1: an unload stops the running load and a queued one, both succeed and nothing stays loaded
    {
        // By the second decode the first file is cached
        gate.arm(2);
        auto running = frontend.load_scene_async("running");
        ASSERT_TRUE(gate.wait_for_loader_decode());
        auto queued = frontend.load_scene_async("queued");
        EXPECT_TRUE(frontend.unload_scene("queued"));
        EXPECT_TRUE(frontend.unload_scene("running"));

        gate.open();
        expect_load_succeeds(running);
        expect_load_succeeds(queued);
        EXPECT_FALSE(frontend.is_scene_loaded("running"));
        EXPECT_FALSE(frontend.is_scene_loaded("queued"));
        EXPECT_TRUE(wait_until([]() { return live_buffers().empty(); }));
        EXPECT_TRUE(stays_true([]() { return live_buffers().empty(); }));
    }
}

TEST_F(AudioFrontendTests, ShutdownDuringAsyncLoad)
{
    SKIP_WITHOUT_THREADS();

    const auto root = test_audio_files::s_test_root_dir / "async_shutdown_root";
    for (const char *scene : {"async_shutdown_root/running", "async_shutdown_root/queued"})
        test_audio_files::create_wav_file(create_scene(scene) / "shot.wav", 20000);
    decode_gate gate;
    audio_frontend frontend(true, [&gate](const std::filesystem::path &filename) { return gate.decode(filename); });
    gate_opener opener(gate);
    ASSERT_TRUE(frontend.initialize(root));

    // Test 1: shutdown() ends the running load and a queued one before it returns
    {
        gate.arm(1);
        auto running = frontend.load_scene_async("running");
        ASSERT_TRUE(gate.wait_for_loader_decode());
        auto queued = frontend.load_scene_async("queued");

        std::jthread delayed_open([&]()
        {
            EXPECT_TRUE(::wait_until([&]() { return !frontend.is_initialized(); }));
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
            gate.open();
        });
        frontend.shutdown();

        ASSERT_TRUE(is_ready(running));
        ASSERT_TRUE(is_ready(queued));
        expect_error(running.get(), error_code::not_initialized);
        expect_error(queued.get(), error_code::not_initialized);
    }

    // Test 2: async loads work after the next initialize()
    {
        ASSERT_TRUE(frontend.initialize(root));
        EXPECT_FALSE(frontend.is_scene_loaded("running"));
        auto future = frontend.load_scene_async("running");
        expect_load_succeeds(future);
        EXPECT_TRUE(frontend.play_sound("shot.wav"));
    }
}

TEST_F(AudioFrontendTests, UploadLimit)
{
    SKIP_WITHOUT_THREADS();

    // Its own root with no general, so every buffer belongs to the scene
    const auto directory = create_scene("upload_root/large");
    for (int i = 0; i < 4; ++i)
        test_audio_files::create_wav_file(directory / std::format("{}.wav", i), 1000000);
    std::vector<std::size_t> buffer_counts;
    audio_frontend frontend(true, [&buffer_counts](const std::filesystem::path &filename)
    {
        buffer_counts.push_back(live_buffers().size());
        return audio_data::load_from_file(filename);
    });
    ASSERT_TRUE(frontend.initialize(test_audio_files::s_test_root_dir / "upload_root"));

    // Test 1: each file is uploaded before the next one is decoded
    {
        ASSERT_TRUE(frontend.load_scene("large"));
        EXPECT_EQ(buffer_counts, (std::vector<std::size_t>{0, 1, 2, 3}));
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

        // Once both play, every eviction has run and only their buffers are left
        EXPECT_TRUE(wait_until([]() { return playing_gains().size() == 2; }));
        EXPECT_TRUE(wait_until([]() { return live_buffers().size() == 2; })) << live_buffers().size() << " buffers";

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
    SKIP_WITHOUT_THREADS();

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
    SKIP_WITHOUT_THREADS();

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
    SKIP_WITHOUT_THREADS();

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
                EXPECT_TRUE(handle.error().code == error_code::file_not_found ||
                            handle.error().code == error_code::invalid_state);
        }
    }

    // Test 2: one scene is always loaded, so every play works while the first loaded scene keeps changing
    {
        ASSERT_TRUE(m_frontend.load_scene("scene_a"));
        std::atomic<bool> done{false};
        std::jthread loader([&]()
        {
            for (int i = 0; i < 20; ++i)
            {
                EXPECT_TRUE(m_frontend.load_scene("scene_b"));
                EXPECT_TRUE(m_frontend.unload_scene("scene_a"));
                EXPECT_TRUE(m_frontend.load_scene("scene_a"));
                EXPECT_TRUE(m_frontend.unload_scene("scene_b"));
            }
            done = true;
        });

        while (!done)
        {
            auto handle = m_frontend.play_sound("shot.wav");
            EXPECT_TRUE(handle);
            m_frontend.stop_all();
            // A load waits behind the queued plays, and nonstop plays queue up faster than the audio thread runs them
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        loader.join();
        ASSERT_TRUE(m_frontend.unload_scene("scene_a"));
    }

    // Test 3: a play whose scene is unloaded during the decode plays the other scene's file
    {
        for (int i = 0; i < 20; ++i)
        {
            SCOPED_TRACE(i);
            // Loaded second, scene_b evicts the file of scene_a, so the play has to decode it
            ASSERT_TRUE(m_frontend.load_scene("scene_a"));
            ASSERT_TRUE(m_frontend.load_scene("scene_b"));
            {
                std::atomic<bool> playing{false};
                std::jthread player([&]()
                {
                    playing = true;
                    EXPECT_TRUE(m_frontend.play_sound("shot.wav", 1.0f, 1.0f, true));
                });
                while (!playing)
                    std::this_thread::yield();
                std::this_thread::sleep_for(std::chrono::microseconds(50 * i));
                ASSERT_TRUE(m_frontend.unload_scene("scene_a"));
            }

            // A handle that still belongs to scene_a would survive this
            ASSERT_TRUE(m_frontend.unload_scene("scene_b"));
            EXPECT_EQ(m_frontend.get_active_sounds_count(), 0);
        }
    }

    // Test 4: two threads load the same scene, and one unload removes it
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

TEST_F(AudioFrontendTests, UnloadDuringLoad)
{
    SKIP_WITHOUT_THREADS();

    // Its own root with no general, so every buffer belongs to the scene
    const auto directory = create_scene("unload_root/many");
    for (int i = 0; i < 3; ++i)
        test_audio_files::create_wav_file(directory / std::format("{}.wav", i), 20000);
    decode_gate gate;
    audio_frontend frontend(true, [&gate](const std::filesystem::path &filename) { return gate.decode(filename); });
    ASSERT_TRUE(frontend.initialize((test_audio_files::s_test_root_dir / "unload_root").string()));

    // Test 1: an unload in the middle of a load ends it, load_scene succeeds and the scene isn't loaded
    {
        // By the second decode the first file is cached
        gate.arm(2);
        {
            std::jthread loader([&]()
            {
                EXPECT_TRUE(frontend.load_scene("many"));
                gate.end();
            });
            EXPECT_TRUE(gate.wait_for_decode());
            EXPECT_FALSE(frontend.is_scene_loaded("many"));
            EXPECT_TRUE(frontend.unload_scene("many"));
            gate.open();
        }
        EXPECT_FALSE(frontend.is_scene_loaded("many"));
        expect_error(frontend.play_sound("0.wav"), error_code::file_not_found);
        EXPECT_TRUE(wait_until([]() { return live_buffers().empty(); }));
        // The file that was being decoded during the unload would show up here
        EXPECT_TRUE(stays_true([]() { return live_buffers().empty(); }));
    }

    // Test 2: the scene loads normally after it
    {
        EXPECT_TRUE(frontend.load_scene("many"));
        EXPECT_TRUE(frontend.is_scene_loaded("many"));
        EXPECT_TRUE(frontend.play_sound("0.wav"));
    }
}

TEST_F(AudioFrontendTests, ShutdownDuringLoad)
{
    SKIP_WITHOUT_THREADS();

    const auto directory = create_scene("many");
    for (int i = 0; i < 20; ++i)
        test_audio_files::create_wav_file(directory / std::format("{}.wav", i), 200000);

    // Test 1: load_scene stops with not_initialized, and nothing of it is left after the next initialize()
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

    // Test 2: a play that decodes during shutdown() and initialize() stops with not_initialized and leaves no handle
    {
        const auto root = test_audio_files::s_test_root_dir.string();
        decode_gate gate;
        audio_frontend frontend(true, [&gate](const std::filesystem::path &filename) { return gate.decode(filename); });
        ASSERT_TRUE(frontend.initialize(root));
        // Added after the load, so the play has to decode it. The next initialize() caches it, and a play that goes on
        // would find it there.
        test_audio_files::create_wav_file(test_audio_files::s_general_dir / "late.wav");

        gate.arm(1);
        {
            std::jthread player([&]()
            {
                expect_error(frontend.play_sound("late.wav", 1.0f, 1.0f, true), error_code::not_initialized);
                gate.end();
            });
            EXPECT_TRUE(gate.wait_for_decode());
            frontend.shutdown();
            EXPECT_TRUE(frontend.initialize(root));
            gate.open();
        }
        EXPECT_EQ(frontend.get_active_sounds_count(), 0);
    }
}

TEST_F(AudioFrontendTests, ConcurrentCalls)
{
    SKIP_WITHOUT_THREADS();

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

//==============================================================================
//      Folders named in other scripts
//==============================================================================

TEST_F(AudioFrontendTests, LoadsFromAFolderNamedInSeveralScripts)
{
    // Japanese, Russian and Hebrew, as escapes so MSVC needs no /utf-8
    const auto root = test_audio_files::s_test_root_dir / u8"\u97f3_\u0437\u0432\u0443\u043a_\u05e6\u05dc\u05d9\u05dc";
    const auto directory = root / "general" / "sfx";
    std::filesystem::create_directories(directory);
    std::filesystem::copy_file(test_audio_files::s_general_dir / "beep.wav", directory / "beep.wav");
    std::filesystem::copy_file(test_audio_files::s_formats_dir / "tone.ogg", directory / "tone.ogg");
    std::filesystem::copy_file(test_audio_files::s_formats_dir / "tone.mp3", directory / "tone.mp3");

    // testcoe doesn't catch exceptions, so one would end the whole run without naming this test
    std::expected<void, error> initialized;
    ASSERT_NO_THROW(initialized = m_frontend.initialize(root));
    ASSERT_TRUE(initialized);

    for (const char *filename : {"beep.wav", "tone.ogg", "tone.mp3"})
    {
        std::expected<std::size_t, error> handle;
        ASSERT_NO_THROW(handle = m_frontend.play_sound(filename)) << filename;
        EXPECT_TRUE(handle) << filename;
    }
}

//==============================================================================
//      Relative roots and names
//==============================================================================

TEST_F(AudioFrontendTests, RelativeRoots)
{
#ifdef __EMSCRIPTEN__
    const auto base = std::filesystem::current_path();
#else
    const auto executable = executable_directory();
    ASSERT_TRUE(executable);
    const auto base = *executable;
#endif
    const std::filesystem::path name = "soundcoe_relative_root_" + test_audio_files::run_suffix();
    std::filesystem::create_directories(base / name / "general" / "sfx");
    std::filesystem::copy_file(test_audio_files::s_general_dir / "beep.wav",
                               base / name / "general" / "sfx" / "beep.wav",
                               std::filesystem::copy_options::overwrite_existing);

    // Test 1: relative, absolute and ".." roots
    {
        for (const auto &root : {name, base / name, ".." / base.filename() / name})
        {
            SCOPED_TRACE(path_text(root));
            EXPECT_TRUE(m_frontend.initialize(root));
            EXPECT_TRUE(m_frontend.play_sound("beep.wav"));
            m_frontend.shutdown();
        }
    }

    // Test 2: a relative root doesn't follow the working directory
    {
#ifndef __EMSCRIPTEN__
        const auto previous = std::filesystem::current_path();
        std::filesystem::current_path(test_audio_files::s_test_root_dir);
        EXPECT_TRUE(m_frontend.initialize(name));
        EXPECT_TRUE(m_frontend.play_sound("beep.wav"));
        m_frontend.shutdown();
        std::filesystem::current_path(previous);
#endif
    }

    // Test 3: the "not found" error shows the full path
    {
        auto r = m_frontend.initialize("soundcoe_missing_root");
        ASSERT_FALSE(r);
        EXPECT_EQ(r.error().code, error_code::directory_not_found);
        EXPECT_NE(r.error().message.find(path_text(base / "soundcoe_missing_root")), std::string::npos);
    }

    // Test 4: a failed lookup of the executable fails a relative root only (web has no lookup)
    {
#ifndef __EMSCRIPTEN__
        {
            fail_point_guard guard("executable_path", 1);
            expect_error(m_frontend.initialize(name), error_code::filesystem_error);
        }
        EXPECT_FALSE(m_frontend.is_initialized());
        {
            fail_point_guard guard("executable_path", 1);
            EXPECT_TRUE(m_frontend.initialize(base / name));
        }
        m_frontend.shutdown();
#endif
    }

    std::filesystem::remove_all(base / name);
}

TEST_F(AudioFrontendTests, NonEnglishNames)
{
    const std::filesystem::path scene(u8"\u97f3");
    const std::filesystem::path file(u8"\u0437\u0432\u0443\u043a.wav");
    const std::string scene_name = "\xE9\x9F\xB3";
    const std::string file_name = "\xD0\xB7\xD0\xB2\xD1\x83\xD0\xBA.wav";
    const auto directory = test_audio_files::s_test_root_dir / scene / "sfx";
    std::filesystem::create_directories(directory);
    std::filesystem::copy_file(test_audio_files::s_general_dir / "beep.wav", directory / file);
    initialize_frontend();

    // Test 1: the scene loads and its file plays
    std::size_t sound = 0;
    {
        ASSERT_TRUE(m_frontend.load_scene(scene_name));
        auto handle = m_frontend.play_sound(file_name, 1.0f, 1.0f, true);
        ASSERT_TRUE(handle);
        sound = *handle;
    }

    // Test 2: unload_scene removes it
    {
        ASSERT_TRUE(m_frontend.unload_scene(scene_name));
        expect_error(m_frontend.is_sound_playing(sound), error_code::invalid_handle);
        expect_error(m_frontend.play_sound(file_name), error_code::file_not_found);
    }
}

TEST_F(AudioFrontendTests, InvalidNames)
{
    const auto root = test_audio_files::s_test_root_dir;

    // Test 1: subfolder names
    {
        expect_error(m_frontend.initialize(root, 8, 32, "\xFF"), error_code::invalid_argument);
        expect_error(m_frontend.initialize(root, 8, 32, "sfx", "\xFF"), error_code::invalid_argument);
        EXPECT_FALSE(m_frontend.is_initialized());
    }

    // Test 2: scene and file names
    {
        initialize_frontend();
        expect_error(m_frontend.load_scene("\xFF"), error_code::invalid_argument);
        EXPECT_FALSE(m_frontend.is_scene_loaded("\xFF"));
        EXPECT_TRUE(m_frontend.unload_scene("\xFF"));
        expect_error(m_frontend.play_sound("\xFF.wav"), error_code::invalid_argument);
        expect_error(m_frontend.play_music("\xFF.wav"), error_code::invalid_argument);
        expect_error(m_frontend.fade_in_sound("\xFF.wav", 1.0f), error_code::invalid_argument);
    }
}
