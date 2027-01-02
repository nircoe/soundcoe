#include <soundcoe/core/audio_context.hpp>
#include <soundcoe/core/error.hpp>
#include <AL/alc.h>
#include <core/fail_point.hpp>
#include <gtest/gtest.h>
#include <testcoe.hpp>
#include <utils/test_fail_points.hpp>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

using namespace soundcoe;
using namespace soundcoe::internal;

//==============================================================================
//            AudioContextTests - audio_context creation and ownership
//==============================================================================

TESTCOE_DESCRIBE_SUITE(AudioContextTests, "AudioContext creation and ownership tests");

class AudioContextTests : public ::testing::Test
{
protected:
    std::optional<audio_context> m_audio_context;

    void SetUp() override
    {
        auto context = audio_context::create(64);
        ASSERT_TRUE(context);
        m_audio_context.emplace(std::move(*context));
    }

    void TearDown() override { disarm_fail_points(); }
};

TEST_F(AudioContextTests, Creation)
{
    // Test 1: create opens a device and makes its context current
    {
        EXPECT_NE(m_audio_context->get_device(), nullptr);
        EXPECT_NE(m_audio_context->get_context(), nullptr);
        EXPECT_EQ(alcGetCurrentContext(), m_audio_context->get_context());
    }

    // Test 2: a current context is invalid_state, with no device opened and the context left current
    {
        fail_point_guard guard("Open Audio Device", 1);

        auto r = audio_context::create(64);

        ASSERT_FALSE(r);
        EXPECT_EQ(r.error().code, error_code::invalid_state);
        EXPECT_TRUE(is_armed("Open Audio Device"));
        EXPECT_EQ(alcGetCurrentContext(), m_audio_context->get_context());
    }
}

TEST_F(AudioContextTests, Move)
{
    // Test 1: the context stays current and is destroyed once
    {
        ALCdevice *device = m_audio_context->get_device();
        ALCcontext *context = m_audio_context->get_context();
        fail_point_guard guard("Destroy Context", 2);

        {
            audio_context moved(std::move(*m_audio_context));

            EXPECT_EQ(moved.get_device(), device);
            EXPECT_EQ(moved.get_context(), context);
            EXPECT_EQ(m_audio_context->get_device(), nullptr);
            EXPECT_EQ(m_audio_context->get_context(), nullptr);

            m_audio_context.reset();
            EXPECT_EQ(alcGetCurrentContext(), context);
        }

        EXPECT_EQ(alcGetCurrentContext(), nullptr);
        // Fires only if this is the second destroy
        EXPECT_TRUE(should_fail("Destroy Context"));
    }
}

#ifndef __EMSCRIPTEN__
// Web has no source limit to ask for
TEST_F(AudioContextTests, MonoSources)
{
    // Test 1: more sources than the OpenAL Soft default of 256 are granted
    {
        m_audio_context.reset();
        auto context = audio_context::create(300);
        ASSERT_TRUE(context);

        ALCint mono_sources = 0;
        alcGetIntegerv(context->get_device(), ALC_MONO_SOURCES, 1, &mono_sources);

        EXPECT_GE(mono_sources, 300);
    }
}
#endif

//==============================================================================
//               AudioContextFailureTests - failure path tests
//==============================================================================

TESTCOE_DESCRIBE_SUITE(AudioContextFailureTests, "AudioContext failure path tests");

class AudioContextFailureTests : public ::testing::Test
{
protected:
    void TearDown() override { disarm_fail_points(); }
};

// should_fail() in these tests is true when the armed point was already called once, so the real call ran

TEST_F(AudioContextFailureTests, CreateFailures)
{
    // Test 1: an unknown device name fails
    {
        auto r = audio_context::create(64, "no such device");

        ASSERT_FALSE(r);
        EXPECT_EQ(r.error().code, error_code::alc_error);
#ifndef __EMSCRIPTEN__
        // Web sets no ALC error for an unknown name
        EXPECT_NE(r.error().message.find("ALC_INVALID_VALUE"), std::string::npos);
#endif
    }

    // Test 2: a failed device open reports the open operation
    {
        fail_point_guard guard("Open Audio Device", 1);

        auto r = audio_context::create(64);

        ASSERT_FALSE(r);
        EXPECT_EQ(r.error().code, error_code::alc_error);
        EXPECT_NE(r.error().message.find("Open Audio Device"), std::string::npos);
        EXPECT_EQ(alcGetCurrentContext(), nullptr);
    }

    // Test 3: a failed context create closes the device
    {
        fail_point_guard guard("Create Audio Context", 1);
        arm_fail_point("Close Device", 2);

        auto r = audio_context::create(64);

        ASSERT_FALSE(r);
        EXPECT_NE(r.error().message.find("Create Audio Context"), std::string::npos);
        EXPECT_TRUE(should_fail("Close Device"));
        EXPECT_EQ(alcGetCurrentContext(), nullptr);
    }

    // Test 4: a failed make current destroys the context and closes the device
    {
        fail_point_guard guard("Make Context Current", 1);
        arm_fail_point("Destroy Context", 2);
        arm_fail_point("Close Device", 2);

        auto r = audio_context::create(64);

        ASSERT_FALSE(r);
        EXPECT_NE(r.error().message.find("Make Context Current"), std::string::npos);
        EXPECT_TRUE(should_fail("Destroy Context"));
        EXPECT_TRUE(should_fail("Close Device"));
        EXPECT_EQ(alcGetCurrentContext(), nullptr);
    }
}

TEST_F(AudioContextFailureTests, DestructorFailures)
{
    // Test 1: a failed make current null still destroys the context and closes the device
    {
        ALCdevice *device = nullptr;
        ALCcontext *context = nullptr;
        {
            auto r = audio_context::create(64);
            ASSERT_TRUE(r);
            device = r->get_device();
            context = r->get_context();

            arm_fail_point("Make Context Current NULL", 1);
            arm_fail_point("Destroy Context", 2);
            arm_fail_point("Close Device", 2);
        }

        EXPECT_FALSE(is_armed("Make Context Current NULL"));
        EXPECT_TRUE(should_fail("Destroy Context"));
        EXPECT_TRUE(should_fail("Close Device"));

        // Web can't destroy a current context, so it is left over here
        if (alcGetCurrentContext())
        {
            alcMakeContextCurrent(nullptr);
            alcDestroyContext(context);
            alcCloseDevice(device);
        }
        disarm_fail_points();
    }

    // Test 2: a failed context destroy still closes the device
    {
        {
            auto r = audio_context::create(64);
            ASSERT_TRUE(r);

            arm_fail_point("Destroy Context", 1);
            arm_fail_point("Close Device", 2);
        }

        EXPECT_FALSE(is_armed("Destroy Context"));
        EXPECT_TRUE(should_fail("Close Device"));
        disarm_fail_points();
    }

    // Test 3: a failed device close leaves no context current
    {
        {
            auto r = audio_context::create(64);
            ASSERT_TRUE(r);

            arm_fail_point("Close Device", 1);
        }

        EXPECT_FALSE(is_armed("Close Device"));
        EXPECT_EQ(alcGetCurrentContext(), nullptr);
    }
}

TEST_F(AudioContextFailureTests, EveryPoint)
{
    // Test 1: failing any ALC call reachable from create is reported, and a new create still works
    {
        const std::string_view points[] = {
            "Get Current Context",
            "Open Audio Device",
            "Create Audio Context",
            "Make Context Current",
        };

        for (std::string_view point : points)
        {
            SCOPED_TRACE(point);
            fail_point_guard guard(point, 1);

            EXPECT_FALSE(audio_context::create(64));
        }

        EXPECT_TRUE(audio_context::create(64));
    }
}
