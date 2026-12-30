#include <soundcoe/core/audio_context.hpp>
#include <soundcoe/core/error.hpp>
#include <soundcoe/core/types.hpp>
#include <soundcoe/resources/sound_buffer.hpp>
#include <soundcoe/resources/sound_source.hpp>
#include <AL/al.h>
#include <core/fail_point.hpp>
#include <gtest/gtest.h>
#include <testcoe.hpp>
#include <utils/test_audio_files.hpp>
#include <utils/test_buffers.hpp>
#include <utils/test_fail_points.hpp>
#include <algorithm>
#include <expected>
#include <initializer_list>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

using namespace soundcoe;
using namespace soundcoe::internal;

//==============================================================================
//        SoundSourceTests - sound_source playback and properties tests
//==============================================================================

namespace
{
    // Relies on OpenAL-Soft giving sources small ids.
    std::vector<ALuint> live_sources()
    {
        std::vector<ALuint> sources;
        for (ALuint id = 1; id <= 256; ++id)
            if (alIsSource(id)) sources.push_back(id);
        return sources;
    }
} // namespace

TESTCOE_DESCRIBE_SUITE(SoundSourceTests, "SoundSource playback and properties tests");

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
        ASSERT_TRUE(load_file(buffer, filename));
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
        ASSERT_TRUE(load_file(buffer, filename));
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
    ASSERT_TRUE(load_file(buffer, filename));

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
        ASSERT_TRUE(load_file(other, (test_audio_files::s_test_sub_dir1 / "test2.wav").string()));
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
            fail_point_guard guard("Set Volume", 1);
            auto r = source.set_volume(0.5f);
            ASSERT_FALSE(r);
            EXPECT_EQ(r.error().code, error_code::openal_error);
            EXPECT_FLOAT_EQ(source.get_volume(), 1.0f);
        }
        {
            fail_point_guard guard("Set Pitch", 1);
            auto r = source.set_pitch(2.0f);
            ASSERT_FALSE(r);
            EXPECT_EQ(r.error().code, error_code::openal_error);
            EXPECT_FLOAT_EQ(source.get_pitch(), 1.0f);
        }
        {
            fail_point_guard guard("Set Position", 1);
            auto r = source.set_position(vec3(1.0f, 2.0f, 3.0f));
            ASSERT_FALSE(r);
            EXPECT_EQ(r.error().code, error_code::openal_error);
            EXPECT_FLOAT_EQ(source.get_position().x, 0.0f);
        }
        {
            fail_point_guard guard("Set Velocity", 1);
            auto r = source.set_velocity(vec3(1.0f, 2.0f, 3.0f));
            ASSERT_FALSE(r);
            EXPECT_EQ(r.error().code, error_code::openal_error);
            EXPECT_FLOAT_EQ(source.get_velocity().x, 0.0f);
        }
        {
            fail_point_guard guard("Set Looping", 1);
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
        ASSERT_TRUE(load_file(buffer, filename));
        sound_source source;
        ASSERT_TRUE(source.attach_buffer(buffer));
        ASSERT_TRUE(source.set_looping(true));
        ASSERT_TRUE(source.play());

        {
            fail_point_guard guard("Get Source State", 1);
            EXPECT_EQ(source.get_state(), sound_state::initial);
        }
        {
            fail_point_guard guard("Get Buffer Id", 1);
            EXPECT_EQ(source.get_buffer_id(), 0);
        }
        EXPECT_EQ(source.get_buffer_id(), buffer.get_buffer_id());
    }
}

TEST_F(SoundSourceTests, LifecycleFailures)
{
    std::string filename = (test_audio_files::s_test_sub_dir1 / "test1.wav").string();
    sound_buffer buffer;
    ASSERT_TRUE(load_file(buffer, filename));
    // The calls a destroy makes on a playing source
    const char *destroy_points[] = {"Get Source State", "Stop Source", "Detach Buffer from Source", "Delete Source"};

    // Test 1: create fails at the generate step and at each property it sets
    {
        for (const char *point : {"Generate Source", "Set Volume", "Set Pitch", "Set Looping"})
        {
            SCOPED_TRACE(point);
            sound_source source;
            fail_point_guard guard(point, 1);
            EXPECT_FALSE(source.create());
        }
    }

    // Test 2: attach on a source that isn't created yet fails when creating it fails
    {
        sound_source source;
        fail_point_guard guard("Generate Source", 1);

        auto r = source.attach_buffer(buffer);

        ASSERT_FALSE(r);
        EXPECT_EQ(r.error().code, error_code::openal_error);
    }

    // Test 3: attach fails at the old buffer query, at its detach or at the new attach
    {
        sound_buffer other;
        ASSERT_TRUE(load_file(other, (test_audio_files::s_test_sub_dir1 / "test2.wav").string()));

        for (const char *point : {"Get Attached Buffer", "Detach Buffer from Source", "Attach Buffer to Source"})
        {
            SCOPED_TRACE(point);
            sound_source source;
            ASSERT_TRUE(source.attach_buffer(buffer));
            fail_point_guard guard(point, 1);
            EXPECT_FALSE(source.attach_buffer(other));
        }
    }

    // Test 4: play, pause and stop each report a failed OpenAL call
    {
        sound_source source;
        ASSERT_TRUE(source.attach_buffer(buffer));
        ASSERT_TRUE(source.set_looping(true));
        {
            fail_point_guard guard("Play Source", 1);
            EXPECT_FALSE(source.play());
        }
        ASSERT_TRUE(source.play());
        {
            fail_point_guard guard("Pause Source", 1);
            EXPECT_FALSE(source.pause());
        }
        {
            fail_point_guard guard("Stop Source", 1);
            EXPECT_FALSE(source.stop());
        }
    }

    // Test 5: detach reports a failed detach call and still stops a playing source
    {
        sound_source source;
        ASSERT_TRUE(source.attach_buffer(buffer));
        ASSERT_TRUE(source.set_looping(true));
        ASSERT_TRUE(source.play());

        fail_point_guard guard("Detach Buffer from Source", 1);
        EXPECT_FALSE(source.detach_buffer());
        EXPECT_TRUE(source.is_stopped());
    }

    // Test 6: destroy always resets the source, and reports only the failed delete
    {
        for (const char *point : destroy_points)
        {
            SCOPED_TRACE(point);
            sound_source source;
            ASSERT_TRUE(source.attach_buffer(buffer));
            ASSERT_TRUE(source.set_looping(true));
            ASSERT_TRUE(source.play());

            fail_point_guard guard(point, 1);
            EXPECT_EQ(source.destroy().has_value(), std::string_view(point) != "Delete Source");
            EXPECT_FALSE(source.is_created());
            EXPECT_EQ(source.get_source_id(), 0);
        }
    }

    // Test 7: a failing destroy inside the destructor and move assignment is only logged
    {
        for (const char *point : destroy_points)
        {
            SCOPED_TRACE(point);
            {
                sound_source source;
                ASSERT_TRUE(source.attach_buffer(buffer));
                ASSERT_TRUE(source.set_looping(true));
                ASSERT_TRUE(source.play());
                arm_fail_point(point, 1);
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
                fail_point_guard guard(point, 1);
                target = std::move(other);
            }
            EXPECT_EQ(target.get_source_id(), other_id);
        }
    }

    // Test 8: an earlier OpenAL error fails the generate check, and the new source is deleted
    {
        const auto old_sources = live_sources();
        sound_source source;
        alSourcei(999999, AL_BUFFER, 0);

        auto r = source.create();

        ASSERT_FALSE(r);
        EXPECT_NE(r.error().message.find("Generate Source"), std::string::npos);
        EXPECT_FALSE(source.is_created());
        EXPECT_EQ(source.get_source_id(), 0);
        EXPECT_EQ(live_sources(), old_sources);
    }

    // Test 9: a failed delete after a failed generate check keeps the generate error
    {
        const auto old_sources = live_sources();
        sound_source source;
        fail_point_guard guard("Delete Unchecked Source", 1);
        alSourcei(999999, AL_BUFFER, 0);

        auto r = source.create();

        ASSERT_FALSE(r);
        EXPECT_NE(r.error().message.find("Generate Source"), std::string::npos);
        EXPECT_FALSE(is_armed("Delete Unchecked Source"));
        // Web keeps sources after the device closes
        for (ALuint id : live_sources())
            if (std::ranges::find(old_sources, id) == old_sources.end()) alDeleteSources(1, &id);
    }
}
