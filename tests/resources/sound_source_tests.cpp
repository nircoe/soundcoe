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
#include <initializer_list>
#include <optional>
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
    std::optional<audio_context> m_audio_context;

protected:
    void SetUp() override
    {
        test_audio_files::create_test_files();
        auto context = audio_context::create(64);
        ASSERT_TRUE(context);
        m_audio_context.emplace(std::move(*context));
    }

    static void SetUpTestSuite() { test_audio_files::create_test_files(); }
    static void TearDownTestSuite() { test_audio_files::cleanup(); }
};

TEST_F(SoundSourceTests, Properties)
{
    // Test 1: a new source has the default properties
    {
        auto source = sound_source::create();
        ASSERT_TRUE(source);

        EXPECT_NE(source->get_source_id(), 0);
        EXPECT_EQ(source->get_volume(), 1.0f);
        EXPECT_EQ(source->get_pitch(), 1.0f);
        EXPECT_FALSE(source->is_looping());

        ALfloat gain = 0.0f;
        ALfloat pitch = 0.0f;
        ALint looping = AL_TRUE;
        alGetSourcef(source->get_source_id(), AL_GAIN, &gain);
        alGetSourcef(source->get_source_id(), AL_PITCH, &pitch);
        alGetSourcei(source->get_source_id(), AL_LOOPING, &looping);
        EXPECT_EQ(gain, 1.0f);
        EXPECT_EQ(pitch, 1.0f);
        EXPECT_EQ(looping, AL_FALSE);
    }

    // Test 2: setters and getters
    {
        auto source = sound_source::create();
        ASSERT_TRUE(source);

        EXPECT_TRUE(source->set_volume(0.5f));
        EXPECT_FLOAT_EQ(source->get_volume(), 0.5f);

        EXPECT_TRUE(source->set_pitch(1.5f));
        EXPECT_FLOAT_EQ(source->get_pitch(), 1.5f);

        vec3 pos(1.0f, 2.0f, 3.0f);
        EXPECT_TRUE(source->set_position(pos));
        EXPECT_EQ(source->get_position().x, pos.x);
        EXPECT_EQ(source->get_position().y, pos.y);
        EXPECT_EQ(source->get_position().z, pos.z);

        EXPECT_TRUE(source->set_looping(true));
        EXPECT_TRUE(source->is_looping());
    }
}

TEST_F(SoundSourceTests, Playback)
{
    // Test 1: attach, play, pause, stop and detach
    {
        std::string filename = (test_audio_files::s_test_sub_dir1 / "test1.wav").string();
        auto buffer = load_file(filename);
        ASSERT_TRUE(buffer);
        auto source = sound_source::create();
        ASSERT_TRUE(source);

        EXPECT_TRUE(source->attach_buffer(*buffer));
        EXPECT_EQ(source->get_buffer_id(), buffer->get_buffer_id());

        EXPECT_TRUE(source->play());
        EXPECT_TRUE(source->pause());
        EXPECT_TRUE(source->stop());
        EXPECT_TRUE(source->is_stopped());

        EXPECT_TRUE(source->detach_buffer());
        EXPECT_EQ(source->get_buffer_id(), 0);
    }

    // Test 2: state after play and stop
    {
        std::string filename = (test_audio_files::s_test_sub_dir1 / "test1.wav").string();
        auto buffer = load_file(filename);
        ASSERT_TRUE(buffer);
        auto source = sound_source::create();
        ASSERT_TRUE(source);

        ASSERT_TRUE(source->attach_buffer(*buffer));
        EXPECT_EQ(source->get_state(), sound_state::initial);
        EXPECT_FALSE(source->is_stopped());

        ASSERT_TRUE(source->play());
        sound_state state = source->get_state();
        EXPECT_TRUE(state == sound_state::playing || state == sound_state::stopped);

        ASSERT_TRUE(source->stop());
        EXPECT_EQ(source->get_state(), sound_state::stopped);
    }
}

TEST_F(SoundSourceTests, Destruction)
{
    // Test 1: the destructor deletes the source
    {
        ALuint id = 0;
        {
            auto source = sound_source::create();
            ASSERT_TRUE(source);
            id = source->get_source_id();
        }
        EXPECT_FALSE(alIsSource(id));
    }

    // Test 2: a moved-from source makes no OpenAL calls when destroyed
    {
        auto source = sound_source::create();
        ASSERT_TRUE(source);
        std::optional<sound_source> first(std::move(*source));
        sound_source second = std::move(*first);

        fail_point_guard guard("Get Source State", 1);
        arm_fail_point("Detach Buffer from Source", 1);
        arm_fail_point("Delete Source", 1);
        first.reset();

        EXPECT_TRUE(is_armed("Get Source State"));
        EXPECT_TRUE(is_armed("Detach Buffer from Source"));
        EXPECT_TRUE(is_armed("Delete Source"));
        disarm_fail_points();
    }
}

//==============================================================================
//             SoundSourceTests - moves, velocity and looping playback
//==============================================================================

TEST_F(SoundSourceTests, MovesAndAccessors)
{
    // Test 1: move construction carries every property
    {
        auto first = sound_source::create();
        ASSERT_TRUE(first);
        ASSERT_TRUE(first->set_volume(0.25f));
        ASSERT_TRUE(first->set_pitch(2.0f));
        ASSERT_TRUE(first->set_position(vec3(1.0f, 2.0f, 3.0f)));
        ASSERT_TRUE(first->set_velocity(vec3(4.0f, 5.0f, 6.0f)));
        ASSERT_TRUE(first->set_looping(true));
        ALuint id = first->get_source_id();

        sound_source second = std::move(*first);

        EXPECT_EQ(second.get_source_id(), id);
        EXPECT_FLOAT_EQ(second.get_volume(), 0.25f);
        EXPECT_FLOAT_EQ(second.get_pitch(), 2.0f);
        EXPECT_FLOAT_EQ(second.get_position().z, 3.0f);
        EXPECT_FLOAT_EQ(second.get_velocity().x, 4.0f);
        EXPECT_FLOAT_EQ(second.get_velocity().y, 5.0f);
        EXPECT_FLOAT_EQ(second.get_velocity().z, 6.0f);
        EXPECT_TRUE(second.is_looping());

        EXPECT_EQ(first->get_source_id(), 0);
        EXPECT_FLOAT_EQ(first->get_volume(), 1.0f);
        EXPECT_FLOAT_EQ(first->get_velocity().x, 0.0f);
        EXPECT_FALSE(first->is_looping());
    }
}

TEST_F(SoundSourceTests, StateTransitions)
{
    std::string filename = (test_audio_files::s_test_sub_dir1 / "test1.wav").string();
    auto buffer = load_file(filename);
    ASSERT_TRUE(buffer);

    // Test 1: a looping source keeps playing, so play and a second play stay a success
    {
        auto source = sound_source::create();
        ASSERT_TRUE(source);
        ASSERT_TRUE(source->attach_buffer(*buffer));
        ASSERT_TRUE(source->set_looping(true));

        ASSERT_TRUE(source->play());
        EXPECT_TRUE(source->is_playing());
        EXPECT_TRUE(source->play());
        EXPECT_TRUE(source->is_playing());
    }

    // Test 2: pause twice, then stop twice
    {
        auto source = sound_source::create();
        ASSERT_TRUE(source);
        ASSERT_TRUE(source->attach_buffer(*buffer));
        ASSERT_TRUE(source->set_looping(true));
        ASSERT_TRUE(source->play());

        ASSERT_TRUE(source->pause());
        EXPECT_TRUE(source->is_paused());
        EXPECT_TRUE(source->pause());
        EXPECT_TRUE(source->is_paused());

        ASSERT_TRUE(source->stop());
        EXPECT_TRUE(source->is_stopped());
        EXPECT_TRUE(source->stop());
        EXPECT_TRUE(source->is_stopped());
    }

    // Test 3: stop on a source that never played is a success
    {
        auto source = sound_source::create();
        ASSERT_TRUE(source);

        EXPECT_TRUE(source->stop());
        EXPECT_EQ(source->get_state(), sound_state::initial);
    }

    // Test 4: detach stops a source that is playing or paused
    {
        auto source = sound_source::create();
        ASSERT_TRUE(source);
        ASSERT_TRUE(source->attach_buffer(*buffer));
        ASSERT_TRUE(source->set_looping(true));
        ASSERT_TRUE(source->play());
        ASSERT_TRUE(source->detach_buffer());
        EXPECT_EQ(source->get_buffer_id(), 0);

        ASSERT_TRUE(source->attach_buffer(*buffer));
        ASSERT_TRUE(source->play());
        ASSERT_TRUE(source->pause());
        ASSERT_TRUE(source->detach_buffer());
    }

    // Test 5: attaching a second buffer replaces the first
    {
        auto other = load_file((test_audio_files::s_test_sub_dir1 / "test2.wav").string());
        ASSERT_TRUE(other);
        auto source = sound_source::create();
        ASSERT_TRUE(source);

        ASSERT_TRUE(source->attach_buffer(*buffer));
        ASSERT_TRUE(source->attach_buffer(*other));
        EXPECT_EQ(source->get_buffer_id(), other->get_buffer_id());
    }
}

//==============================================================================
//                SoundSourceTests - OpenAL failure injection
//==============================================================================

TEST_F(SoundSourceTests, SetterFailures)
{
    // Test 1: a failed setter returns an OpenAL error and keeps the old value
    {
        auto source = sound_source::create();
        ASSERT_TRUE(source);

        {
            fail_point_guard guard("Set Volume", 1);
            auto r = source->set_volume(0.5f);
            ASSERT_FALSE(r);
            EXPECT_EQ(r.error().code, error_code::openal_error);
            EXPECT_FLOAT_EQ(source->get_volume(), 1.0f);
        }
        {
            fail_point_guard guard("Set Pitch", 1);
            auto r = source->set_pitch(2.0f);
            ASSERT_FALSE(r);
            EXPECT_EQ(r.error().code, error_code::openal_error);
            EXPECT_FLOAT_EQ(source->get_pitch(), 1.0f);
        }
        {
            fail_point_guard guard("Set Position", 1);
            auto r = source->set_position(vec3(1.0f, 2.0f, 3.0f));
            ASSERT_FALSE(r);
            EXPECT_EQ(r.error().code, error_code::openal_error);
            EXPECT_FLOAT_EQ(source->get_position().x, 0.0f);
        }
        {
            fail_point_guard guard("Set Velocity", 1);
            auto r = source->set_velocity(vec3(1.0f, 2.0f, 3.0f));
            ASSERT_FALSE(r);
            EXPECT_EQ(r.error().code, error_code::openal_error);
            EXPECT_FLOAT_EQ(source->get_velocity().x, 0.0f);
        }
        {
            fail_point_guard guard("Set Looping", 1);
            auto r = source->set_looping(true);
            ASSERT_FALSE(r);
            EXPECT_EQ(r.error().code, error_code::openal_error);
            EXPECT_FALSE(source->is_looping());
        }
    }

    // Test 2: a failed state or buffer query gives the neutral value
    {
        std::string filename = (test_audio_files::s_test_sub_dir1 / "test1.wav").string();
        auto buffer = load_file(filename);
        ASSERT_TRUE(buffer);
        auto source = sound_source::create();
        ASSERT_TRUE(source);
        ASSERT_TRUE(source->attach_buffer(*buffer));
        ASSERT_TRUE(source->set_looping(true));
        ASSERT_TRUE(source->play());

        {
            fail_point_guard guard("Get Source State", 1);
            EXPECT_EQ(source->get_state(), sound_state::initial);
        }
        {
            fail_point_guard guard("Get Buffer Id", 1);
            EXPECT_EQ(source->get_buffer_id(), 0);
        }
        EXPECT_EQ(source->get_buffer_id(), buffer->get_buffer_id());
    }
}

TEST_F(SoundSourceTests, LifecycleFailures)
{
    std::string filename = (test_audio_files::s_test_sub_dir1 / "test1.wav").string();
    auto buffer = load_file(filename);
    ASSERT_TRUE(buffer);
    // The calls the destructor makes on a playing source
    const char *destroy_points[] = {"Get Source State", "Stop Source", "Detach Buffer from Source", "Delete Source"};

    // Test 1: create fails at the generate step
    {
        fail_point_guard guard("Generate Source", 1);

        auto r = sound_source::create();

        ASSERT_FALSE(r);
        EXPECT_EQ(r.error().code, error_code::openal_error);
    }

    // Test 2: attach fails at the old buffer query, at its detach or at the new attach
    {
        auto other = load_file((test_audio_files::s_test_sub_dir1 / "test2.wav").string());
        ASSERT_TRUE(other);

        for (const char *point : {"Get Attached Buffer", "Detach Buffer from Source", "Attach Buffer to Source"})
        {
            SCOPED_TRACE(point);
            auto source = sound_source::create();
            ASSERT_TRUE(source);
            ASSERT_TRUE(source->attach_buffer(*buffer));
            fail_point_guard guard(point, 1);
            EXPECT_FALSE(source->attach_buffer(*other));
        }
    }

    // Test 3: play, pause and stop each report a failed OpenAL call
    {
        auto source = sound_source::create();
        ASSERT_TRUE(source);
        ASSERT_TRUE(source->attach_buffer(*buffer));
        ASSERT_TRUE(source->set_looping(true));
        {
            fail_point_guard guard("Play Source", 1);
            EXPECT_FALSE(source->play());
        }
        ASSERT_TRUE(source->play());
        {
            fail_point_guard guard("Pause Source", 1);
            EXPECT_FALSE(source->pause());
        }
        {
            fail_point_guard guard("Stop Source", 1);
            EXPECT_FALSE(source->stop());
        }
    }

    // Test 4: detach reports a failed detach call and still stops a playing source
    {
        auto source = sound_source::create();
        ASSERT_TRUE(source);
        ASSERT_TRUE(source->attach_buffer(*buffer));
        ASSERT_TRUE(source->set_looping(true));
        ASSERT_TRUE(source->play());

        fail_point_guard guard("Detach Buffer from Source", 1);
        EXPECT_FALSE(source->detach_buffer());
        EXPECT_TRUE(source->is_stopped());
    }

    // Test 5: a failed call in the destructor is only logged, and the rest still runs
    {
        for (const char *point : destroy_points)
        {
            SCOPED_TRACE(point);
            ALuint id = 0;
            {
                auto source = sound_source::create();
                ASSERT_TRUE(source);
                ASSERT_TRUE(source->attach_buffer(*buffer));
                ASSERT_TRUE(source->set_looping(true));
                ASSERT_TRUE(source->play());
                id = source->get_source_id();
                arm_fail_point(point, 1);
            }
            EXPECT_FALSE(is_armed(point));
            disarm_fail_points();

            EXPECT_EQ(static_cast<bool>(alIsSource(id)), std::string_view(point) == "Delete Source");
            // Web keeps sources after the device closes
            if (alIsSource(id))
            {
                alSourceStop(id);
                alDeleteSources(1, &id);
            }
        }
    }

    // Test 6: an earlier OpenAL error fails the generate check, and the new source is deleted
    {
        const auto old_sources = live_sources();
        alSourcei(999999, AL_BUFFER, 0);

        auto r = sound_source::create();

        ASSERT_FALSE(r);
        EXPECT_NE(r.error().message.find("Generate Source"), std::string::npos);
        EXPECT_EQ(live_sources(), old_sources);
    }

    // Test 7: a failed delete after a failed generate check keeps the generate error
    {
        const auto old_sources = live_sources();
        fail_point_guard guard("Delete Unchecked Source", 1);
        alSourcei(999999, AL_BUFFER, 0);

        auto r = sound_source::create();

        ASSERT_FALSE(r);
        EXPECT_NE(r.error().message.find("Generate Source"), std::string::npos);
        EXPECT_FALSE(is_armed("Delete Unchecked Source"));
        // Web keeps sources after the device closes
        for (ALuint id : live_sources())
            if (std::ranges::find(old_sources, id) == old_sources.end()) alDeleteSources(1, &id);
    }
}
