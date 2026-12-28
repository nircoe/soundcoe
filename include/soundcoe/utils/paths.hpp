#pragma once

#include <soundcoe/core/error.hpp>
#include <expected>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>

namespace soundcoe
{
    namespace internal
    {
        // For names the caller passes in. Empty when the name isn't valid UTF-8.
        [[nodiscard]] std::optional<std::filesystem::path> to_path(std::string_view name);
        // Turns a key made by to_key() back into its path.
        [[nodiscard]] std::filesystem::path from_key(const std::string &key);
        // UTF-8 on Windows, the path's own bytes elsewhere. Empty when Windows can't convert the path.
        [[nodiscard]] std::optional<std::string> to_key(const std::filesystem::path &path);
        // For logs and errors. path.string() throws on Windows for letters outside the code page.
        [[nodiscard]] std::string path_text(const std::filesystem::path &path);
        // Empty on web and Android, so a relative path stays relative to the working directory.
        [[nodiscard]] std::expected<std::filesystem::path, error> executable_directory();
    } // namespace internal
} // namespace soundcoe
