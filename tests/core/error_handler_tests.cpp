#include <soundcoe/core/audio_context.hpp>
#include <soundcoe/core/error.hpp>
#include <soundcoe/core/error_handler.hpp>
#include <AL/al.h>
#include <AL/alc.h>
#include <gtest/gtest.h>
#include <testcoe.hpp>
#include <optional>
#include <string>
#include <system_error>
#include <utility>

using namespace soundcoe;
using namespace soundcoe::internal;

//==============================================================================
//          ErrorHandlerTests - error_handler functionality tests
//==============================================================================

TESTCOE_DESCRIBE_SUITE(ErrorHandlerTests, "ErrorHandler functionality tests");

class ErrorHandlerTests : public ::testing::Test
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

TEST_F(ErrorHandlerTests, ErrorStrings)
{
    // Test 1: AL error codes map to their names
    {
        EXPECT_EQ(error_handler::get_openal_error_as_string(AL_NO_ERROR), "AL_NO_ERROR");
        EXPECT_EQ(error_handler::get_openal_error_as_string(AL_INVALID_NAME), "AL_INVALID_NAME");
        EXPECT_EQ(error_handler::get_openal_error_as_string(AL_INVALID_ENUM), "AL_INVALID_ENUM");
        EXPECT_EQ(error_handler::get_openal_error_as_string(AL_INVALID_VALUE), "AL_INVALID_VALUE");
        EXPECT_EQ(error_handler::get_openal_error_as_string(AL_INVALID_OPERATION), "AL_INVALID_OPERATION");
        EXPECT_EQ(error_handler::get_openal_error_as_string(AL_OUT_OF_MEMORY), "AL_OUT_OF_MEMORY");
        EXPECT_EQ(error_handler::get_openal_error_as_string(static_cast<ALenum>(9999)), "UNKNOWN ERROR");
    }

    // Test 2: ALC error codes map to their names
    {
        EXPECT_EQ(error_handler::get_alc_error_as_string(ALC_NO_ERROR), "ALC_NO_ERROR");
        EXPECT_EQ(error_handler::get_alc_error_as_string(ALC_INVALID_DEVICE), "ALC_INVALID_DEVICE");
        EXPECT_EQ(error_handler::get_alc_error_as_string(ALC_INVALID_CONTEXT), "ALC_INVALID_CONTEXT");
        EXPECT_EQ(error_handler::get_alc_error_as_string(ALC_INVALID_ENUM), "ALC_INVALID_ENUM");
        EXPECT_EQ(error_handler::get_alc_error_as_string(ALC_INVALID_VALUE), "ALC_INVALID_VALUE");
        EXPECT_EQ(error_handler::get_alc_error_as_string(ALC_OUT_OF_MEMORY), "ALC_OUT_OF_MEMORY");
        EXPECT_EQ(error_handler::get_alc_error_as_string(static_cast<ALCenum>(9999)), "UNKNOWN ERROR");
    }
}

TEST_F(ErrorHandlerTests, CheckOpenALError)
{
    // Test 1: no pending error is a success
    {
        static_cast<void>(alGetError());
        EXPECT_TRUE(error_handler::check_openal_error("Test Operation").has_value());
    }

    // Test 2: a bad call gives an openal_error with the AL error name in the message
    {
        ALint value = 0;
        alGetSourcei(0xDEADBEEF, AL_BUFFER, &value);

        auto r = error_handler::check_openal_error("Test Operation");
        ASSERT_FALSE(r);
        EXPECT_EQ(r.error().code, error_code::openal_error);
        EXPECT_NE(r.error().message.find("AL_INVALID_NAME"), std::string::npos);
        EXPECT_NE(r.error().message.find("Test Operation"), std::string::npos);
    }

    // Test 3: the failed check cleared the AL error, so the next check succeeds
    {
        EXPECT_TRUE(error_handler::check_openal_error("Test Operation").has_value());
    }
}

TEST_F(ErrorHandlerTests, CheckALCError)
{
    // Test 1: no pending error is a success
    {
        static_cast<void>(alcGetError(m_audio_context->get_device()));
        EXPECT_TRUE(error_handler::check_alc_error(m_audio_context->get_device(), "Test Operation").has_value());
    }

    // Test 2: a bad call gives an alc_error with the ALC error name in the message
    {
        alcGetString(m_audio_context->get_device(), 999999);

        auto r = error_handler::check_alc_error(m_audio_context->get_device(), "Test Operation");
        ASSERT_FALSE(r);
        EXPECT_EQ(r.error().code, error_code::alc_error);
        EXPECT_NE(r.error().message.find("ALC_INVALID_ENUM"), std::string::npos);
        EXPECT_NE(r.error().message.find("Test Operation"), std::string::npos);
    }
}

TEST_F(ErrorHandlerTests, FilesystemError)
{
    // Test 1: the message names the method, the path and the system reason
    {
        const std::error_code ec = std::make_error_code(std::errc::no_such_file_or_directory);

        error err = error_handler::make_filesystem_error("Test Method", "missing/file.wav", ec);

        EXPECT_EQ(err.code, error_code::filesystem_error);
        EXPECT_NE(err.message.find("Test Method"), std::string::npos);
        EXPECT_NE(err.message.find("missing/file.wav"), std::string::npos);
        EXPECT_NE(err.message.find(ec.message()), std::string::npos);
    }
}
