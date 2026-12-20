#include <soundcoe/core/audio_context.hpp>
#include <soundcoe/core/error.hpp>
#include <soundcoe/core/fail_point.hpp>
#include <soundcoe/core/types.hpp>
#include <soundcoe/resources/sound_buffer.hpp>
#include <soundcoe/resources/sound_source.hpp>
#include <AL/al.h>
#include <gtest/gtest.h>
#include <utils/test_audio_files.hpp>
#include <utils/test_fail_points.hpp>
#include <expected>
#include <string>
#include <utility>
#include <vector>

using namespace soundcoe;
using namespace soundcoe::internal;

namespace
{
    constexpr int MAX_CALLS = 12;

    // Runs the scenario with the nth OpenAL error check failing, for each n up to MAX_CALLS. The scenario sets
    // up its own state, arms the fail point and returns true when nothing failed. Returns how many runs failed.
    template <typename scenario> [[nodiscard]] int count_failed_runs(scenario &&run)
    {
        int failed_runs = 0;
        for (int nth_call = 1; nth_call <= MAX_CALLS; ++nth_call)
        {
            if (!run(nth_call)) ++failed_runs;
        }
        return failed_runs;
    }
} // namespace

//==============================================================================
//        SoundSourceTests - sound_source playback and properties tests
//==============================================================================

class SoundSourceTests : public ::testing::Test
{
private:
    audio_context m_audio_context;

protected:
    void SetUp() override
    {
        test_audio_files::create_test_files();
        ASSERT_TRUE(m_audio_context.initialize());
    }

    void TearDown() override { static_cast<void>(m_audio_context.shutdown()); }

    static void SetUpTestSuite() { test_audio_files::create_test_files(); }
    static void TearDownTestSuite() { test_audio_files::cleanup(); }
};

TEST_F(SoundSourceTests, Properties)
{
    // Test 1: default source is not created
    {
        sound_source source;
        EXPECT_FALSE(source.is_created());
        EXPECT_EQ(source.get_source_id(), 0);
        EXPECT_EQ(source.get_volume(), 1.0f);
        EXPECT_EQ(source.get_pitch(), 1.0f);
        EXPECT_FALSE(source.is_looping());
    }

    // Test 2: setters and getters
    {
        sound_source source;
        ASSERT_TRUE(source.create());

        EXPECT_TRUE(source.set_volume(0.5f));
        EXPECT_FLOAT_EQ(source.get_volume(), 0.5f);

        EXPECT_TRUE(source.set_pitch(1.5f));
        EXPECT_FLOAT_EQ(source.get_pitch(), 1.5f);

        vec3 pos(1.0f, 2.0f, 3.0f);
        EXPECT_TRUE(source.set_position(pos));
        EXPECT_EQ(source.get_position().x, pos.x);
        EXPECT_EQ(source.get_position().y, pos.y);
        EXPECT_EQ(source.get_position().z, pos.z);

        EXPECT_TRUE(source.set_looping(true));
        EXPECT_TRUE(source.is_looping());
    }

    // Test 3: moving leaves the source empty
    {
        sound_source source1;
        ALuint original_id = source1.get_source_id();

        sound_source source2 = std::move(source1);
        EXPECT_EQ(source2.get_source_id(), original_id);
        EXPECT_FALSE(source1.is_created());
        EXPECT_EQ(source1.get_source_id(), 0);
    }
}

TEST_F(SoundSourceTests, Playback)
{
    // Test 1: attach, play, pause, stop and detach
    {
        std::string filename = (test_audio_files::s_test_sub_dir1 / "test1.wav").string();
        sound_buffer buffer;
        ASSERT_TRUE(buffer.load_from_file(filename));
        sound_source source;

        EXPECT_TRUE(source.attach_buffer(buffer));
        EXPECT_EQ(source.get_buffer_id(), buffer.get_buffer_id());

        EXPECT_TRUE(source.play());
        EXPECT_TRUE(source.pause());
        EXPECT_TRUE(source.stop());
        EXPECT_TRUE(source.is_stopped());

        EXPECT_TRUE(source.detach_buffer());
        EXPECT_EQ(source.get_buffer_id(), 0);
    }

    // Test 2: state after play and stop
    {
        std::string filename = (test_audio_files::s_test_sub_dir1 / "test1.wav").string();
        sound_buffer buffer;
        ASSERT_TRUE(buffer.load_from_file(filename));
        sound_source source;

        ASSERT_TRUE(source.attach_buffer(buffer));
        EXPECT_EQ(source.get_state(), sound_state::initial);
        EXPECT_FALSE(source.is_stopped());

        ASSERT_TRUE(source.play());
        sound_state state = source.get_state();
        EXPECT_TRUE(state == sound_state::playing || state == sound_state::stopped);

        ASSERT_TRUE(source.stop());
        EXPECT_EQ(source.get_state(), sound_state::stopped);
    }
}

TEST_F(SoundSourceTests, NotCreatedOperations)
{
    // Test 1: every operation on a source that was never created gives invalid_state
    {
        sound_source source;

        std::vector<std::expected<void, error>> results;
        results.push_back(source.play());
        results.push_back(source.pause());
        results.push_back(source.stop());
        results.push_back(source.set_volume(0.5f));
        results.push_back(source.set_pitch(1.5f));
        results.push_back(source.set_position(vec3(1.0f, 2.0f, 3.0f)));
        results.push_back(source.set_velocity(vec3(1.0f, 2.0f, 3.0f)));
        results.push_back(source.set_looping(true));

        for (const auto &r : results)
        {
            ASSERT_FALSE(r);
            EXPECT_EQ(r.error().code, error_code::invalid_state);
        }
        EXPECT_FALSE(source.is_created());
    }

    // Test 2: the message names the operation
    {
        sound_source source;
        auto r = source.play();
        ASSERT_FALSE(r);
        EXPECT_NE(r.error().message.find("sound_source::play"), std::string::npos);
    }

    // Test 3: destroy and detach_buffer on a source that was never created are a success
    {
        sound_source source;
        EXPECT_TRUE(source.detach_buffer());
        EXPECT_TRUE(source.destroy());
    }
}

TEST_F(SoundSourceTests, CreateAndDestroy)
{
    sound_source source;

    // Test 1: create works and a second create stays a success
    {
        ASSERT_TRUE(source.create());
        EXPECT_TRUE(source.is_created());
        EXPECT_NE(source.get_source_id(), 0);
        EXPECT_TRUE(source.create());
    }

    // Test 2: destroy resets the source and operations fail again afterwards
    {
        ASSERT_TRUE(source.destroy());
        EXPECT_FALSE(source.is_created());
        EXPECT_EQ(source.get_source_id(), 0);

        auto r = source.play();
        ASSERT_FALSE(r);
        EXPECT_EQ(r.error().code, error_code::invalid_state);
    }
}

//==============================================================================
//             SoundSourceTests - moves, velocity and looping playback
//==============================================================================

TEST_F(SoundSourceTests, MovesAndAccessors)
{
    // Test 1: move construction carries every property
    {
        sound_source first;
        ASSERT_TRUE(first.create());
        ASSERT_TRUE(first.set_volume(0.25f));
        ASSERT_TRUE(first.set_pitch(2.0f));
        ASSERT_TRUE(first.set_position(vec3(1.0f, 2.0f, 3.0f)));
        ASSERT_TRUE(first.set_velocity(vec3(4.0f, 5.0f, 6.0f)));
        ASSERT_TRUE(first.set_looping(true));
        ALuint id = first.get_source_id();

        sound_source second = std::move(first);

        EXPECT_TRUE(second.is_created());
        EXPECT_EQ(second.get_source_id(), id);
        EXPECT_FLOAT_EQ(second.get_volume(), 0.25f);
        EXPECT_FLOAT_EQ(second.get_pitch(), 2.0f);
        EXPECT_FLOAT_EQ(second.get_position().z, 3.0f);
        EXPECT_FLOAT_EQ(second.get_velocity().x, 4.0f);
        EXPECT_FLOAT_EQ(second.get_velocity().y, 5.0f);
        EXPECT_FLOAT_EQ(second.get_velocity().z, 6.0f);
        EXPECT_TRUE(second.is_looping());

        EXPECT_FALSE(first.is_created());
        EXPECT_FLOAT_EQ(first.get_volume(), 1.0f);
        EXPECT_FLOAT_EQ(first.get_velocity().x, 0.0f);
        EXPECT_FALSE(first.is_looping());
    }

    // Test 2: move assignment destroys the old source and takes the new one
    {
        sound_source target;
        sound_source other;
        ASSERT_TRUE(target.create());
        ASSERT_TRUE(other.create());
        ASSERT_TRUE(other.set_volume(0.5f));
        ALuint other_id = other.get_source_id();

        target = std::move(other);

        EXPECT_EQ(target.get_source_id(), other_id);
        EXPECT_FLOAT_EQ(target.get_volume(), 0.5f);
        EXPECT_FALSE(other.is_created());
        EXPECT_EQ(other.get_source_id(), 0);
    }

    // Test 3: move assignment onto itself changes nothing
    {
        sound_source source;
        ASSERT_TRUE(source.create());
        ALuint id = source.get_source_id();
        sound_source &self = source;

        source = std::move(self);

        EXPECT_TRUE(source.is_created());
        EXPECT_EQ(source.get_source_id(), id);
    }

    // Test 4: state and buffer id of a source that was never created
    {
        sound_source source;
        EXPECT_EQ(source.get_state(), sound_state::initial);
        EXPECT_EQ(source.get_buffer_id(), 0);
    }
}

TEST_F(SoundSourceTests, StateTransitions)
{
    std::string filename = (test_audio_files::s_test_sub_dir1 / "test1.wav").string();
    sound_buffer buffer;
    ASSERT_TRUE(buffer.load_from_file(filename));

    // Test 1: a looping source keeps playing, so play and a second play stay a success
    {
        sound_source source;
        ASSERT_TRUE(source.attach_buffer(buffer));
        ASSERT_TRUE(source.set_looping(true));

        ASSERT_TRUE(source.play());
        EXPECT_TRUE(source.is_playing());
        EXPECT_TRUE(source.play());
        EXPECT_TRUE(source.is_playing());
    }

    // Test 2: pause twice, then stop twice
    {
        sound_source source;
        ASSERT_TRUE(source.attach_buffer(buffer));
        ASSERT_TRUE(source.set_looping(true));
        ASSERT_TRUE(source.play());

        ASSERT_TRUE(source.pause());
        EXPECT_TRUE(source.is_paused());
        EXPECT_TRUE(source.pause());
        EXPECT_TRUE(source.is_paused());

        ASSERT_TRUE(source.stop());
        EXPECT_TRUE(source.is_stopped());
        EXPECT_TRUE(source.stop());
        EXPECT_TRUE(source.is_stopped());
    }

    // Test 3: stop on a source that never played is a success
    {
        sound_source source;
        ASSERT_TRUE(source.create());

        EXPECT_TRUE(source.stop());
        EXPECT_EQ(source.get_state(), sound_state::initial);
    }

    // Test 4: destroy and detach stop a source that is playing or paused
    {
        sound_source source;
        ASSERT_TRUE(source.attach_buffer(buffer));
        ASSERT_TRUE(source.set_looping(true));
        ASSERT_TRUE(source.play());
        ASSERT_TRUE(source.detach_buffer());
        EXPECT_EQ(source.get_buffer_id(), 0);

        ASSERT_TRUE(source.attach_buffer(buffer));
        ASSERT_TRUE(source.play());
        ASSERT_TRUE(source.pause());
        ASSERT_TRUE(source.detach_buffer());

        ASSERT_TRUE(source.attach_buffer(buffer));
        ASSERT_TRUE(source.play());
        ASSERT_TRUE(source.pause());
        ASSERT_TRUE(source.destroy());
        EXPECT_FALSE(source.is_created());
    }

    // Test 5: attaching a second buffer replaces the first
    {
        sound_buffer other;
        ASSERT_TRUE(other.load_from_file((test_audio_files::s_test_sub_dir1 / "test2.wav").string()));
        sound_source source;

        ASSERT_TRUE(source.attach_buffer(buffer));
        ASSERT_TRUE(source.attach_buffer(other));
        EXPECT_EQ(source.get_buffer_id(), other.get_buffer_id());
    }
}

//==============================================================================
//                SoundSourceTests - OpenAL failure injection
//==============================================================================

TEST_F(SoundSourceTests, SetterFailures)
{
    // Test 1: a failed setter returns an OpenAL error and keeps the old value
    {
        sound_source source;
        ASSERT_TRUE(source.create());

        {
            fail_point_guard guard(fail_point::al_get_error, 1);
            auto r = source.set_volume(0.5f);
            ASSERT_FALSE(r);
            EXPECT_EQ(r.error().code, error_code::openal_error);
            EXPECT_FLOAT_EQ(source.get_volume(), 1.0f);
        }
        {
            fail_point_guard guard(fail_point::al_get_error, 1);
            auto r = source.set_pitch(2.0f);
            ASSERT_FALSE(r);
            EXPECT_EQ(r.error().code, error_code::openal_error);
            EXPECT_FLOAT_EQ(source.get_pitch(), 1.0f);
        }
        {
            fail_point_guard guard(fail_point::al_get_error, 1);
            auto r = source.set_position(vec3(1.0f, 2.0f, 3.0f));
            ASSERT_FALSE(r);
            EXPECT_EQ(r.error().code, error_code::openal_error);
            EXPECT_FLOAT_EQ(source.get_position().x, 0.0f);
        }
        {
            fail_point_guard guard(fail_point::al_get_error, 1);
            auto r = source.set_velocity(vec3(1.0f, 2.0f, 3.0f));
            ASSERT_FALSE(r);
            EXPECT_EQ(r.error().code, error_code::openal_error);
            EXPECT_FLOAT_EQ(source.get_velocity().x, 0.0f);
        }
        {
            fail_point_guard guard(fail_point::al_get_error, 1);
            auto r = source.set_looping(true);
            ASSERT_FALSE(r);
            EXPECT_EQ(r.error().code, error_code::openal_error);
            EXPECT_FALSE(source.is_looping());
        }
    }

    // Test 2: a failed state or buffer query gives the neutral value
    {
        std::string filename = (test_audio_files::s_test_sub_dir1 / "test1.wav").string();
        sound_buffer buffer;
        ASSERT_TRUE(buffer.load_from_file(filename));
        sound_source source;
        ASSERT_TRUE(source.attach_buffer(buffer));
        ASSERT_TRUE(source.set_looping(true));
        ASSERT_TRUE(source.play());

        {
            fail_point_guard guard(fail_point::al_get_error, 1);
            EXPECT_EQ(source.get_state(), sound_state::initial);
        }
        {
            fail_point_guard guard(fail_point::al_get_error, 1);
            EXPECT_EQ(source.get_buffer_id(), 0);
        }
        EXPECT_EQ(source.get_buffer_id(), buffer.get_buffer_id());
    }
}

TEST_F(SoundSourceTests, LifecycleFailures)
{
    std::string filename = (test_audio_files::s_test_sub_dir1 / "test1.wav").string();
    sound_buffer buffer;
    ASSERT_TRUE(buffer.load_from_file(filename));

    // Test 1: create fails at the generate step and at each property it sets
    {
        int failed_runs = count_failed_runs([](int nth_call)
        {
            sound_source source;
            fail_point_guard guard(fail_point::al_get_error, nth_call);
            return source.create().has_value();
        });
        EXPECT_EQ(failed_runs, 4);
    }

    // Test 2: attach on a source that isn't created yet fails when creating it fails
    {
        sound_source source;
        fail_point_guard guard(fail_point::al_get_error, 1);

        auto r = source.attach_buffer(buffer);

        ASSERT_FALSE(r);
        EXPECT_EQ(r.error().code, error_code::openal_error);
    }

    // Test 3: attach fails at the detach of the old buffer or at the new attach
    {
        sound_buffer other;
        ASSERT_TRUE(other.load_from_file((test_audio_files::s_test_sub_dir1 / "test2.wav").string()));

        int failed_runs = count_failed_runs([&](int nth_call)
        {
            sound_source source;
            if (!source.attach_buffer(buffer)) return false;
            fail_point_guard guard(fail_point::al_get_error, nth_call);
            return source.attach_buffer(other).has_value();
        });
        EXPECT_GE(failed_runs, 2);
    }

    // Test 4: play, pause and stop each report a failed OpenAL call
    {
        int play_failures = count_failed_runs([&](int nth_call)
        {
            sound_source source;
            if (!source.attach_buffer(buffer)) return false;
            fail_point_guard guard(fail_point::al_get_error, nth_call);
            return source.play().has_value();
        });
        EXPECT_GE(play_failures, 1);

        int pause_failures = count_failed_runs([&](int nth_call)
        {
            sound_source source;
            if (!source.attach_buffer(buffer) || !source.set_looping(true) || !source.play()) return false;
            fail_point_guard guard(fail_point::al_get_error, nth_call);
            return source.pause().has_value();
        });
        EXPECT_GE(pause_failures, 1);

        int stop_failures = count_failed_runs([&](int nth_call)
        {
            sound_source source;
            if (!source.attach_buffer(buffer) || !source.set_looping(true) || !source.play()) return false;
            fail_point_guard guard(fail_point::al_get_error, nth_call);
            return source.stop().has_value();
        });
        EXPECT_GE(stop_failures, 1);
    }

    // Test 5: detach reports a failed attach call and still tries to stop a playing source
    {
        int failed_runs = count_failed_runs([&](int nth_call)
        {
            sound_source source;
            if (!source.attach_buffer(buffer) || !source.set_looping(true) || !source.play()) return false;
            fail_point_guard guard(fail_point::al_get_error, nth_call);
            return source.detach_buffer().has_value();
        });
        EXPECT_GE(failed_runs, 1);
    }

    // Test 6: destroy always resets the source, and reports only the failed delete
    {
        int failed_runs = count_failed_runs([&](int nth_call)
        {
            sound_source source;
            if (!source.attach_buffer(buffer) || !source.set_looping(true) || !source.play()) return false;
            fail_point_guard guard(fail_point::al_get_error, nth_call);
            bool destroyed = source.destroy().has_value();
            EXPECT_FALSE(source.is_created());
            EXPECT_EQ(source.get_source_id(), 0);
            return destroyed;
        });
        EXPECT_EQ(failed_runs, 1);
    }

    // Test 7: a failing destroy inside the destructor and move assignment is only logged
    {
        for (int nth_call = 1; nth_call <= MAX_CALLS; ++nth_call)
        {
            SCOPED_TRACE(nth_call);
            {
                sound_source source;
                ASSERT_TRUE(source.attach_buffer(buffer));
                ASSERT_TRUE(source.set_looping(true));
                ASSERT_TRUE(source.play());
                arm_fail_point(fail_point::al_get_error, nth_call);
            }
            disarm_fail_points();

            sound_source target;
            sound_source other;
            ASSERT_TRUE(target.attach_buffer(buffer));
            ASSERT_TRUE(target.set_looping(true));
            ASSERT_TRUE(target.play());
            ASSERT_TRUE(other.create());
            ALuint other_id = other.get_source_id();
            {
                fail_point_guard guard(fail_point::al_get_error, nth_call);
                target = std::move(other);
            }
            EXPECT_EQ(target.get_source_id(), other_id);
        }
    }
}
