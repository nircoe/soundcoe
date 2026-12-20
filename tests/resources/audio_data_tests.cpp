#include <soundcoe/core/error.hpp>
#include <soundcoe/resources/audio_data.hpp>
#include <gtest/gtest.h>
#include <utils/test_audio_files.hpp>
#include <filesystem>
#include <string>
#include <utility>

using namespace soundcoe;
using namespace soundcoe::internal;

namespace
{
    // Own directory so other suites' directory file counts don't change
    std::filesystem::path wav_dir()
    {
        std::filesystem::path dir = test_audio_files::s_test_root_dir / "audio_data";
        std::filesystem::create_directories(dir);
        return dir;
    }
} // namespace

//==============================================================================
//             AudioDataTests - audio_data decoder failure tests
//==============================================================================

class AudioDataTests : public ::testing::Test
{
protected:
    static void SetUpTestSuite() { test_audio_files::create_test_files(); }
    static void TearDownTestSuite() { test_audio_files::cleanup(); }
};

TEST_F(AudioDataTests, DecodeFailures)
{
    std::string filename = (test_audio_files::s_test_sub_dir1 / "readme.txt").string();

    // Test 1: wav decoder fails on a text file
    {
        auto r = audio_data::load_from_wav(filename);
        ASSERT_FALSE(r);
        EXPECT_EQ(r.error().code, error_code::audio_decode_failure);
        EXPECT_NE(r.error().message.find(filename), std::string::npos);
    }

    // Test 2: ogg decoder fails on a text file
    {
        auto r = audio_data::load_from_ogg(filename);
        ASSERT_FALSE(r);
        EXPECT_EQ(r.error().code, error_code::audio_decode_failure);
        EXPECT_NE(r.error().message.find(filename), std::string::npos);
    }

    // Test 3: mp3 decoder fails on a text file
    {
        auto r = audio_data::load_from_mp3(filename);
        ASSERT_FALSE(r);
        EXPECT_EQ(r.error().code, error_code::audio_decode_failure);
        EXPECT_NE(r.error().message.find(filename), std::string::npos);
    }

    // Test 4: all decoders fail on a file that doesn't exist
    {
        std::string missing = "nonexistent_file";

        auto wav = audio_data::load_from_wav(missing);
        ASSERT_FALSE(wav);
        EXPECT_EQ(wav.error().code, error_code::audio_decode_failure);

        auto ogg = audio_data::load_from_ogg(missing);
        ASSERT_FALSE(ogg);
        EXPECT_EQ(ogg.error().code, error_code::audio_decode_failure);

        auto mp3 = audio_data::load_from_mp3(missing);
        ASSERT_FALSE(mp3);
        EXPECT_EQ(mp3.error().code, error_code::audio_decode_failure);
    }
}

//==============================================================================
//             AudioDataTests - decoded formats, getters and moves
//==============================================================================

TEST_F(AudioDataTests, WavFormats)
{
    // Test 1: mono 16 bit
    {
        std::string filename = (test_audio_files::s_test_sub_dir1 / "test1.wav").string();
        auto r = audio_data::load_from_wav(filename);
        ASSERT_TRUE(r);

        EXPECT_NE(r->get_pcm_data(), nullptr);
        EXPECT_EQ(r->get_pcm_data_size(), 88200);
        EXPECT_EQ(r->get_channels(), 1);
        EXPECT_EQ(r->get_bits_per_sample(), 16);
        EXPECT_EQ(r->get_sample_rate(), 44100);
        EXPECT_EQ(r->get_openal_format(), AL_FORMAT_MONO16);
        EXPECT_EQ(r->get_source_format(), audio_format::wav);
        EXPECT_NEAR(r->get_duration(), 1.0f, 1e-3f);
        EXPECT_TRUE(r->is_valid());
    }

    // Test 2: stereo 16 bit
    {
        std::string filename = (wav_dir() / "stereo16.wav").string();
        test_audio_files::create_wav_file(filename, test_audio_files::DEFAULT_WAV_BYTES, 2, 16);
        auto r = audio_data::load_from_wav(filename);
        ASSERT_TRUE(r);

        EXPECT_EQ(r->get_channels(), 2);
        EXPECT_EQ(r->get_bits_per_sample(), 16);
        EXPECT_EQ(r->get_openal_format(), AL_FORMAT_STEREO16);
        EXPECT_NEAR(r->get_duration(), 0.5f, 1e-3f);
    }

    // Test 3: 8 bit files decode, only the channel count and sample rate are checked
    {
        std::string mono = (wav_dir() / "mono8.wav").string();
        test_audio_files::create_wav_file(mono, test_audio_files::DEFAULT_WAV_BYTES, 1, 8);
        auto mono_r = audio_data::load_from_wav(mono);
        ASSERT_TRUE(mono_r);
        EXPECT_EQ(mono_r->get_channels(), 1);
        EXPECT_EQ(mono_r->get_sample_rate(), 44100);

        std::string stereo = (wav_dir() / "stereo8.wav").string();
        test_audio_files::create_wav_file(stereo, test_audio_files::DEFAULT_WAV_BYTES, 2, 8);
        auto stereo_r = audio_data::load_from_wav(stereo);
        ASSERT_TRUE(stereo_r);
        EXPECT_EQ(stereo_r->get_channels(), 2);
        EXPECT_EQ(stereo_r->get_sample_rate(), 44100);
    }

    // Test 4: 32 bit files decode, only the channel count and sample rate are checked
    {
        std::string mono = (wav_dir() / "mono32.wav").string();
        test_audio_files::create_wav_file(mono, test_audio_files::DEFAULT_WAV_BYTES, 1, 32);
        auto mono_r = audio_data::load_from_wav(mono);
        ASSERT_TRUE(mono_r);
        EXPECT_EQ(mono_r->get_channels(), 1);
        EXPECT_EQ(mono_r->get_sample_rate(), 44100);

        std::string stereo = (wav_dir() / "stereo32.wav").string();
        test_audio_files::create_wav_file(stereo, test_audio_files::DEFAULT_WAV_BYTES, 2, 32);
        auto stereo_r = audio_data::load_from_wav(stereo);
        ASSERT_TRUE(stereo_r);
        EXPECT_EQ(stereo_r->get_channels(), 2);
        EXPECT_EQ(stereo_r->get_sample_rate(), 44100);
    }

    // Test 5: a three channel file decodes
    {
        std::string filename = (wav_dir() / "three_channels.wav").string();
        test_audio_files::create_wav_file(filename, test_audio_files::DEFAULT_WAV_BYTES, 3, 16);
        auto r = audio_data::load_from_wav(filename);
        ASSERT_TRUE(r);
        EXPECT_EQ(r->get_channels(), 3);
        EXPECT_EQ(r->get_sample_rate(), 44100);
    }

    // Test 6: a wav cut short after its header opens fine but fails to decode
    {
        std::string filename = (wav_dir() / "truncated.wav").string();
        test_audio_files::create_wav_file(filename, 1000, 1, 16);
        std::filesystem::resize_file(filename, 100);
        auto r = audio_data::load_from_wav(filename);
        ASSERT_FALSE(r);
        EXPECT_EQ(r.error().code, error_code::audio_decode_failure);
    }
}

TEST_F(AudioDataTests, CompressedFormats)
{
    // Test 1: ogg
    {
        std::string filename = (test_audio_files::s_formats_dir / "tone.ogg").string();
        auto r = audio_data::load_from_ogg(filename);
        ASSERT_TRUE(r);

        EXPECT_EQ(r->get_channels(), 1);
        EXPECT_EQ(r->get_bits_per_sample(), 16);
        EXPECT_EQ(r->get_sample_rate(), 22050);
        EXPECT_EQ(r->get_openal_format(), AL_FORMAT_MONO16);
        EXPECT_EQ(r->get_source_format(), audio_format::ogg);
        EXPECT_GT(r->get_duration(), 0.0f);
        EXPECT_TRUE(r->is_valid());
    }

    // Test 2: mp3
    {
        std::string filename = (test_audio_files::s_formats_dir / "tone.mp3").string();
        auto r = audio_data::load_from_mp3(filename);
        ASSERT_TRUE(r);

        EXPECT_EQ(r->get_channels(), 1);
        EXPECT_EQ(r->get_bits_per_sample(), 16);
        EXPECT_EQ(r->get_sample_rate(), 22050);
        EXPECT_EQ(r->get_source_format(), audio_format::mp3);
        EXPECT_GT(r->get_duration(), 0.0f);
        EXPECT_TRUE(r->is_valid());
    }
}

TEST_F(AudioDataTests, DetectFormat)
{
    // Test 1: each supported format and an unsupported file
    {
        EXPECT_EQ(audio_data::detect_format((test_audio_files::s_test_sub_dir1 / "test1.wav").string()),
                  audio_format::wav);
        EXPECT_EQ(audio_data::detect_format((test_audio_files::s_formats_dir / "tone.mp3").string()),
                  audio_format::mp3);
        EXPECT_EQ(audio_data::detect_format((test_audio_files::s_formats_dir / "tone.ogg").string()),
                  audio_format::ogg);
        EXPECT_EQ(audio_data::detect_format((test_audio_files::s_test_sub_dir1 / "readme.txt").string()),
                  audio_format::unsupported);
    }

    // Test 2: a missing file is unsupported
    {
        EXPECT_EQ(audio_data::detect_format("nonexistent_file"), audio_format::unsupported);
    }
}

TEST_F(AudioDataTests, MoveSemantics)
{
    std::string wav = (test_audio_files::s_test_sub_dir1 / "test1.wav").string();
    std::string ogg = (test_audio_files::s_formats_dir / "tone.ogg").string();

    // Test 1: a default audio_data is empty and invalid
    {
        audio_data data;
        EXPECT_FALSE(data.is_valid());
        EXPECT_EQ(data.get_pcm_data(), nullptr);
        EXPECT_EQ(data.get_pcm_data_size(), 0);
        EXPECT_EQ(data.get_source_format(), audio_format::unsupported);
    }

    // Test 2: move construction leaves the source empty
    {
        auto r = audio_data::load_from_wav(wav);
        ASSERT_TRUE(r);
        ALvoid *pcm = r->get_pcm_data();

        audio_data moved(std::move(*r));
        EXPECT_EQ(moved.get_pcm_data(), pcm);
        EXPECT_TRUE(moved.is_valid());
        EXPECT_EQ(r->get_pcm_data(), nullptr);
        EXPECT_FALSE(r->is_valid());
    }

    // Test 3: move assignment frees the old data and takes the new one
    {
        auto first = audio_data::load_from_wav(wav);
        auto second = audio_data::load_from_ogg(ogg);
        ASSERT_TRUE(first);
        ASSERT_TRUE(second);
        ALvoid *pcm = second->get_pcm_data();

        *first = std::move(*second);
        EXPECT_EQ(first->get_pcm_data(), pcm);
        EXPECT_EQ(first->get_source_format(), audio_format::ogg);
        EXPECT_EQ(first->get_sample_rate(), 22050);
        EXPECT_EQ(second->get_pcm_data(), nullptr);
    }

    // Test 4: move assignment onto itself changes nothing
    {
        auto r = audio_data::load_from_wav(wav);
        ASSERT_TRUE(r);
        ALvoid *pcm = r->get_pcm_data();
        audio_data &self = *r;

        *r = std::move(self);
        EXPECT_EQ(r->get_pcm_data(), pcm);
        EXPECT_TRUE(r->is_valid());
    }

    // Test 5: moved mp3 data is freed by the mp3 allocator when it goes out of scope
    {
        auto r = audio_data::load_from_mp3((test_audio_files::s_formats_dir / "tone.mp3").string());
        ASSERT_TRUE(r);
        audio_data moved(std::move(*r));
        EXPECT_TRUE(moved.is_valid());
    }
}
