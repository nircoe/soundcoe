#include <soundcoe/core/audio_context.hpp>
#include <AL/alc.h>
#include <core/fail_point.hpp>
#include <gtest/gtest.h>
#include <testcoe.hpp>
#include <utils/test_fail_points.hpp>
#include <string_view>

using namespace soundcoe;
using namespace soundcoe::internal;

//==============================================================================
//       AudioContextTests - audio_context singleton and initialization tests
//==============================================================================

TESTCOE_DESCRIBE_SUITE(AudioContextTests, "AudioContext singleton and initialization tests");

class AudioContextTests : public ::testing::Test
{
protected:
    audio_context m_audio_context;

    void SetUp() override { ASSERT_TRUE(m_audio_context.initialize()); }

    void TearDown() override { static_cast<void>(m_audio_context.shutdown()); }
};

TEST_F(AudioContextTests, InitializationAndShutdown)
{
    // Test 1: device and context exist after initialize
    {
        EXPECT_TRUE(m_audio_context.is_initialized());

        EXPECT_NE(m_audio_context.get_device(), nullptr);
        EXPECT_NE(m_audio_context.get_context(), nullptr);
    }

    // Test 2: shutdown can be called repeatedly
    {
        EXPECT_TRUE(m_audio_context.shutdown());
        EXPECT_TRUE(m_audio_context.shutdown());
        EXPECT_TRUE(m_audio_context.shutdown());

        EXPECT_FALSE(m_audio_context.is_initialized());
    }
}

TEST_F(AudioContextTests, Reinitialize)
{
    // Test 1: initializing again while current is a no-op
    {
        ALCdevice *device = m_audio_context.get_device();
        ALCcontext *context = m_audio_context.get_context();

        EXPECT_TRUE(m_audio_context.initialize());
        EXPECT_EQ(m_audio_context.get_device(), device);
        EXPECT_EQ(m_audio_context.get_context(), context);
    }

    // Test 2: initializing after the context lost its current status makes it current again
    {
        ALCcontext *context = m_audio_context.get_context();
        ASSERT_TRUE(alcMakeContextCurrent(nullptr));
        ASSERT_NE(alcGetCurrentContext(), context);

        EXPECT_TRUE(m_audio_context.initialize());
        EXPECT_EQ(alcGetCurrentContext(), context);
        EXPECT_TRUE(m_audio_context.is_initialized());
    }
}

//==============================================================================
//               AudioContextFailureTests - failure path tests
//==============================================================================

TESTCOE_DESCRIBE_SUITE(AudioContextFailureTests, "AudioContext failure path tests");

class AudioContextFailureTests : public ::testing::Test
{
protected:
    audio_context m_audio_context;

    void TearDown() override
    {
        disarm_fail_points();
        static_cast<void>(m_audio_context.shutdown());
    }
};

TEST_F(AudioContextFailureTests, InitializeFailures)
{
    // Test 1: an unknown device name fails and leaves the context uninitialized
    {
        auto r = m_audio_context.initialize("no such device");

        ASSERT_FALSE(r);
        EXPECT_EQ(r.error().code, error_code::alc_error);
        EXPECT_FALSE(m_audio_context.is_initialized());
        EXPECT_EQ(m_audio_context.get_device(), nullptr);
#ifndef __EMSCRIPTEN__
        // Web sets no ALC error for an unknown name
        EXPECT_NE(r.error().message.find("ALC_INVALID_VALUE"), std::string::npos);
#endif
    }

    // Test 2: a failed device open reports the open operation
    {
        fail_point_guard guard("Open Audio Device", 1);

        auto r = m_audio_context.initialize();

        ASSERT_FALSE(r);
        EXPECT_EQ(r.error().code, error_code::alc_error);
        EXPECT_NE(r.error().message.find("Open Audio Device"), std::string::npos);
        EXPECT_FALSE(m_audio_context.is_initialized());
    }

    // Test 3: a failed context create closes the device
    {
        fail_point_guard guard("Create Audio Context", 1);
        arm_fail_point("Close Device After Context Failure", 1);

        auto r = m_audio_context.initialize();

        ASSERT_FALSE(r);
        EXPECT_NE(r.error().message.find("Create Audio Context"), std::string::npos);
        EXPECT_FALSE(is_armed("Close Device After Context Failure"));
        EXPECT_EQ(m_audio_context.get_device(), nullptr);
        EXPECT_EQ(m_audio_context.get_context(), nullptr);
        EXPECT_FALSE(m_audio_context.is_initialized());
    }

    // Test 4: a failed make current destroys the context and closes the device
    {
        fail_point_guard guard("Make Context Current", 1);
        arm_fail_point("Destroy Context After Activation Failure", 1);
        arm_fail_point("Close Device After Activation Failure", 1);

        auto r = m_audio_context.initialize();

        ASSERT_FALSE(r);
        EXPECT_NE(r.error().message.find("Make Context Current"), std::string::npos);
        EXPECT_FALSE(is_armed("Destroy Context After Activation Failure"));
        EXPECT_FALSE(is_armed("Close Device After Activation Failure"));
        EXPECT_EQ(m_audio_context.get_device(), nullptr);
        EXPECT_EQ(m_audio_context.get_context(), nullptr);
        EXPECT_FALSE(m_audio_context.is_initialized());
    }

    // Test 5: the context initializes again after the failures
    {
        EXPECT_TRUE(m_audio_context.initialize());
        EXPECT_TRUE(m_audio_context.is_initialized());
    }

    // Test 6: a failed current context query makes the context current again
    {
        fail_point_guard guard("Get Current Context", 1);

        EXPECT_TRUE(m_audio_context.initialize());
        EXPECT_FALSE(is_armed("Get Current Context"));
        EXPECT_EQ(alcGetCurrentContext(), m_audio_context.get_context());
    }

    // Test 7: a failed re-activation leaves the context uninitialized
    {
        ASSERT_TRUE(alcMakeContextCurrent(nullptr));
        fail_point_guard guard("Make Context Current", 1);

        EXPECT_FALSE(m_audio_context.initialize());
        EXPECT_FALSE(m_audio_context.is_initialized());
    }
}

TEST_F(AudioContextFailureTests, ShutdownFailures)
{
    // Test 1: a failed make current null is reported and the context is still torn down
    {
        ASSERT_TRUE(m_audio_context.initialize());
        fail_point_guard guard("Make Context Current NULL", 1);

        auto r = m_audio_context.shutdown();

        ASSERT_FALSE(r);
        EXPECT_NE(r.error().message.find("Make Context Current NULL"), std::string::npos);
        EXPECT_FALSE(m_audio_context.is_initialized());
        EXPECT_EQ(m_audio_context.get_device(), nullptr);
        EXPECT_EQ(m_audio_context.get_context(), nullptr);
    }

    // Test 2: a failed device close is reported
    {
        ASSERT_TRUE(m_audio_context.initialize());
        fail_point_guard guard("Close Device", 1);

        auto r = m_audio_context.shutdown();

        ASSERT_FALSE(r);
        EXPECT_NE(r.error().message.find("Close Device"), std::string::npos);
        EXPECT_FALSE(m_audio_context.is_initialized());
    }

    // Test 3: a failed context destroy is reported
    {
        ASSERT_TRUE(m_audio_context.initialize());
        fail_point_guard guard("Destroy Context", 1);

        auto r = m_audio_context.shutdown();

        ASSERT_FALSE(r);
        EXPECT_NE(r.error().message.find("Destroy Context"), std::string::npos);
        EXPECT_FALSE(m_audio_context.is_initialized());
    }

    // Test 4: a first error is kept when a later step fails too
    {
        ASSERT_TRUE(m_audio_context.initialize());
        fail_point_guard make_current_guard("Make Context Current NULL", 1);
        arm_fail_point("Destroy Context", 1);

        auto r = m_audio_context.shutdown();

        ASSERT_FALSE(r);
        EXPECT_NE(r.error().message.find("Make Context Current NULL"), std::string::npos);
    }
}

TEST_F(AudioContextFailureTests, EveryPoint)
{
    // Test 1: failing any ALC call reachable from initialize and shutdown is reported, and a new initialize still works
    {
        const std::string_view points[] = {
            "Open Audio Device",         "Create Audio Context", "Make Context Current",
            "Make Context Current NULL", "Destroy Context",      "Close Device",
        };

        for (std::string_view point : points)
        {
            SCOPED_TRACE(point);
            fail_point_guard guard(point, 1);
            audio_context context;
            bool ok = context.initialize().has_value();
            ok &= context.shutdown().has_value();

            EXPECT_FALSE(ok);
        }

        EXPECT_TRUE(m_audio_context.initialize());
    }
}
