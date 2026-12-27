#pragma once

#include <filesystem>
#include <string>

namespace soundcoe
{
    namespace internal
    {
        // UTF-8. path.string() throws on Windows for letters outside the code page.
        [[nodiscard]] std::string path_text(const std::filesystem::path &path);
    } // namespace internal
} // namespace soundcoe
