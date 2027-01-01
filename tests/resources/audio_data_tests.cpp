#include <soundcoe/core/error.hpp>
#include <soundcoe/resources/audio_data.hpp>
#include <soundcoe/utils/paths.hpp>
#include <gtest/gtest.h>
#include <testcoe.hpp>
#include <utils/test_audio_bytes.hpp>
#include <utils/test_audio_files.hpp>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <limits>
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

    // OGG_TONE with a comment too big for one page, so the first comment page ends no packet.
    // The page checksums are left stale, the decoder doesn't check them.
    std::string ogg_with_large_comment()
    {
        constexpr std::size_t HEADER_SIZE = 27;
        constexpr std::size_t COMMENT_LENGTH = 70000; // 0x011170
        const std::string tone(OGG_TONE.begin(), OGG_TONE.end());
        const std::size_t page = tone.find("OggS", 4);
        const std::string table = tone.substr(page + HEADER_SIZE, static_cast<unsigned char>(tone[page + 26]));

        std::size_t old_comment_size = 0;
        std::size_t old_comment_segments = 0;
        unsigned char segment = 255;
        while (segment == 255)
        {
            segment = static_cast<unsigned char>(table[old_comment_segments++]);
            old_comment_size += segment;
        }

        // No vendor string and one comment
        std::string comment("\x03vorbis\0\0\0\0\x01\0\0\0\x70\x11\x01\0", 19);
        comment += std::string(COMMENT_LENGTH, 'a') + '\x01';
        const std::string lacing = std::string(comment.size() / 255, '\xFF') + static_cast<char>(comment.size() % 255);

        std::string first = tone.substr(page, HEADER_SIZE);
        first.replace(6, 8, 8, '\xFF'); // no packet ends here
        first[26] = '\xFF';

        std::string second = tone.substr(page, HEADER_SIZE);
        second[5] = 1; // continues a packet
        const std::string second_table = lacing.substr(255) + table.substr(old_comment_segments);
        second[26] = static_cast<char>(second_table.size());

        return tone.substr(0, page) + first + lacing.substr(0, 255) + comment.substr(0, 255 * 255) + second +
               second_table + comment.substr(255 * 255) +
               tone.substr(page + HEADER_SIZE + table.size() + old_comment_size);
    }
} // namespace

//==============================================================================
//             AudioDataTests - audio_data decoder failure tests
//==============================================================================

TESTCOE_DESCRIBE_SUITE(AudioDataTests, "AudioData decoder failure tests");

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

    // Test 3: 8, 24 and 32 bit files decode to 16 bit
    {
        struct wav_case
        {
            const char *name;
            std::uint16_t channels;
            std::uint16_t bits;
            ALenum format;
            ALsizei size;
            float duration;
        };

        const wav_case cases[] = {
            {"mono8.wav", 1, 8, AL_FORMAT_MONO16, 176400, 2.0f},
            {"stereo8.wav", 2, 8, AL_FORMAT_STEREO16, 176400, 1.0f},
            {"mono24.wav", 1, 24, AL_FORMAT_MONO16, 58800, 2.0f / 3.0f},
            {"stereo24.wav", 2, 24, AL_FORMAT_STEREO16, 58800, 1.0f / 3.0f},
            {"mono32.wav", 1, 32, AL_FORMAT_MONO16, 44100, 0.5f},
            {"stereo32.wav", 2, 32, AL_FORMAT_STEREO16, 44100, 0.25f},
        };

        for (const wav_case &c : cases)
        {
            SCOPED_TRACE(c.name);
            std::string filename = (wav_dir() / c.name).string();
            test_audio_files::create_wav_file(filename, test_audio_files::DEFAULT_WAV_BYTES, c.channels, c.bits);
            auto r = audio_data::load_from_wav(filename);
            ASSERT_TRUE(r);

            EXPECT_EQ(r->get_channels(), c.channels);
            EXPECT_EQ(r->get_sample_rate(), 44100);
            EXPECT_EQ(r->get_bits_per_sample(), 16);
            EXPECT_EQ(r->get_openal_format(), c.format);
            EXPECT_EQ(r->get_pcm_data_size(), c.size);
            EXPECT_NEAR(r->get_duration(), c.duration, 1e-3f);
        }
    }

    // Test 4: a three channel file decodes
    {
        std::string filename = (wav_dir() / "three_channels.wav").string();
        test_audio_files::create_wav_file(filename, test_audio_files::DEFAULT_WAV_BYTES, 3, 16);
        auto r = audio_data::load_from_wav(filename);
        ASSERT_TRUE(r);
        EXPECT_EQ(r->get_channels(), 3);
        EXPECT_EQ(r->get_sample_rate(), 44100);
    }

    // Test 5: a wav cut short after its header keeps the frames that are there
    {
        std::string filename = (wav_dir() / "truncated.wav").string();
        test_audio_files::create_wav_file(filename, 1000, 1, 16);
        std::filesystem::resize_file(filename, 100);
        auto r = audio_data::load_from_wav(filename);
        ASSERT_TRUE(r);
        EXPECT_EQ(r->get_pcm_data_size(), 56);
    }

    // Test 6: a wav cut right after its header has no audio to play
    {
        std::string filename = (wav_dir() / "header_only.wav").string();
        test_audio_files::create_wav_file(filename, 1000, 1, 16);
        std::filesystem::resize_file(filename, 44);
        auto r = audio_data::load_from_file(filename);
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

    // Test 2: stereo ogg reports both channels
    {
        std::string filename = (test_audio_files::s_formats_dir / "tone_stereo.ogg").string();
        auto r = audio_data::load_from_ogg(filename);
        ASSERT_TRUE(r);

        EXPECT_EQ(r->get_channels(), 2);
        EXPECT_EQ(r->get_openal_format(), AL_FORMAT_STEREO16);
        EXPECT_EQ(r->get_pcm_data_size(), 8820);
        EXPECT_NEAR(r->get_duration(), 0.1f, 1e-3f);
    }

    // Test 3: mp3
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

//==============================================================================
//                  AudioDataTests - unusual but valid OGG files
//==============================================================================

TEST_F(AudioDataTests, OggDetection)
{
    const std::string tone(OGG_TONE.begin(), OGG_TONE.end());
    auto expected = audio_data::load_from_file(test_audio_files::s_formats_dir / "tone.ogg");
    ASSERT_TRUE(expected);

    // Test 1: tags over 64 KB, as with embedded cover art
    {
        const auto filename = wav_dir() / "large_comment.ogg";
        std::ofstream(filename, std::ios::binary) << ogg_with_large_comment();

        auto r = audio_data::load_from_file(filename);
        ASSERT_TRUE(r);
        EXPECT_EQ(r->get_source_format(), audio_format::ogg);
        EXPECT_EQ(r->get_pcm_data_size(), expected->get_pcm_data_size());
    }

    // Test 2: bytes that look like MP3 frames don't turn an OGG into an MP3
    {
        const std::string frame = std::string("\xFF\xFB\x90\0", 4) + std::string(413, '\0');
        const auto filename = wav_dir() / "mp3_like_bytes.ogg";
        std::ofstream(filename, std::ios::binary) << tone << frame << frame << std::string(8, '\0');

        EXPECT_EQ(audio_data::detect_format(filename), audio_format::ogg);
    }
}

//==============================================================================
//                  AudioDataTests - damaged tags at the file end
//==============================================================================

TEST_F(AudioDataTests, BadApeTagSize)
{
    // The first frame of MP3_TONE states the length, and the decoder would stop there before the end of the file
    constexpr std::size_t FRAMES_START = 202;
    constexpr int FRAME_PCM_BYTES = 576 * sizeof(std::int16_t);
    std::string audio;
    for (int i = 0; i < 4; ++i)
        audio.append(MP3_TONE.begin() + FRAMES_START, MP3_TONE.end());

    const auto clean = wav_dir() / "no_length.mp3";
    std::ofstream(clean, std::ios::binary) << audio;
    auto expected = audio_data::load_from_file(clean);
    ASSERT_TRUE(expected);

    // APEv2 keeps the tag size at offset 12 of the footer, offset 24 is reserved
    for (const std::size_t offset : {std::size_t{12}, std::size_t{24}})
    {
        std::string footer(32, '\0');
        footer.replace(0, 8, "APETAGEX");
        footer[offset + 3] = '\xF0';
        const auto filename = wav_dir() / ("bad_ape_" + std::to_string(offset) + ".mp3");
        std::ofstream(filename, std::ios::binary) << audio << footer;

        // Test 1: the decoder stays inside the file, the junk bytes cost at most the last frame
        {
            auto r = audio_data::load_from_file(filename);
            ASSERT_TRUE(r);
            EXPECT_EQ(r->get_source_format(), audio_format::mp3);
            EXPECT_NEAR(r->get_pcm_data_size(), expected->get_pcm_data_size(), FRAME_PCM_BYTES);
        }
    }
}

//==============================================================================
//                 AudioDataTests - loading by detected format
//==============================================================================

TEST_F(AudioDataTests, LoadFromFile)
{
    // Test 1: the format is detected from the content
    {
        auto wav = audio_data::load_from_file((test_audio_files::s_test_sub_dir1 / "test1.wav").string());
        ASSERT_TRUE(wav);
        EXPECT_EQ(wav->get_source_format(), audio_format::wav);

        auto ogg = audio_data::load_from_file((test_audio_files::s_formats_dir / "tone.ogg").string());
        ASSERT_TRUE(ogg);
        EXPECT_EQ(ogg->get_source_format(), audio_format::ogg);

        auto mp3 = audio_data::load_from_file((test_audio_files::s_formats_dir / "tone.mp3").string());
        ASSERT_TRUE(mp3);
        EXPECT_EQ(mp3->get_source_format(), audio_format::mp3);
    }

    // Test 2: missing and unsupported files, and a directory
    {
        auto missing = audio_data::load_from_file("nonexistent.wav");
        ASSERT_FALSE(missing);
        EXPECT_EQ(missing.error().code, error_code::file_not_found);

        auto unsupported = audio_data::load_from_file((test_audio_files::s_test_sub_dir1 / "readme.txt").string());
        ASSERT_FALSE(unsupported);
        EXPECT_EQ(unsupported.error().code, error_code::unsupported_format);

        auto directory = audio_data::load_from_file(test_audio_files::s_test_sub_dir1.string());
        ASSERT_FALSE(directory);
        EXPECT_EQ(directory.error().code, error_code::invalid_argument);
    }

    // Test 3: more than two channels is unsupported
    {
        std::string filename = (wav_dir() / "three_channels.wav").string();
        test_audio_files::create_wav_file(filename, test_audio_files::DEFAULT_WAV_BYTES, 3, 16);

        auto r = audio_data::load_from_file(filename);

        ASSERT_FALSE(r);
        EXPECT_EQ(r.error().code, error_code::unsupported_format);
        EXPECT_NE(r.error().message.find(filename), std::string::npos);
    }

#if !defined(_WIN32) && !defined(__EMSCRIPTEN__)
    // Test 4: a name over the filesystem limit gives a filesystem error (Windows and web fail differently)
    {
        auto r = audio_data::load_from_file(std::string(300, 'a'));

        ASSERT_FALSE(r);
        EXPECT_EQ(r.error().code, error_code::filesystem_error);
    }
#endif
}

TEST_F(AudioDataTests, FilePaths)
{
    // Test 1: a file with a non-English name loads, and errors show it in UTF-8
    {
        const auto filename = wav_dir() / u8"\u97f3_\u0437\u0432\u0443\u043a.wav";
        test_audio_files::create_wav_file(filename);

        auto r = audio_data::load_from_file(filename);
        ASSERT_TRUE(r);
        EXPECT_EQ(r->get_source_format(), audio_format::wav);

        std::ofstream(filename) << "Not audio";
        auto failed = audio_data::load_from_file(filename);
        ASSERT_FALSE(failed);
        EXPECT_NE(failed.error().message.find(path_text(filename)), std::string::npos);
    }

    // Test 2: an empty file is unsupported
    {
        const auto filename = wav_dir() / "empty.wav";
        std::ofstream(filename).close();

        auto r = audio_data::load_from_file(filename);

        ASSERT_FALSE(r);
        EXPECT_EQ(r.error().code, error_code::unsupported_format);
    }

#ifdef __linux__
    // Test 3: a file over the size limit is refused before it is read (sparse on Linux)
    {
        const auto filename = wav_dir() / "huge.wav";
        test_audio_files::create_wav_file(filename);
        std::filesystem::resize_file(filename, std::uintmax_t{std::numeric_limits<int>::max()} + 1);

        auto r = audio_data::load_from_file(filename);
        ASSERT_FALSE(r);
        EXPECT_EQ(r.error().code, error_code::audio_decode_failure);
        EXPECT_EQ(audio_data::detect_format(filename), audio_format::unsupported);

        std::filesystem::remove(filename);
    }

    // Test 4: a file that can't be read gives a filesystem error
    {
        const auto filename = wav_dir() / "locked.wav";
        test_audio_files::create_wav_file(filename);
        std::filesystem::permissions(filename, std::filesystem::perms::none);

        // Root reads it anyway
        if (!std::ifstream(filename))
        {
            auto r = audio_data::load_from_file(filename);
            ASSERT_FALSE(r);
            EXPECT_EQ(r.error().code, error_code::filesystem_error);
        }

        std::filesystem::remove(filename);
    }
#endif
}
