#include <soundcoe/core/error.hpp>
#include <soundcoe/core/types.hpp>
#include <soundcoe/resources/cache_index.hpp>
#include <soundcoe/utils/paths.hpp>
#include <gtest/gtest.h>
#include <testcoe.hpp>
#include <utils/test_audio_files.hpp>
#include <algorithm>
#include <cstddef>
#include <filesystem>
#include <initializer_list>
#include <string>
#include <system_error>
#include <vector>

using namespace soundcoe;
using namespace soundcoe::internal;

namespace
{
    bool unused(const std::string &)
    {
        return false;
    }
} // namespace

//==============================================================================
//             CacheIndexTests - scenes, file lookup and eviction
//==============================================================================

TESTCOE_DESCRIBE_SUITE(CacheIndexTests, "scenes, file lookup and eviction tests");

class CacheIndexTests : public ::testing::Test
{
protected:
    std::filesystem::path m_root;

    void SetUp() override
    {
        test_audio_files::create_test_files();
        m_root = std::filesystem::absolute(test_audio_files::s_test_root_dir).lexically_normal();
    }

    void TearDown() override { test_audio_files::cleanup(); }

    // The real keys use backslashes on Windows, make_preferred() does the same here.
    [[nodiscard]] std::string key(const std::string &file) const { return (m_root / file).make_preferred().string(); }

    // Loads a scene the way the owner does, with every file counted as 1 byte.
    void load_scene(cache_index &index, const std::string &scene)
    {
        auto keys = cache_index::scan_scene(m_root, scene);
        ASSERT_TRUE(keys);
        for (const auto &file : *keys)
            ASSERT_TRUE(index.insert(file, 1, 1, unused));
        index.add_scene(scene, *keys);
    }
};

//==============================================================================
//                                    Scenes
//==============================================================================

TEST_F(CacheIndexTests, ScanScene)
{
    // Test 1: every file is listed, subfolders included
    {
        std::filesystem::create_directories(m_root / "nested" / "sfx");
        test_audio_files::create_wav_file(m_root / "nested" / "top.wav", 1000);
        test_audio_files::create_wav_file(m_root / "nested" / "sfx" / "deep.wav", 1000);

        auto keys = cache_index::scan_scene(m_root, "nested");

        ASSERT_TRUE(keys);
        std::ranges::sort(*keys);
        EXPECT_EQ(*keys, (std::vector<std::string>{key("nested/sfx/deep.wav"), key("nested/top.wav")}));
    }

    // Test 2: a folder with no files is not an error
    {
        std::filesystem::create_directories(m_root / "empty");

        auto keys = cache_index::scan_scene(m_root, "empty");

        ASSERT_TRUE(keys);
        EXPECT_TRUE(keys->empty());
    }

    // Test 3: missing and empty names, and a file instead of a folder
    {
        auto missing = cache_index::scan_scene(m_root, "nonexistent");
        ASSERT_FALSE(missing);
        EXPECT_EQ(missing.error().code, error_code::directory_not_found);

        auto empty = cache_index::scan_scene(m_root, "");
        ASSERT_FALSE(empty);
        EXPECT_EQ(empty.error().code, error_code::invalid_argument);

        auto file = cache_index::scan_scene(m_root, "sounds/test1.wav");
        ASSERT_FALSE(file);
        EXPECT_EQ(file.error().code, error_code::directory_not_found);
    }
}

TEST_F(CacheIndexTests, Scenes)
{
    // Test 1: add and remove a scene
    {
        cache_index index(m_root, UNLIMITED_CACHE);
        load_scene(index, "sounds");
        EXPECT_TRUE(index.is_scene_loaded("sounds"));
        const std::size_t cached = index.get_file_count();
        EXPECT_GT(cached, 0);

        auto removed = index.remove_scene("sounds");

        EXPECT_EQ(removed.size(), cached);
        EXPECT_FALSE(index.is_scene_loaded("sounds"));
        EXPECT_EQ(index.get_file_count(), 0);
        EXPECT_EQ(index.get_size_bytes(), 0);
    }

    // Test 2: a scene with no files is loaded
    {
        std::filesystem::create_directories(m_root / "empty");
        cache_index index(m_root, UNLIMITED_CACHE);
        load_scene(index, "empty");

        EXPECT_TRUE(index.is_scene_loaded("empty"));
        EXPECT_TRUE(index.remove_scene("empty").empty());
        EXPECT_FALSE(index.is_scene_loaded("empty"));
    }

    // Test 3: removing a scene that isn't loaded does nothing
    {
        cache_index index(m_root, UNLIMITED_CACHE);
        load_scene(index, "sounds");

        EXPECT_TRUE(index.remove_scene("music").empty());
        EXPECT_TRUE(index.remove_scene("").empty());
        EXPECT_FALSE(index.is_scene_loaded(""));
        EXPECT_TRUE(index.is_scene_loaded("sounds"));
    }

    // Test 4: "scene1" does not remove the files of "scene10", with or without a trailing slash
    for (const std::string name : {"scene1", "scene1/"})
    {
        SCOPED_TRACE(name);
        cache_index index(m_root, UNLIMITED_CACHE);
        index.add_scene(name, {});
        index.add_scene("scene10", {});
        ASSERT_TRUE(index.insert(key("scene1/a.wav"), 1, 1, unused));
        ASSERT_TRUE(index.insert(key("scene10/a.wav"), 1, 2, unused));

        EXPECT_EQ(index.remove_scene(name), std::vector<std::string>{key("scene1/a.wav")});
        EXPECT_TRUE(index.contains(key("scene10/a.wav")));
    }

    // Test 5: a file deleted from disk is still removed with its scene
    {
        std::filesystem::create_directories(m_root / "scratch");
        test_audio_files::create_wav_file(m_root / "scratch" / "gone.wav", 1000);
        cache_index index(m_root, UNLIMITED_CACHE);
        load_scene(index, "scratch");
        std::filesystem::remove(m_root / "scratch" / "gone.wav");

        EXPECT_EQ(index.remove_scene("scratch"), std::vector<std::string>{key("scratch/gone.wav")});
        EXPECT_EQ(index.get_size_bytes(), 0);
    }
}

//==============================================================================
//                                 File Lookup
//==============================================================================

TEST_F(CacheIndexTests, FindFile)
{
    // Test 1: a file is found only through a loaded scene
    {
        cache_index index(m_root, UNLIMITED_CACHE);

        auto before = index.find_file("test1.wav");
        ASSERT_FALSE(before);
        EXPECT_EQ(before.error().code, error_code::file_not_found);

        index.add_scene("sounds", {});
        auto found = index.find_file("test1.wav");
        ASSERT_TRUE(found);
        EXPECT_EQ(*found, key("sounds/test1.wav"));
        EXPECT_FALSE(index.find_file("nonexistent.wav"));
        EXPECT_FALSE(index.find_file(""));
    }

    // Test 2: the scene loaded first wins
    {
        for (const char *scene : {"first", "second"})
        {
            std::filesystem::create_directories(m_root / scene);
            test_audio_files::create_wav_file(m_root / scene / "same.wav", 1000);
        }
        cache_index index(m_root, UNLIMITED_CACHE);
        index.add_scene("second", {});
        index.add_scene("first", {});

        auto found = index.find_file("same.wav");

        ASSERT_TRUE(found);
        EXPECT_EQ(*found, key("second/same.wav"));
    }

    // Test 3: a cached file is found even when it is gone from disk
    {
        cache_index index(m_root, UNLIMITED_CACHE);
        index.add_scene("sounds", {});
        ASSERT_TRUE(index.insert(key("sounds/gone.wav"), 1, 1, unused));

        auto found = index.find_file("gone.wav");

        ASSERT_TRUE(found);
        EXPECT_EQ(*found, key("sounds/gone.wav"));
    }

    // Test 4: a listed file is found after it is deleted from disk
    {
        std::filesystem::create_directories(m_root / "listed");
        test_audio_files::create_wav_file(m_root / "listed" / "deleted.wav", 1000);
        auto keys = cache_index::scan_scene(m_root, "listed");
        ASSERT_TRUE(keys);
        cache_index index(m_root, UNLIMITED_CACHE);
        index.add_scene("listed", *keys);
        std::filesystem::remove(m_root / "listed" / "deleted.wav");

        auto found = index.find_file("deleted.wav");

        ASSERT_TRUE(found);
        EXPECT_EQ(*found, key("listed/deleted.wav"));
    }

    // Test 5: a file added after the load is found, and still found after it is deleted again
    {
        cache_index index(m_root, UNLIMITED_CACHE);
        index.add_scene("sounds", {});
        EXPECT_FALSE(index.find_file("later.wav"));

        test_audio_files::create_wav_file(m_root / "sounds" / "later.wav", 1000);
        EXPECT_TRUE(index.find_file("later.wav"));
        std::filesystem::remove(m_root / "sounds" / "later.wav");

        auto found = index.find_file("later.wav");
        ASSERT_TRUE(found);
        EXPECT_EQ(*found, key("sounds/later.wav"));
    }

    // Test 6: a file added to an earlier scene doesn't replace the listed one of a later scene
    {
        for (const char *scene : {"earlier", "later"})
            std::filesystem::create_directories(m_root / scene);
        test_audio_files::create_wav_file(m_root / "later" / "shared.wav", 1000);
        cache_index index(m_root, UNLIMITED_CACHE);
        load_scene(index, "earlier");
        load_scene(index, "later");
        test_audio_files::create_wav_file(m_root / "earlier" / "shared.wav", 1000);

        auto found = index.find_file("shared.wav");

        ASSERT_TRUE(found);
        EXPECT_EQ(*found, key("later/shared.wav"));
    }
}

//==============================================================================
//                                 Running Loads
//==============================================================================

TEST_F(CacheIndexTests, RunningLoads)
{
    // Test 1: removing a scene ends its loads, drops the files cached so far and leaves other loads alone
    {
        cache_index index(m_root, UNLIMITED_CACHE);
        index.begin_load(1, "sounds");
        index.begin_load(2, "sounds");
        index.begin_load(3, "music");
        ASSERT_TRUE(index.insert(key("sounds/test1.wav"), 1, 1, unused));
        ASSERT_TRUE(index.insert(key("music/music1.wav"), 1, 2, unused));

        EXPECT_EQ(index.remove_scene("sounds"), std::vector<std::string>{key("sounds/test1.wav")});

        EXPECT_FALSE(index.is_load_running(1));
        EXPECT_FALSE(index.is_load_running(2));
        EXPECT_TRUE(index.is_load_running(3));
        EXPECT_TRUE(index.contains(key("music/music1.wav")));
        EXPECT_FALSE(index.is_scene_loaded("sounds"));
    }

    // Test 2: a scene that is loaded and loading again is removed with its load
    {
        cache_index index(m_root, UNLIMITED_CACHE);
        load_scene(index, "sounds");
        index.begin_load(1, "sounds");

        EXPECT_FALSE(index.remove_scene("sounds").empty());

        EXPECT_FALSE(index.is_load_running(1));
        EXPECT_FALSE(index.is_scene_loaded("sounds"));
    }

    // Test 3: end_load ends only its own load, and a scene that isn't loading anymore keeps its files
    {
        cache_index index(m_root, UNLIMITED_CACHE);
        index.begin_load(1, "sounds");
        index.begin_load(2, "sounds");
        ASSERT_TRUE(index.insert(key("sounds/test1.wav"), 1, 1, unused));

        index.end_load(1);
        EXPECT_FALSE(index.is_load_running(1));
        EXPECT_TRUE(index.is_load_running(2));

        index.end_load(2);
        EXPECT_TRUE(index.remove_scene("sounds").empty());
        EXPECT_TRUE(index.contains(key("sounds/test1.wav")));
    }

    // Test 4: a load with an empty name doesn't let an unload of it empty the cache
    {
        cache_index index(m_root, UNLIMITED_CACHE);
        load_scene(index, "sounds");
        index.begin_load(1, "");

        EXPECT_TRUE(index.remove_scene("").empty());
        EXPECT_TRUE(index.contains(key("sounds/test1.wav")));
    }

    // Test 5: a file of a loading scene gives invalid_state until the load ends, a name it doesn't have is not found
    {
        cache_index index(m_root, UNLIMITED_CACHE);
        index.begin_load(1, "sounds");

        auto loading = index.find_file("test1.wav");
        ASSERT_FALSE(loading);
        EXPECT_EQ(loading.error().code, error_code::invalid_state);

        auto unknown = index.find_file("nonexistent.wav");
        ASSERT_FALSE(unknown);
        EXPECT_EQ(unknown.error().code, error_code::file_not_found);

        index.end_load(1);
        auto ended = index.find_file("test1.wav");
        ASSERT_FALSE(ended);
        EXPECT_EQ(ended.error().code, error_code::file_not_found);
    }

    // Test 6: a loaded scene wins over a loading one when both have the name
    {
        for (const char *scene : {"loading", "loaded"})
        {
            std::filesystem::create_directories(m_root / scene);
            test_audio_files::create_wav_file(m_root / scene / "both.wav", 1000);
        }
        cache_index index(m_root, UNLIMITED_CACHE);
        index.begin_load(1, "loading");
        index.add_scene("loaded", {});

        auto found = index.find_file("both.wav");

        ASSERT_TRUE(found);
        EXPECT_EQ(*found, key("loaded/both.wav"));
    }

    // Test 7: a load with an empty or invalid name has no files. The empty one would match from the audio root.
    for (const std::string name : {"", "\xFF"})
    {
        SCOPED_TRACE(::testing::PrintToString(name));
        cache_index index(m_root, UNLIMITED_CACHE);
        index.begin_load(1, name);

        auto found = index.find_file("sounds/test1.wav");

        ASSERT_FALSE(found);
        EXPECT_EQ(found.error().code, error_code::file_not_found);
    }
}

//==============================================================================
//                                   Eviction
//==============================================================================

TEST_F(CacheIndexTests, Eviction)
{
    // Test 1: the file used longest ago goes first, and only as many as needed
    {
        cache_index index(m_root, 10);
        ASSERT_TRUE(index.insert("a", 4, 1, unused));
        ASSERT_TRUE(index.insert("b", 4, 2, unused));
        index.mark_used("a");
        index.mark_used("unknown");

        auto evicted = index.insert("c", 4, 3, unused);

        ASSERT_TRUE(evicted);
        EXPECT_EQ(*evicted, std::vector<std::string>{"b"});
        EXPECT_TRUE(index.contains("a"));
        EXPECT_FALSE(index.contains("b"));
        EXPECT_EQ(index.get_size_bytes(), 8);
    }

    // Test 2: a file over the limit is refused, one exactly at the limit fits
    {
        cache_index index(m_root, 10);
        ASSERT_TRUE(index.insert("a", 5, 1, unused));

        auto too_big = index.insert("b", 11, 2, unused);
        ASSERT_FALSE(too_big);
        EXPECT_EQ(too_big.error().code, error_code::resource_exhausted);
        EXPECT_TRUE(index.contains("a"));

        auto fits = index.insert("c", 10, 3, unused);
        ASSERT_TRUE(fits);
        EXPECT_EQ(*fits, std::vector<std::string>{"a"});
        EXPECT_EQ(index.get_size_bytes(), 10);
    }

    // Test 3: a refused file changes nothing, not even the unused file it could have evicted
    {
        auto b_in_use = [](const std::string &file) { return file == "b"; };
        cache_index index(m_root, 13);
        ASSERT_TRUE(index.insert("a", 5, 1, unused));
        ASSERT_TRUE(index.insert("b", 8, 2, unused));

        auto refused = index.insert("c", 6, 3, b_in_use);

        ASSERT_FALSE(refused);
        EXPECT_EQ(refused.error().code, error_code::resource_exhausted);
        EXPECT_TRUE(index.contains("a"));
        EXPECT_TRUE(index.contains("b"));
        EXPECT_FALSE(index.contains("c"));
        EXPECT_EQ(index.get_size_bytes(), 13);
    }

    // Test 4: the unlimited cache never evicts
    {
        cache_index index(m_root, UNLIMITED_CACHE);
        for (std::size_t i = 0; i < 100; ++i)
        {
            auto evicted = index.insert(std::to_string(i), 1024 * 1024, i, unused);
            ASSERT_TRUE(evicted);
            EXPECT_TRUE(evicted->empty());
        }
        EXPECT_EQ(index.get_file_count(), 100);
    }
}

TEST_F(CacheIndexTests, RemoveUpload)
{
    cache_index index(m_root, 10);
    ASSERT_TRUE(index.insert("a", 5, 1, unused));
    index.remove_upload("a", 1);
    ASSERT_FALSE(index.contains("a"));
    EXPECT_EQ(index.get_size_bytes(), 0);
    ASSERT_TRUE(index.insert("a", 5, 2, unused));

    // Test 1: an old command number does not remove the newer upload
    {
        index.remove_upload("a", 1);
        EXPECT_TRUE(index.contains("a"));
        EXPECT_EQ(index.get_size_bytes(), 5);
    }

    // Test 2: an unknown file is ignored
    {
        index.remove_upload("unknown", 2);
        EXPECT_EQ(index.get_file_count(), 1);
    }
}

//==============================================================================
//                              Filesystem Errors
//==============================================================================

TEST_F(CacheIndexTests, FilesystemErrors)
{
#ifdef _WIN32
    GTEST_SKIP() << "Long names and symlink loops fail differently on Windows";
#endif

#ifndef __EMSCRIPTEN__
    // Test 1: a name over the filesystem limit gives a filesystem error (web says not found)
    {
        auto r = cache_index::scan_scene(m_root, std::string(300, 'a'));

        ASSERT_FALSE(r);
        EXPECT_EQ(r.error().code, error_code::filesystem_error);
    }
#endif

    // Test 2: a long file name is simply not found
    {
        cache_index index(m_root, UNLIMITED_CACHE);
        index.add_scene("sounds", {});

        auto r = index.find_file(std::string(300, 'a') + ".wav");

        ASSERT_FALSE(r);
        EXPECT_EQ(r.error().code, error_code::file_not_found);
    }

    // Test 3: a symlink loop is skipped while scanning
    {
        auto loop_dir = m_root / "loops";
        std::filesystem::create_directories(loop_dir);
        std::error_code ec;
        std::filesystem::create_symlink("loop.wav", loop_dir / "loop.wav", ec);
        ASSERT_FALSE(ec);

        auto keys = cache_index::scan_scene(m_root, "loops");

        ASSERT_TRUE(keys);
        EXPECT_TRUE(keys->empty());
    }
}

//==============================================================================
//                                     Names
//==============================================================================

TEST_F(CacheIndexTests, NonEnglishNames)
{
    const std::filesystem::path scene(u8"\u97f3");
    const std::filesystem::path file(u8"\u0437\u0432\u0443\u043a.wav");
    std::filesystem::create_directories(m_root / scene);
    test_audio_files::create_wav_file(m_root / scene / file, 1000);
    const std::string scene_name = "\xE9\x9F\xB3";
    const std::string file_name = "\xD0\xB7\xD0\xB2\xD1\x83\xD0\xBA.wav";
    const std::string expected = path_text(m_root / scene / file);

    cache_index index(m_root, UNLIMITED_CACHE);

    // Test 1: the scene is scanned and its file found by the UTF-8 name
    {
        load_scene(index, scene_name);
        auto found = index.find_file(file_name);
        ASSERT_TRUE(found);
        EXPECT_EQ(*found, expected);
    }

    // Test 2: removing the scene removes its files
    {
        EXPECT_EQ(index.remove_scene(scene_name), std::vector<std::string>{expected});
        EXPECT_EQ(index.get_file_count(), 0);
    }
}

TEST_F(CacheIndexTests, InvalidNames)
{
    cache_index index(m_root, UNLIMITED_CACHE);
    index.add_scene("sounds", {});

    // Test 1: a stray byte, a cut sequence, an overlong form, a surrogate and a code point over the limit
    {
        for (const std::string name : {"\xFF", "\x80", "\xC3", "\xE0\x80\x80", "\xED\xA0\x80", "\xF0\x80\x80\x80",
                                       "\xF4\x90\x80\x80", "\xC3\x28"})
        {
            SCOPED_TRACE(::testing::PrintToString(name));
            auto found = index.find_file(name);
            ASSERT_FALSE(found);
            EXPECT_EQ(found.error().code, error_code::invalid_argument);

            auto keys = cache_index::scan_scene(m_root, name);
            ASSERT_FALSE(keys);
            EXPECT_EQ(keys.error().code, error_code::invalid_argument);
        }
    }

    // Test 2: the first and last code points of each length are valid
    {
        for (const std::string name : {"\xC2\x80", "\xDF\xBF", "\xE0\xA0\x80", "\xED\x9F\xBF", "\xEF\xBF\xBF",
                                       "\xF0\x90\x80\x80", "\xF4\x8F\xBF\xBF"})
        {
            SCOPED_TRACE(::testing::PrintToString(name));
            auto found = index.find_file(name);
            ASSERT_FALSE(found);
            EXPECT_EQ(found.error().code, error_code::file_not_found);
        }
    }

    // Test 3: a load of an invalid name can be removed while it runs
    {
        index.begin_load(1, "\xFF");
        EXPECT_TRUE(index.remove_scene("\xFF").empty());
    }
}

#ifdef __linux__
// Other filesystems refuse such names, or store them as UTF-16
TEST_F(CacheIndexTests, ScanSkipsNamesThatAreNotUtf8)
{
    const auto scene = m_root / "bytes";
    std::filesystem::create_directories(scene / "\xFF");
    test_audio_files::create_wav_file(scene / "good.wav", 1000);
    test_audio_files::create_wav_file(scene / "bad\xFF.wav", 1000);
    test_audio_files::create_wav_file(scene / "\xFF" / "inside.wav", 1000);

    auto keys = cache_index::scan_scene(m_root, "bytes");

    ASSERT_TRUE(keys);
    EXPECT_EQ(*keys, std::vector<std::string>{key("bytes/good.wav")});
}
#endif
