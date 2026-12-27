#include <soundcoe/utils/paths.hpp>
#include <soundcoe/core/error_handler.hpp>
#include <soundcoe/core/fail_point.hpp>
#include <soundcoe_config.hpp>
#include <cstddef>
#include <format>
#include <system_error>

#if SOUNDCOE_LOGGING
    #include <logcoe.hpp>
#endif

// logcoe has ERROR and DEBUG enumerators that don't compile after the Windows headers,
// so the soundcoe and logcoe headers stay above this block
#if defined(_WIN32)
    #ifndef NOMINMAX
        #define NOMINMAX
    #endif
    #ifndef WIN32_LEAN_AND_MEAN
        #define WIN32_LEAN_AND_MEAN
    #endif
    #include <windows.h>
#elif defined(__APPLE__)
    #include <mach-o/dyld.h>
    #include <cstdint>
#endif

namespace soundcoe
{
    namespace internal
    {
        namespace
        {
            [[nodiscard]] bool is_utf8(std::string_view text)
            {
                for (std::size_t i = 0; i < text.size();)
                {
                    const auto lead = static_cast<unsigned char>(text[i]);
                    std::size_t length = 1;
                    // Range of the second byte, narrower for some leads to refuse overlong forms and surrogates
                    unsigned char low = 0x80;
                    unsigned char high = 0xBF;
                    if (lead >= 0xC2 && lead <= 0xDF)
                        length = 2;
                    else if (lead >= 0xE0 && lead <= 0xEF)
                    {
                        length = 3;
                        if (lead == 0xE0) low = 0xA0;
                        if (lead == 0xED) high = 0x9F;
                    }
                    else if (lead >= 0xF0 && lead <= 0xF4)
                    {
                        length = 4;
                        if (lead == 0xF0) low = 0x90;
                        if (lead == 0xF4) high = 0x8F;
                    }
                    else if (lead >= 0x80)
                        return false;

                    if (text.size() - i < length) return false;
                    for (std::size_t j = 1; j < length; ++j)
                    {
                        const auto next = static_cast<unsigned char>(text[i + j]);
                        if (next < low || next > high) return false;
                        low = 0x80;
                        high = 0xBF;
                    }
                    i += length;
                }
                return true;
            }
        } // namespace

        std::optional<std::filesystem::path> to_path(std::string_view name)
        {
            // MSVC throws for invalid bytes, libstdc++ on Linux takes them
            if (!is_utf8(name)) return std::nullopt;
            return std::filesystem::path(std::u8string(name.begin(), name.end()));
        }

        std::filesystem::path from_key(const std::string &key)
        {
#ifdef _WIN32
            return std::filesystem::path(std::u8string(key.begin(), key.end()));
#else
            return std::filesystem::path(key);
#endif
        }

        std::optional<std::string> to_key(const std::filesystem::path &path)
        {
#ifdef _WIN32
            // A lone surrogate either throws or comes out as invalid UTF-8
            try
            {
                const auto text = path.u8string();
                std::string key(text.begin(), text.end());
                if (!is_utf8(key)) return std::nullopt;
                return key;
            }
            catch (const std::system_error &)
            {
                return std::nullopt;
            }
#else
            return path.native();
#endif
        }

        std::string path_text(const std::filesystem::path &path)
        {
            return to_key(path).value_or("<unprintable path>");
        }

        std::expected<std::filesystem::path, error> executable_directory()
        {
#if defined(_WIN32) || defined(__APPLE__) || (defined(__linux__) && !defined(__ANDROID__))
    #if defined(_WIN32)
            std::wstring buffer(MAX_PATH, L'\0');
            DWORD length = 0;
            while ((length = GetModuleFileNameW(nullptr, buffer.data(), static_cast<DWORD>(buffer.size()))) ==
                   buffer.size())
                buffer.resize(buffer.size() * 2);

            if (length == 0 || should_fail(fail_point::executable_path))
                return std::unexpected(error_handler::make_error(
                    error_code::filesystem_error,
                    std::format("paths::executable_directory: Could not find the executable, error {}",
                                GetLastError())));

            buffer.resize(length);
            const std::filesystem::path executable(buffer);
    #else
        #ifdef __APPLE__
            std::uint32_t size = 0;
            _NSGetExecutablePath(nullptr, &size);
            std::string buffer(size, '\0');
            if (_NSGetExecutablePath(buffer.data(), &size) != 0)
                return std::unexpected(error_handler::make_error(
                    error_code::filesystem_error, "paths::executable_directory: Could not find the executable"));

            const char *executable_link = buffer.c_str();
        #else
            const char *executable_link = "/proc/self/exe";
        #endif
            std::error_code ec;
            const auto executable = std::filesystem::canonical(executable_link, ec);
            if (should_fail(fail_point::executable_path)) ec = std::make_error_code(std::errc::io_error);
            if (ec)
                return std::unexpected(error_handler::make_error(
                    error_code::filesystem_error,
                    std::format("paths::executable_directory: Could not find the executable: {}", ec.message())));
    #endif
            auto directory = executable.parent_path();
            logcoe::debug("paths::executable_directory: Executable directory is " + path_text(directory));
            return directory;
#else
            return std::filesystem::path();
#endif
        }
    } // namespace internal
} // namespace soundcoe
