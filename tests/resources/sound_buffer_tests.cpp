#include <soundcoe/core/audio_context.hpp>
#include <soundcoe/core/error.hpp>
#include <soundcoe/resources/audio_data.hpp>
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
#include <optional>
#include <string>
#include <utility>

using namespace soundcoe;
using namespace soundcoe::internal;

//==============================================================================
//         SoundBufferTests - sound_buffer loading and management tests
//==============================================================================

TESTCOE_DESCRIBE_SUITE(SoundBufferTests, "SoundBuffer loading and management tests");

class SoundBufferTests : public ::testing::Test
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

TEST_F(SoundBufferTests, Loading)
{
    std::string filename = (test_audio_files::s_test_sub_dir1 / "test1.wav").string();

    // Test 1: create from a file
    {
        auto buffer = load_file(filename);
        ASSERT_TRUE(buffer);

        EXPECT_NE(buffer->get_buffer_id(), 0);
        EXPECT_GT(buffer->get_duration(), 0.0f);
        EXPECT_EQ(buffer->get_filename(), filename);
    }

    // Test 2: the destructor deletes the buffer
    {
        ALuint id = 0;
        {
            auto buffer = load_file(filename);
            ASSERT_TRUE(buffer);
            id = buffer->get_buffer_id();
        }
        EXPECT_FALSE(alIsBuffer(id));
    }

    // Test 3: moving leaves the source empty
    {
        auto buffer1 = load_file(filename);
        ASSERT_TRUE(buffer1);
        ALuint original_id = buffer1->get_buffer_id();

        sound_buffer buffer2 = std::move(*buffer1);
        EXPECT_EQ(buffer2.get_buffer_id(), original_id);
        EXPECT_EQ(buffer1->get_buffer_id(), 0);
        EXPECT_EQ(buffer1->get_format(), AL_NONE);
        EXPECT_EQ(buffer1->get_size(), 0);
        EXPECT_EQ(buffer1->get_sample_rate(), 0);
        EXPECT_EQ(buffer1->get_duration(), 0.0f);
    }
}

TEST_F(SoundBufferTests, CompressedFormats)
{
    // Test 1: load a mono OGG and a mono MP3
    for (const char *name : {"tone.ogg", "tone.mp3"})
    {
        SCOPED_TRACE(name);
        std::string filename = (test_audio_files::s_formats_dir / name).string();
        auto buffer = load_file(filename);
        ASSERT_TRUE(buffer);

        EXPECT_GT(buffer->get_duration(), 0.0f);
        EXPECT_EQ(buffer->get_filename(), filename);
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
        auto buffer = load_file(wav);
        ASSERT_TRUE(buffer);

        EXPECT_EQ(buffer->get_format(), AL_FORMAT_MONO16);
        EXPECT_EQ(buffer->get_size(), 88200);
        EXPECT_EQ(buffer->get_sample_rate(), 44100);
        EXPECT_NEAR(buffer->get_duration(), 1.0f, 1e-3f);
    }

    // Test 2: a stereo file
    {
        const auto dir = test_audio_files::s_test_root_dir / "sound_buffer";
        std::filesystem::create_directories(dir);
        std::string stereo = (dir / "stereo16.wav").string();
        test_audio_files::create_wav_file(stereo, test_audio_files::DEFAULT_WAV_BYTES, 2, 16);
        auto buffer = load_file(stereo);
        ASSERT_TRUE(buffer);

        EXPECT_EQ(buffer->get_format(), AL_FORMAT_STEREO16);
        EXPECT_NEAR(buffer->get_duration(), 0.5f, 1e-3f);
    }

    // Test 3: move assignment takes the data and deletes the old buffer
    {
        auto first = load_file(wav);
        auto second = load_file((test_audio_files::s_test_sub_dir1 / "test2.wav").string());
        ASSERT_TRUE(first);
        ASSERT_TRUE(second);
        ALuint first_id = first->get_buffer_id();
        ALuint second_id = second->get_buffer_id();

        *second = std::move(*first);

        EXPECT_FALSE(alIsBuffer(second_id));
        EXPECT_EQ(second->get_buffer_id(), first_id);
        EXPECT_EQ(second->get_filename(), wav);
        EXPECT_EQ(first->get_buffer_id(), 0);
        EXPECT_EQ(first->get_filename(), "");
    }

    // Test 4: move assignment onto itself changes nothing
    {
        auto buffer = load_file(wav);
        ASSERT_TRUE(buffer);
        ALuint id = buffer->get_buffer_id();
        sound_buffer &self = *buffer;

        *buffer = std::move(self);

        EXPECT_EQ(buffer->get_buffer_id(), id);
        EXPECT_TRUE(alIsBuffer(id));
    }
}

//==============================================================================
//                    SoundBufferTests - OpenAL failure injection
//==============================================================================

TEST_F(SoundBufferTests, OpenAlFailures)
{
    std::string filename = (test_audio_files::s_test_sub_dir1 / "test1.wav").string();

    // Test 1: a failed generate or upload gives an OpenAL error and leaves no buffer
    {
        for (const char *point : {"Generate buffer", "Buffer Data"})
        {
            SCOPED_TRACE(point);
            const auto old_buffers = live_buffers();
            fail_point_guard guard(point, 1);

            auto r = load_file(filename);

            ASSERT_FALSE(r);
            EXPECT_EQ(r.error().code, error_code::openal_error);
            EXPECT_EQ(live_buffers(), old_buffers);
        }
    }

    // Test 2: a format OpenAL doesn't take leaves no buffer
    {
        const auto dir = test_audio_files::s_test_root_dir / "sound_buffer";
        std::filesystem::create_directories(dir);
        std::string three_channels = (dir / "three_channels.wav").string();
        test_audio_files::create_wav_file(three_channels, test_audio_files::DEFAULT_WAV_BYTES, 3, 16);
        auto data = audio_data::load_from_wav(three_channels);
        ASSERT_TRUE(data);
        const auto old_buffers = live_buffers();

        auto r = sound_buffer::create(three_channels, *data);

        ASSERT_FALSE(r);
        EXPECT_EQ(r.error().code, error_code::openal_error);
        EXPECT_EQ(live_buffers(), old_buffers);
    }

    // Test 3: an earlier OpenAL error fails the generate check, and the new buffer is deleted
    {
        const auto old_buffers = live_buffers();
        auto data = audio_data::load_from_file(filename);
        ASSERT_TRUE(data);
        alSourcei(999999, AL_BUFFER, 0);

        auto r = sound_buffer::create(filename, *data);

        ASSERT_FALSE(r);
        EXPECT_NE(r.error().message.find("Generate buffer"), std::string::npos);
        EXPECT_EQ(live_buffers(), old_buffers);
    }

    // Test 4: a failed delete after a failed upload keeps the upload error
    {
        const auto old_buffers = live_buffers();
        fail_point_guard guard("Buffer Data", 1);
        arm_fail_point("Unload Buffer", 1);

        auto r = load_file(filename);

        ASSERT_FALSE(r);
        EXPECT_NE(r.error().message.find("Buffer Data"), std::string::npos);
        EXPECT_FALSE(is_armed("Unload Buffer"));
        // Web keeps buffers after the device closes
        for (ALuint id : live_buffers())
            if (std::ranges::find(old_buffers, id) == old_buffers.end()) alDeleteBuffers(1, &id);
    }

    // Test 5: a failed delete after a failed generate check keeps the generate error
    {
        const auto old_buffers = live_buffers();
        auto data = audio_data::load_from_file(filename);
        ASSERT_TRUE(data);
        fail_point_guard guard("Delete Unfilled Buffer", 1);
        alSourcei(999999, AL_BUFFER, 0);

        auto r = sound_buffer::create(filename, *data);

        ASSERT_FALSE(r);
        EXPECT_NE(r.error().message.find("Generate buffer"), std::string::npos);
        EXPECT_FALSE(is_armed("Delete Unfilled Buffer"));
        // Web keeps buffers after the device closes
        for (ALuint id : live_buffers())
            if (std::ranges::find(old_buffers, id) == old_buffers.end()) alDeleteBuffers(1, &id);
    }
}
