#include <soundcoe/utils/paths.hpp>

namespace soundcoe
{
    namespace internal
    {
        std::string path_text(const std::filesystem::path &path)
        {
            const auto text = path.u8string();
            return std::string(text.begin(), text.end());
        }
    } // namespace internal
} // namespace soundcoe
