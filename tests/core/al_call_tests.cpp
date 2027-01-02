#include <soundcoe/core/audio_context.hpp>
#include <AL/al.h>
#include <AL/alc.h>
#include <core/al_call.hpp>
#include <gtest/gtest.h>
#include <testcoe.hpp>
#include <utils/test_fail_points.hpp>
#include <optional>
#include <string>
#include <utility>

using namespace soundcoe;
using namespace soundcoe::internal;

//==============================================================================
//                 AlCallTests - checked OpenAL and ALC calls
//==============================================================================

TESTCOE_DESCRIBE_SUITE(AlCallTests, "checked OpenAL and ALC call tests");

class AlCallTests : public ::testing::Test
{
protected:
    std::optional<audio_context> m_audio_context;

    void SetUp() override
    {
        auto context = audio_context::create(64);
        ASSERT_TRUE(context);
        m_audio_context.emplace(std::move(*context));
    }
};

TEST_F(AlCallTests, Failures)
{
    ALCdevice *device = m_audio_context->get_device();

    // Test 1: an armed point skips the real call
    {
        fail_point_guard guard("Set Gain", 1);
        auto r = al_call("Set Gain", alListenerf, AL_GAIN, 0.5f);

        ASSERT_FALSE(r);
        EXPECT_EQ(r.error().code, error_code::openal_error);
        EXPECT_NE(r.error().message.find("AL_INVALID_OPERATION"), std::string::npos);
        ALfloat gain = 0.0f;
        alGetListenerf(AL_GAIN, &gain);
        EXPECT_FLOAT_EQ(gain, 1.0f);
    }

    // Test 2: a real AL error carries the call's name
    {
        ALint value = 0;
        auto r = al_call("Read Bad Source", alGetSourcei, 0xDEADBEEF, AL_BUFFER, &value);

        ASSERT_FALSE(r);
        EXPECT_NE(r.error().message.find("Read Bad Source"), std::string::npos);
        EXPECT_NE(r.error().message.find("AL_INVALID_NAME"), std::string::npos);
    }

    // Test 3: a false result without an ALC error is still a failure
    {
        auto r = alc_call(device, "Always False", +[]() -> ALCboolean { return ALC_FALSE; });

        ASSERT_FALSE(r);
        EXPECT_EQ(r.error().code, error_code::alc_error);
        EXPECT_NE(r.error().message.find("Always False failed"), std::string::npos);
    }
}

TEST_F(AlCallTests, CurrentContext)
{
    // Test 1: the current context, then null without an error
    {
        auto current = alc_current_context("Current");
        ASSERT_TRUE(current);
        EXPECT_EQ(*current, m_audio_context->get_context());

        ASSERT_TRUE(alcMakeContextCurrent(nullptr));
        auto none = alc_current_context("Current");
        ASSERT_TRUE(none);
        EXPECT_EQ(*none, nullptr);
    }

    // Test 2: an armed point is a failure
    {
        fail_point_guard guard("Current", 1);
        auto r = alc_current_context("Current");

        ASSERT_FALSE(r);
        EXPECT_EQ(r.error().code, error_code::alc_error);
    }
}
