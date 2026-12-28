#include <soundcoe/resources/audio_data.hpp>
#include <soundcoe/core/error_handler.hpp>
#include <soundcoe/utils/paths.hpp>
#include <soundcoe_config.hpp>
#include <dr_libs/dr_mp3.h>
#include <dr_libs/dr_wav.h>
#include <stb/stb_vorbis.h>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <fstream>
#include <ios>
#include <limits>
#include <memory>
#include <new>
#include <span>
#include <string>
#include <system_error>
#include <utility>

#if SOUNDCOE_LOGGING
    #include <logcoe.hpp>
#endif

namespace soundcoe
{
    namespace internal
    {
        namespace
        {
            enum class read_failure
            {
                unreadable,
                undecodable // too big for the decoders, or for memory
            };

            struct file_bytes
            {
                std::unique_ptr<unsigned char[]> m_data;
                std::size_t m_size = 0;

                [[nodiscard]] std::span<const unsigned char> view() const noexcept { return {m_data.get(), m_size}; }
            };

            [[nodiscard]] std::expected<file_bytes, read_failure> read_file(const std::filesystem::path &filename)
            {
                std::error_code ec;
                const std::uintmax_t size = std::filesystem::file_size(filename, ec);
                if (ec) return std::unexpected(read_failure::unreadable);
                // stb_vorbis and dr_mp3 cast the size to int
                if (size > static_cast<std::uintmax_t>(std::numeric_limits<int>::max()))
                    return std::unexpected(read_failure::undecodable);

                // Web builds don't catch exceptions by default, so running out of memory must not throw
                file_bytes bytes;
                bytes.m_size = static_cast<std::size_t>(size);
                bytes.m_data.reset(new (std::nothrow) unsigned char[bytes.m_size]);
                if (!bytes.m_data) return std::unexpected(read_failure::undecodable);

                std::ifstream file(filename, std::ios::binary);
                if (!file.read(reinterpret_cast<char *>(bytes.m_data.get()),
                               static_cast<std::streamsize>(bytes.m_size)))
                    return std::unexpected(read_failure::unreadable);
                return bytes;
            }
        } // namespace

        audio_data::audio_data(ALvoid *pcm_data,
                               ALsizei pcm_data_size,
                               ALsizei channels,
                               ALsizei bits_per_sample,
                               ALsizei sample_rate,
                               audio_format source_format)
            : m_pcm_data(pcm_data), m_pcm_data_size(pcm_data_size), m_channels(channels),
              m_bits_per_sample(bits_per_sample), m_sample_rate(sample_rate), m_source_format(source_format)
        {
            m_openal_format = calculate_openal_format(m_channels, m_bits_per_sample);
            ALsizei bytes_per_sample = (m_bits_per_sample / 8) * m_channels;
            m_duration = static_cast<ALfloat>(m_pcm_data_size) / (bytes_per_sample * m_sample_rate);
        }

        void audio_data::cleanup()
        {
            if (!m_pcm_data) return;

            switch (m_source_format)
            {
                case audio_format::wav:
                    drwav_free(m_pcm_data, nullptr);
                    break;
                case audio_format::mp3:
                    drmp3_free(m_pcm_data, nullptr);
                    break;
                case audio_format::ogg:
                    std::free(m_pcm_data);
                    break;
                case audio_format::unsupported:
                    std::unreachable();
            }
        }

        ALenum audio_data::calculate_openal_format(ALsizei channels, ALsizei bits_per_sample)
        {
            if (channels == 1)
            {
                if (bits_per_sample == 8) return AL_FORMAT_MONO8;
                if (bits_per_sample == 16) return AL_FORMAT_MONO16;
            }
            else if (channels == 2)
            {
                if (bits_per_sample == 8) return AL_FORMAT_STEREO8;
                if (bits_per_sample == 16) return AL_FORMAT_STEREO16;
            }

            return AL_NONE;
        }

        audio_data::audio_data(audio_data &&other) noexcept
            : m_pcm_data(std::exchange(other.m_pcm_data, nullptr)), m_pcm_data_size(other.m_pcm_data_size),
              m_channels(other.m_channels), m_bits_per_sample(other.m_bits_per_sample),
              m_sample_rate(other.m_sample_rate), m_duration(other.m_duration), m_openal_format(other.m_openal_format),
              m_source_format(other.m_source_format)
        {
        }

        audio_data &audio_data::operator=(audio_data &&other) noexcept
        {
            if (this == &other) return *this;

            cleanup();

            m_pcm_data = std::exchange(other.m_pcm_data, nullptr);
            m_pcm_data_size = other.m_pcm_data_size;
            m_channels = other.m_channels;
            m_bits_per_sample = other.m_bits_per_sample;
            m_sample_rate = other.m_sample_rate;
            m_duration = other.m_duration;
            m_openal_format = other.m_openal_format;
            m_source_format = other.m_source_format;

            return *this;
        }

        audio_data::~audio_data()
        {
            cleanup();
        }

        std::expected<audio_data, error> audio_data::load_from_file(const std::filesystem::path &filename)
        {
            const std::string name = path_text(filename);
            std::error_code ec;
            bool exists = std::filesystem::exists(filename, ec);
            if (ec)
                return std::unexpected(error_handler::make_filesystem_error("audio_data::load_from_file", name, ec));
            if (!exists)
                return std::unexpected(error_handler::make_error(
                    error_code::file_not_found, "audio_data::load_from_file: File does not exist: \"" + name + "\""));

            bool is_regular = std::filesystem::is_regular_file(filename, ec);
            if (ec)
                return std::unexpected(error_handler::make_filesystem_error("audio_data::load_from_file", name, ec));
            if (!is_regular)
                return std::unexpected(error_handler::make_error(
                    error_code::invalid_argument, "audio_data::load_from_file: Not a regular file: \"" + name + "\""));

            const auto bytes = read_file(filename);
            if (!bytes)
            {
                if (bytes.error() == read_failure::unreadable)
                    return std::unexpected(error_handler::make_error(
                        error_code::filesystem_error, "audio_data::load_from_file: Failed to read: " + name));
                return std::unexpected(error_handler::make_error(
                    error_code::audio_decode_failure, "audio_data::load_from_file: File is too large: " + name));
            }

            auto data = [&]() -> std::expected<audio_data, error>
            {
                switch (detect_bytes_format(bytes->view()))
                {
                    case audio_format::wav:
                        return decode_wav(bytes->view(), filename);
                    case audio_format::mp3:
                        return decode_mp3(bytes->view(), filename);
                    case audio_format::ogg:
                        return decode_ogg(bytes->view(), filename);
                    case audio_format::unsupported:
                        return std::unexpected(
                            error_handler::make_error(error_code::unsupported_format,
                                                      "audio_data::load_from_file: Unsupported audio format: " + name));
                }
                std::unreachable();
            }();
            if (data && data->get_openal_format() == AL_NONE)
                return std::unexpected(error_handler::make_error(
                    error_code::unsupported_format,
                    "audio_data::load_from_file: Only mono and stereo are supported: " + name));

            return data;
        }

        std::expected<audio_data, error> audio_data::load_from_wav(const std::filesystem::path &filename)
        {
            const auto bytes = read_file(filename);
            if (!bytes)
                return std::unexpected(error_handler::make_audio_decode_error(path_text(filename), audio_format::wav,
                                                                              audio_decoder_operation::decode_audio));
            return decode_wav(bytes->view(), filename);
        }

        std::expected<audio_data, error> audio_data::load_from_ogg(const std::filesystem::path &filename)
        {
            const auto bytes = read_file(filename);
            if (!bytes)
                return std::unexpected(error_handler::make_audio_decode_error(path_text(filename), audio_format::ogg,
                                                                              audio_decoder_operation::decode_audio));
            return decode_ogg(bytes->view(), filename);
        }

        std::expected<audio_data, error> audio_data::load_from_mp3(const std::filesystem::path &filename)
        {
            const auto bytes = read_file(filename);
            if (!bytes)
                return std::unexpected(error_handler::make_audio_decode_error(path_text(filename), audio_format::mp3,
                                                                              audio_decoder_operation::decode_audio));
            return decode_mp3(bytes->view(), filename);
        }

        std::expected<audio_data, error> audio_data::decode_wav(std::span<const unsigned char> bytes,
                                                                const std::filesystem::path &filename)
        {
            unsigned int channels, sample_rate;
            drwav_uint64 total_frame_count;

            drwav_int16 *pcm_data = drwav_open_memory_and_read_pcm_frames_s16(
                bytes.data(), bytes.size(), &channels, &sample_rate, &total_frame_count, nullptr);
            // A file cut right after its header opens with no frames
            if (!pcm_data || total_frame_count == 0)
            {
                drwav_free(pcm_data, nullptr);
                return std::unexpected(error_handler::make_audio_decode_error(path_text(filename), audio_format::wav,
                                                                              audio_decoder_operation::decode_audio));
            }

            ALsizei pcm_data_size = static_cast<ALsizei>(total_frame_count * channels * sizeof(drwav_int16));

            return audio_data(pcm_data, pcm_data_size, static_cast<ALsizei>(channels), 16,
                              static_cast<ALsizei>(sample_rate), audio_format::wav);
        }

        std::expected<audio_data, error> audio_data::decode_ogg(std::span<const unsigned char> bytes,
                                                                const std::filesystem::path &filename)
        {
            int channels, sample_rate;
            short *pcm_data = nullptr;
            int total_frame_count = stb_vorbis_decode_memory(bytes.data(), static_cast<int>(bytes.size()), &channels,
                                                             &sample_rate, &pcm_data);
            if (total_frame_count <= 0 || !pcm_data)
            {
                std::free(pcm_data);
                return std::unexpected(error_handler::make_audio_decode_error(path_text(filename), audio_format::ogg,
                                                                              audio_decoder_operation::decode_audio));
            }

            ALsizei pcm_data_size = static_cast<ALsizei>(total_frame_count * channels * sizeof(short));

            return audio_data(pcm_data, pcm_data_size, static_cast<ALsizei>(channels), 16,
                              static_cast<ALsizei>(sample_rate), audio_format::ogg);
        }

        std::expected<audio_data, error> audio_data::decode_mp3(std::span<const unsigned char> bytes,
                                                                const std::filesystem::path &filename)
        {
            drmp3_config config;
            drmp3_uint64 total_frame_count;

            drmp3_int16 *pcm_data = drmp3_open_memory_and_read_pcm_frames_s16(bytes.data(), bytes.size(), &config,
                                                                              &total_frame_count, nullptr);
            if (!pcm_data)
                return std::unexpected(error_handler::make_audio_decode_error(path_text(filename), audio_format::mp3,
                                                                              audio_decoder_operation::decode_audio));

            ALsizei pcm_data_size = static_cast<ALsizei>(total_frame_count * config.channels * sizeof(drmp3_int16));

            return audio_data(pcm_data, pcm_data_size, static_cast<ALsizei>(config.channels), 16,
                              static_cast<ALsizei>(config.sampleRate), audio_format::mp3);
        }

        ALvoid *audio_data::get_pcm_data() const noexcept
        {
            return m_pcm_data;
        }

        ALsizei audio_data::get_pcm_data_size() const noexcept
        {
            return m_pcm_data_size;
        }

        ALsizei audio_data::get_channels() const noexcept
        {
            return m_channels;
        }

        ALsizei audio_data::get_bits_per_sample() const noexcept
        {
            return m_bits_per_sample;
        }

        ALsizei audio_data::get_sample_rate() const noexcept
        {
            return m_sample_rate;
        }

        ALfloat audio_data::get_duration() const noexcept
        {
            return m_duration;
        }

        ALenum audio_data::get_openal_format() const noexcept
        {
            return m_openal_format;
        }

        audio_format audio_data::get_source_format() const noexcept
        {
            return m_source_format;
        }

        ALboolean audio_data::is_valid() const noexcept
        {
            return m_pcm_data != nullptr && m_pcm_data_size > 0;
        }

        bool audio_data::is_valid_wav(std::span<const unsigned char> bytes)
        {
            drwav wav;
            bool valid = drwav_init_memory(&wav, bytes.data(), bytes.size(), nullptr);
            if (valid) drwav_uninit(&wav);
            return valid;
        }

        bool audio_data::is_valid_mp3(std::span<const unsigned char> bytes)
        {
            drmp3 mp3;
            bool valid = drmp3_init_memory(&mp3, bytes.data(), bytes.size(), nullptr);
            if (valid) drmp3_uninit(&mp3);
            return valid;
        }

        bool audio_data::is_valid_ogg(std::span<const unsigned char> bytes)
        {
            stb_vorbis *vorbis = stb_vorbis_open_memory(bytes.data(), static_cast<int>(bytes.size()), nullptr, nullptr);
            if (!vorbis) return false;

            stb_vorbis_info info = stb_vorbis_get_info(vorbis);
            stb_vorbis_close(vorbis);
            return info.channels > 0 && info.sample_rate > 0;
        }

        audio_format audio_data::detect_bytes_format(std::span<const unsigned char> bytes)
        {
            if (is_valid_wav(bytes)) return audio_format::wav;
            // The MP3 check searches the whole file for a frame, so it goes last
            if (is_valid_ogg(bytes)) return audio_format::ogg;
            if (is_valid_mp3(bytes)) return audio_format::mp3;
            return audio_format::unsupported;
        }

        audio_format audio_data::detect_format(const std::filesystem::path &filename)
        {
            const auto bytes = read_file(filename);
            return bytes ? detect_bytes_format(bytes->view()) : audio_format::unsupported;
        }
    } // namespace internal
} // namespace soundcoe
