#include <soundcoe/core/audio_context.hpp>
#include <soundcoe/core/error.hpp>
#include <soundcoe/resources/sound_buffer.hpp>
#include <AL/al.h>
#include <core/fail_point.hpp>
#include <gtest/gtest.h>
#include <testcoe.hpp>
#include <utils/test_audio_files.hpp>
#include <utils/test_buffers.hpp>
#include <utils/test_fail_points.hpp>
#include <algorithm>
#include <filesystem>
#include <initializer_list>
#include <string>
#include <utility>
#include <vector>

using namespace soundcoe;
using namespace soundcoe::internal;

//==============================================================================
//         SoundBufferTests - sound_buffer loading and management tests
//==============================================================================

TESTCOE_DESCRIBE_SUITE(SoundBufferTests, "SoundBuffer loading and management tests");

class SoundBufferTests : public ::testing::Test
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

TEST_F(SoundBufferTests, Loading)
{
    // Test 1: default buffer is empty
    {
        sound_buffer buffer;
        EXPECT_FALSE(buffer.is_loaded());
        EXPECT_EQ(buffer.get_buffer_id(), 0);
        EXPECT_EQ(buffer.get_filename(), "");
    }

    // Test 2: load from a file
    {
        std::string filename = (test_audio_files::s_test_sub_dir1 / "test1.wav").string();
        sound_buffer buffer;
        ASSERT_TRUE(load_file(buffer, filename));

        EXPECT_TRUE(buffer.is_loaded());
        EXPECT_NE(buffer.get_buffer_id(), 0);
        EXPECT_GT(buffer.get_duration(), 0.0f);
        EXPECT_EQ(buffer.get_filename(), filename);
    }

    // Test 3: unload resets the buffer
    {
        sound_buffer buffer;
        std::string filename = (test_audio_files::s_test_sub_dir1 / "test1.wav").string();

        ASSERT_TRUE(load_file(buffer, filename));
        EXPECT_TRUE(buffer.is_loaded());
        EXPECT_NE(buffer.get_buffer_id(), 0);

        buffer.unload();
        EXPECT_FALSE(buffer.is_loaded());
        EXPECT_EQ(buffer.get_buffer_id(), 0);
    }

    // Test 4: moving leaves the source empty
    {
        std::string filename = (test_audio_files::s_test_sub_dir1 / "test1.wav").string();
        sound_buffer buffer1;
        ASSERT_TRUE(load_file(buffer1, filename));
        ALuint original_id = buffer1.get_buffer_id();

        sound_buffer buffer2 = std::move(buffer1);
        EXPECT_EQ(buffer2.get_buffer_id(), original_id);
        EXPECT_FALSE(buffer1.is_loaded());
        EXPECT_EQ(buffer1.get_buffer_id(), 0);
    }
}

TEST_F(SoundBufferTests, CompressedFormats)
{
    // Test 1: load a mono OGG and a mono MP3
    for (const char *name : {"tone.ogg", "tone.mp3"})
    {
        SCOPED_TRACE(name);
        std::string filename = (test_audio_files::s_formats_dir / name).string();
        sound_buffer buffer;
        ASSERT_TRUE(load_file(buffer, filename));

        EXPECT_TRUE(buffer.is_loaded());
        EXPECT_GT(buffer.get_duration(), 0.0f);
        EXPECT_EQ(buffer.get_filename(), filename);
    }
}

TEST_F(SoundBufferTests, LoadFromMemory)
{
    // Test 1: invalid ALenum gives invalid_argument and nothing is loaded
    {
        sound_buffer buffer;
        std::vector<char> data(64, 0);

        auto r = buffer.load_from_memory(data.data(), AL_NONE, static_cast<ALsizei>(data.size()), 8000);
        ASSERT_FALSE(r);
        EXPECT_EQ(r.error().code, error_code::invalid_argument);
        EXPECT_FALSE(buffer.is_loaded());
    }

    // Test 2: valid mono16 data loads
    {
        sound_buffer buffer;
        std::vector<char> data(64, 0);

        ASSERT_TRUE(buffer.load_from_memory(data.data(), AL_FORMAT_MONO16, static_cast<ALsizei>(data.size()), 8000));
        EXPECT_TRUE(buffer.is_loaded());
        EXPECT_NE(buffer.get_buffer_id(), 0);
    }
}

//==============================================================================
//                    SoundBufferTests - getters and moves
//==============================================================================

TEST_F(SoundBufferTests, GettersAndMoves)
{
    std::string wav = (test_audio_files::s_test_sub_dir1 / "test1.wav").string();

    // Test 1: getters after a file load
    {
        sound_buffer buffer;
        ASSERT_TRUE(load_file(buffer, wav));

        EXPECT_EQ(buffer.get_format(), AL_FORMAT_MONO16);
        EXPECT_EQ(buffer.get_size(), 88200);
        EXPECT_EQ(buffer.get_sample_rate(), 44100);
        EXPECT_NEAR(buffer.get_duration(), 1.0f, 1e-3f);
        EXPECT_FALSE(buffer.is_streaming());
    }

    // Test 2: getters on an empty buffer
    {
        sound_buffer buffer;

        EXPECT_EQ(buffer.get_format(), AL_NONE);
        EXPECT_EQ(buffer.get_size(), 0);
        EXPECT_EQ(buffer.get_sample_rate(), 0);
        EXPECT_EQ(buffer.get_duration(), 0.0f);
    }

    // Test 3: move assignment takes the data and unloads the old buffer
    {
        sound_buffer first;
        sound_buffer second;
        ASSERT_TRUE(load_file(first, wav));
        ASSERT_TRUE(load_file(second, (test_audio_files::s_test_sub_dir1 / "test2.wav").string()));
        ALuint first_id = first.get_buffer_id();

        second = std::move(first);

        EXPECT_EQ(second.get_buffer_id(), first_id);
        EXPECT_TRUE(second.is_loaded());
        EXPECT_EQ(second.get_filename(), wav);
        EXPECT_FALSE(first.is_loaded());
        EXPECT_EQ(first.get_buffer_id(), 0);
        EXPECT_EQ(first.get_filename(), "");
    }

    // Test 4: move assignment onto itself changes nothing
    {
        sound_buffer buffer;
        ASSERT_TRUE(load_file(buffer, wav));
        ALuint id = buffer.get_buffer_id();
        sound_buffer &self = buffer;

        buffer = std::move(self);

        EXPECT_TRUE(buffer.is_loaded());
        EXPECT_EQ(buffer.get_buffer_id(), id);
    }
}

//==============================================================================
//                    SoundBufferTests - durations from memory
//==============================================================================

TEST_F(SoundBufferTests, MemoryFormats)
{
    // Test 1: the duration follows the bytes per sample of each format
    {
        struct format_case
        {
            ALenum format;
            float seconds;
        };
        constexpr ALsizei SAMPLE_RATE = 8000;
        constexpr ALsizei BYTES = 16000;
        const format_case cases[] = {
            {AL_FORMAT_MONO8, 2.0f}, {AL_FORMAT_MONO16, 1.0f}, {AL_FORMAT_STEREO8, 1.0f}, {AL_FORMAT_STEREO16, 0.5f}};

        std::vector<char> data(BYTES, 0);
        for (const auto &c : cases)
        {
            SCOPED_TRACE(c.format);
            sound_buffer buffer;
            ASSERT_TRUE(buffer.load_from_memory(data.data(), c.format, BYTES, SAMPLE_RATE));

            EXPECT_TRUE(buffer.is_loaded());
            EXPECT_EQ(buffer.get_format(), c.format);
            EXPECT_EQ(buffer.get_size(), BYTES);
            EXPECT_NEAR(buffer.get_duration(), c.seconds, 1e-5f);
        }
    }
}

//==============================================================================
//                    SoundBufferTests - OpenAL failure injection
//==============================================================================

TEST_F(SoundBufferTests, OpenAlFailures)
{
    std::vector<char> data(64, 0);

    // Test 1: a failed buffer generation leaves the buffer unloaded
    {
        sound_buffer buffer;
        fail_point_guard guard("Generate buffer", 1);

        auto r = buffer.load_from_memory(data.data(), AL_FORMAT_MONO16, static_cast<ALsizei>(data.size()), 8000);

        ASSERT_FALSE(r);
        EXPECT_EQ(r.error().code, error_code::openal_error);
        EXPECT_FALSE(buffer.is_loaded());
    }

    // Test 2: a failed buffer upload deletes the buffer
    {
        const auto old_buffers = live_buffers();
        sound_buffer buffer;
        fail_point_guard guard("Buffer Data", 1);

        auto r = buffer.load_from_memory(data.data(), AL_FORMAT_MONO16, static_cast<ALsizei>(data.size()), 8000);

        ASSERT_FALSE(r);
        EXPECT_EQ(r.error().code, error_code::openal_error);
        EXPECT_FALSE(buffer.is_loaded());
        EXPECT_EQ(buffer.get_buffer_id(), 0);
        EXPECT_EQ(live_buffers(), old_buffers);
    }

    // Test 3: both calls are covered when loading a file
    {
        std::string filename = (test_audio_files::s_test_sub_dir1 / "test1.wav").string();
        for (const char *point : {"Generate buffer", "Buffer Data"})
        {
            SCOPED_TRACE(point);
            sound_buffer buffer;
            fail_point_guard guard(point, 1);

            auto r = load_file(buffer, filename);

            ASSERT_FALSE(r);
            EXPECT_EQ(r.error().code, error_code::openal_error);
            EXPECT_FALSE(buffer.is_loaded());
        }
    }

    // Test 4: an earlier OpenAL error fails the generate check, and the new buffer is deleted
    {
        const auto old_buffers = live_buffers();
        sound_buffer buffer;
        alSourcei(999999, AL_BUFFER, 0);

        auto r = buffer.load_from_memory(data.data(), AL_FORMAT_MONO16, static_cast<ALsizei>(data.size()), 8000);

        ASSERT_FALSE(r);
        EXPECT_NE(r.error().message.find("Generate buffer"), std::string::npos);
        EXPECT_EQ(live_buffers(), old_buffers);
    }

    // Test 5: a failed delete after a failed upload keeps the upload error
    {
        const auto old_buffers = live_buffers();
        sound_buffer buffer;
        fail_point_guard guard("Buffer Data", 1);
        arm_fail_point("Delete Unfilled Buffer", 1);

        auto r = buffer.load_from_memory(data.data(), AL_FORMAT_MONO16, static_cast<ALsizei>(data.size()), 8000);

        ASSERT_FALSE(r);
        EXPECT_NE(r.error().message.find("Buffer Data"), std::string::npos);
        EXPECT_FALSE(is_armed("Delete Unfilled Buffer"));
        // Web keeps buffers after the device closes
        for (ALuint id : live_buffers())
            if (std::ranges::find(old_buffers, id) == old_buffers.end()) alDeleteBuffers(1, &id);
    }
}
