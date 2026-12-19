#include <soundcoe/core/error.hpp>
#include <soundcoe/core/fail_point.hpp>
#include <soundcoe/core/types.hpp>
#include <soundcoe/resources/resource_manager.hpp>
#include <soundcoe/resources/sound_buffer.hpp>
#include <soundcoe/resources/sound_source.hpp>
#include <gtest/gtest.h>
#include <utils/test_audio_files.hpp>
#include <utils/test_fail_points.hpp>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <functional>
#include <future>
#include <string>
#include <thread>
#include <vector>

using namespace soundcoe;
using namespace soundcoe::internal;

namespace
{
    // Two of these don't fit in a 1 MB cache
    constexpr std::uint32_t LARGE_WAV_BYTES = 600000;
    constexpr std::size_t ONE_MB = 1024 * 1024;

    void create_large_wav(const std::string &directory, const std::string &filename)
    {
        auto directory_path = test_audio_files::s_test_root_dir / directory;
        std::filesystem::create_directories(directory_path);
        test_audio_files::create_sized_wav_file(directory_path / filename, LARGE_WAV_BYTES);
    }
} // namespace

//==============================================================================
//         ResourceManagerTests - resource_manager functionality tests
//==============================================================================

class ResourceManagerTests : public ::testing::Test
{
protected:
    resource_manager m_resource_manager;

    void SetUp() override
    {
        test_audio_files::create_test_files();

        ASSERT_TRUE(m_resource_manager.initialize(test_audio_files::s_test_root_dir.string(), 4, 2));
    }

    void TearDown() override
    {
        m_resource_manager.shutdown();
        test_audio_files::cleanup();
    }

    static void SetUpTestSuite() { test_audio_files::create_test_files(); }

    static void TearDownTestSuite() { test_audio_files::cleanup(); }
};

//==============================================================================
//                                  Lifecycle
//==============================================================================

TEST_F(ResourceManagerTests, Lifecycle)
{
    // Test 1: state right after initialize
    {
        EXPECT_EQ(m_resource_manager.get_active_source_count(), 0);
        EXPECT_EQ(m_resource_manager.get_total_source_count(), 4);
        EXPECT_EQ(m_resource_manager.get_cached_buffer_count(), 0);
        EXPECT_EQ(m_resource_manager.get_cache_size_bytes(), 0);
        EXPECT_TRUE(m_resource_manager.get_loaded_directories().empty());
    }

    // Test 2: operations fail after shutdown
    {
        ASSERT_TRUE(m_resource_manager.preload_directory("sounds"));
        std::size_t pool_index;
        [[maybe_unused]] auto source = m_resource_manager.acquire_source(pool_index, sound_priority::medium);

        EXPECT_NO_THROW(m_resource_manager.shutdown());
        EXPECT_FALSE(m_resource_manager.is_initialized());

        std::size_t new_index;
        auto new_source = m_resource_manager.acquire_source(new_index, sound_priority::medium);
        ASSERT_FALSE(new_source);
        EXPECT_EQ(new_source.error().code, error_code::not_initialized);

        auto buffer = m_resource_manager.get_buffer("sounds/test1.wav");
        ASSERT_FALSE(buffer);
        EXPECT_EQ(buffer.error().code, error_code::not_initialized);
    }

    // Test 3: shutdown can be called repeatedly
    {
        EXPECT_NO_THROW(m_resource_manager.shutdown());
        EXPECT_NO_THROW(m_resource_manager.shutdown());
        EXPECT_FALSE(m_resource_manager.is_initialized());
    }
}

//==============================================================================
//                                 Source Pool
//==============================================================================

TEST_F(ResourceManagerTests, SourcePool)
{
    // Test 1: acquire and release one source
    {
        std::size_t pool_index;
        auto source_opt = m_resource_manager.acquire_source(pool_index, sound_priority::medium);
        EXPECT_TRUE(source_opt.has_value());
        EXPECT_EQ(m_resource_manager.get_active_source_count(), 1);

        if (source_opt.has_value())
        {
            m_resource_manager.release_source(source_opt.value());
            EXPECT_EQ(m_resource_manager.get_active_source_count(), 0);
        }
    }

    // Test 2: high priority replaces a low one in a full pool
    {
        std::vector<std::reference_wrapper<sound_source>> sources;

        for (int i = 0; i < 4; ++i)
        {
            std::size_t pool_index;
            auto source_opt = m_resource_manager.acquire_source(pool_index, sound_priority::low);
            EXPECT_TRUE(source_opt.has_value());
            if (source_opt.has_value()) sources.push_back(source_opt.value());
        }

        EXPECT_EQ(m_resource_manager.get_active_source_count(), 4);

        std::size_t high_pool_index;
        auto high_priority_opt = m_resource_manager.acquire_source(high_pool_index, sound_priority::high);
        EXPECT_TRUE(high_priority_opt.has_value());
        EXPECT_EQ(m_resource_manager.get_active_source_count(), 4);

        if (high_priority_opt.has_value()) m_resource_manager.release_source(high_priority_opt.value());

        for (auto &source : sources)
            m_resource_manager.release_source(source);
    }

    // Test 3: critical priority replaces a low one
    {
        std::vector<std::reference_wrapper<sound_source>> low_sources;

        for (int i = 0; i < 4; ++i)
        {
            std::size_t pool_index;
            auto source_opt = m_resource_manager.acquire_source(pool_index, sound_priority::low);
            if (source_opt.has_value()) low_sources.push_back(source_opt.value());
        }

        std::size_t critical_index;
        auto critical_opt = m_resource_manager.acquire_source(critical_index, sound_priority::critical);
        EXPECT_TRUE(critical_opt.has_value());

        if (critical_opt.has_value()) m_resource_manager.release_source(critical_opt.value());

        for (auto &source : low_sources)
            m_resource_manager.release_source(source);
    }

    // Test 4: low priority fails when the pool is full of high
    {
        std::vector<std::reference_wrapper<sound_source>> sources;
        for (int i = 0; i < 4; ++i)
        {
            std::size_t pool_index;
            auto source = m_resource_manager.acquire_source(pool_index, sound_priority::high);
            ASSERT_TRUE(source);
            sources.push_back(source.value());
        }

        std::size_t low_index;
        auto low_priority = m_resource_manager.acquire_source(low_index, sound_priority::low);
        ASSERT_FALSE(low_priority);
        EXPECT_EQ(low_priority.error().code, error_code::resource_exhausted);
        EXPECT_EQ(m_resource_manager.get_active_source_count(), 4);

        for (auto &source : sources)
            m_resource_manager.release_source(source);
    }
}

//==============================================================================
//                                Buffer Caching
//==============================================================================

TEST_F(ResourceManagerTests, BufferCaching)
{
    // Test 1: buffers are cached and shared
    {
        EXPECT_TRUE(m_resource_manager.preload_directory("sounds"));

        auto buffer_opt1 = m_resource_manager.get_buffer("test1.wav");
        EXPECT_TRUE(buffer_opt1.has_value());
        EXPECT_EQ(m_resource_manager.get_cached_buffer_count(), 2); // test1.wav and test2.wav from directory
        EXPECT_GT(m_resource_manager.get_cache_size_bytes(), 0);

        auto buffer_opt2 = m_resource_manager.get_buffer("test1.wav");
        EXPECT_TRUE(buffer_opt2.has_value());

        if (buffer_opt1.has_value() && buffer_opt2.has_value())
        {
            EXPECT_EQ(&buffer_opt1.value().get(), &buffer_opt2.value().get());
        }

        EXPECT_EQ(m_resource_manager.get_cached_buffer_count(), 2);

        m_resource_manager.release_buffer("test1.wav");
        m_resource_manager.release_buffer("test1.wav");
    }

    // Test 2: reference counts and cleanup
    {
        EXPECT_TRUE(m_resource_manager.preload_directory("sounds"));

        const std::string filename = "test1.wav";

        auto buffer1 = m_resource_manager.get_buffer(filename);
        auto buffer2 = m_resource_manager.get_buffer(filename);
        auto buffer3 = m_resource_manager.get_buffer(filename);

        EXPECT_TRUE(buffer1.has_value());
        EXPECT_TRUE(buffer2.has_value());
        EXPECT_TRUE(buffer3.has_value());
        EXPECT_EQ(m_resource_manager.get_cached_buffer_count(), 2); // test1.wav and test2.wav from directory

        m_resource_manager.release_buffer(filename);
        m_resource_manager.release_buffer(filename);
        EXPECT_EQ(m_resource_manager.get_cached_buffer_count(), 2);

        m_resource_manager.release_buffer(filename);
        buffer1 = m_resource_manager.get_buffer(filename);
        EXPECT_TRUE(buffer1.has_value());
        m_resource_manager.release_buffer(filename);

        EXPECT_EQ(m_resource_manager.get_cached_buffer_count(), 2);
        std::size_t cleaned = m_resource_manager.cleanup_unused_buffers();
        EXPECT_EQ(cleaned, 2); // Both files should be cleaned (both have ref count 0)
        EXPECT_EQ(m_resource_manager.get_cached_buffer_count(), 0);
    }

    // Test 3: cache size stays under the limit
    {
        m_resource_manager.shutdown();
        ASSERT_TRUE(m_resource_manager.initialize(test_audio_files::s_test_root_dir.string(), 4, 1));

        ASSERT_TRUE(m_resource_manager.preload_directory("sounds"));
        ASSERT_TRUE(m_resource_manager.preload_directory("music"));

        std::vector<std::string> files = {"test1.wav", "test2.wav", "music1.wav"};

        for (const auto &file : files)
        {
            auto buffer = m_resource_manager.get_buffer(file);
            if (buffer.has_value()) m_resource_manager.release_buffer(file);
        }

        EXPECT_GT(m_resource_manager.get_cached_buffer_count(), 0);
        EXPECT_LE(m_resource_manager.get_cache_size_bytes(), 1 * 1024 * 1024);
    }

    // Test 4: a buffer bigger than the limit is refused
    {
        m_resource_manager.shutdown();
        ASSERT_TRUE(m_resource_manager.initialize(test_audio_files::s_test_root_dir.string(), 4, 0));
        ASSERT_TRUE(m_resource_manager.preload_directory("sounds"));
        EXPECT_EQ(m_resource_manager.get_cached_buffer_count(), 0);

        auto buffer = m_resource_manager.get_buffer("test1.wav");
        ASSERT_FALSE(buffer);
        EXPECT_EQ(buffer.error().code, error_code::resource_exhausted);
        EXPECT_EQ(m_resource_manager.get_cached_buffer_count(), 0);
        EXPECT_EQ(m_resource_manager.get_cache_size_bytes(), 0);
    }
}

//==============================================================================
//                                 Directories
//==============================================================================

TEST_F(ResourceManagerTests, Directories)
{
    // Test 1: preload and unload a directory
    {
        EXPECT_TRUE(m_resource_manager.preload_directory("sounds"));
        EXPECT_TRUE(m_resource_manager.is_directory_loaded("sounds"));
        EXPECT_GT(m_resource_manager.get_cached_buffer_count(), 0);

        auto dirs = m_resource_manager.get_loaded_directories();
        EXPECT_FALSE(dirs.empty());

        std::size_t buffers_before = m_resource_manager.get_cached_buffer_count();
        EXPECT_TRUE(m_resource_manager.unload_directory("sounds"));
        EXPECT_FALSE(m_resource_manager.is_directory_loaded("sounds"));
        EXPECT_LT(m_resource_manager.get_cached_buffer_count(), buffers_before);
    }

    // Test 2: missing and empty directory names
    {
        auto missing = m_resource_manager.preload_directory("nonexistent");
        ASSERT_FALSE(missing);
        EXPECT_EQ(missing.error().code, error_code::directory_not_found);
        EXPECT_FALSE(m_resource_manager.is_directory_loaded("nonexistent"));

        auto empty = m_resource_manager.preload_directory("");
        ASSERT_FALSE(empty);
        EXPECT_EQ(empty.error().code, error_code::invalid_argument);

        EXPECT_TRUE(m_resource_manager.unload_directory("notloaded"));
    }

    // Test 3: files load only through a loaded directory
    {
        EXPECT_TRUE(m_resource_manager.preload_directory("sounds"));
        EXPECT_EQ(m_resource_manager.get_cached_buffer_count(), 2); // test1.wav and test2.wav

        auto buffer = m_resource_manager.get_buffer("test1.wav");
        EXPECT_TRUE(buffer.has_value());

        m_resource_manager.release_buffer("test1.wav");
        EXPECT_TRUE(m_resource_manager.unload_directory("sounds"));

        // Test that files can only be loaded through directories
        auto buffer_after_unload = m_resource_manager.get_buffer("test1.wav");
        EXPECT_FALSE(buffer_after_unload.has_value());
    }
}

//==============================================================================
//                                 Concurrency
//==============================================================================

TEST_F(ResourceManagerTests, Concurrency)
{
    // Test 1: sources acquired from several threads
    {
        const int num_threads = 3;
        std::vector<sound_priority> priorities = {sound_priority::low, sound_priority::medium, sound_priority::high};
        std::vector<std::future<std::vector<std::reference_wrapper<sound_source>>>> futures;

        for (int i = 0; i < num_threads; ++i)
        {
            auto priority = priorities[i];
            auto future = std::async(std::launch::async, [&, priority]()
            {
                std::vector<std::reference_wrapper<sound_source>> sources;
                for (int j = 0; j < 2; ++j)
                {
                    std::size_t pool_index;
                    auto source_opt = m_resource_manager.acquire_source(pool_index, priority);
                    if (source_opt.has_value()) sources.push_back(source_opt.value());
                    std::this_thread::sleep_for(std::chrono::milliseconds(1));
                }
                return sources;
            });
            futures.push_back(std::move(future));
        }

        std::vector<std::reference_wrapper<sound_source>> all_sources;
        for (auto &future : futures)
        {
            auto sources = future.get();
            all_sources.insert(all_sources.end(), sources.begin(), sources.end());
        }

        EXPECT_LE(all_sources.size(), 6);
        EXPECT_GE(all_sources.size(), 4);
        EXPECT_EQ(m_resource_manager.get_active_source_count(), 4);

        for (auto &source : all_sources)
            m_resource_manager.release_source(source);

        EXPECT_EQ(m_resource_manager.get_active_source_count(), 0);
    }

    // Test 2: buffers requested from several threads
    {
        ASSERT_TRUE(m_resource_manager.preload_directory("sounds"));
        ASSERT_TRUE(m_resource_manager.preload_directory("music"));

        std::vector<std::future<void>> futures;
        std::vector<std::string> files = {"test1.wav", "test2.wav", "music1.wav"};

        for (int i = 0; i < 3; ++i)
        {
            auto future = std::async(std::launch::async, [&, i]()
            {
                const std::string &filename = files[i];
                for (int j = 0; j < 3; ++j)
                {
                    auto buffer = m_resource_manager.get_buffer(filename);
                    if (buffer.has_value())
                    {
                        std::this_thread::sleep_for(std::chrono::milliseconds(1));
                        m_resource_manager.release_buffer(filename);
                    }
                }
            });
            futures.push_back(std::move(future));
        }

        for (auto &future : futures)
            future.wait();

        EXPECT_GT(m_resource_manager.get_cached_buffer_count(), 0);
    }
}

//==============================================================================
//                              Complete Workflow
//==============================================================================

TEST_F(ResourceManagerTests, CompleteWorkflow)
{
    EXPECT_TRUE(m_resource_manager.preload_directory("sounds"));
    EXPECT_GT(m_resource_manager.get_cached_buffer_count(), 0);

    std::size_t pool_index1, pool_index2;
    auto source1 = m_resource_manager.acquire_source(pool_index1, sound_priority::medium);
    auto source2 = m_resource_manager.acquire_source(pool_index2, sound_priority::medium);
    auto buffer1 = m_resource_manager.get_buffer("test1.wav");
    auto buffer2 = m_resource_manager.get_buffer("test2.wav");

    EXPECT_TRUE(source1.has_value());
    EXPECT_TRUE(source2.has_value());
    EXPECT_TRUE(buffer1.has_value());
    EXPECT_TRUE(buffer2.has_value());
    EXPECT_EQ(m_resource_manager.get_active_source_count(), 2);

    std::size_t high_index;
    auto high_priority = m_resource_manager.acquire_source(high_index, sound_priority::high);
    EXPECT_TRUE(high_priority.has_value());

    if (source1.has_value()) m_resource_manager.release_source(source1.value());
    if (source2.has_value()) m_resource_manager.release_source(source2.value());
    if (high_priority.has_value()) m_resource_manager.release_source(high_priority.value());

    m_resource_manager.release_buffer("sounds/test1.wav");
    m_resource_manager.release_buffer("sounds/test2.wav");

    EXPECT_EQ(m_resource_manager.get_active_source_count(), 0);
}

//==============================================================================
//                               Invalid Buffers
//==============================================================================

TEST_F(ResourceManagerTests, InvalidBuffers)
{
    // Test 1: corrupt file is refused
    {
        std::filesystem::path corrupt_file = test_audio_files::s_test_sub_dir1 / "corrupt.wav";
        std::ofstream corrupt(corrupt_file, std::ios::binary);
        corrupt << "Invalid WAV data";
        corrupt.close();

        ASSERT_TRUE(m_resource_manager.preload_directory("sounds"));

        auto corrupt_buffer = m_resource_manager.get_buffer("corrupt.wav");
        ASSERT_FALSE(corrupt_buffer);
        EXPECT_EQ(corrupt_buffer.error().code, error_code::unsupported_format);

        std::filesystem::remove(corrupt_file);
    }

    // Test 2: missing, non audio and empty names
    {
        auto non_existent = m_resource_manager.get_buffer("nonexistent.wav");
        ASSERT_FALSE(non_existent);
        EXPECT_EQ(non_existent.error().code, error_code::file_not_found);

        ASSERT_TRUE(m_resource_manager.preload_directory("sounds"));
        auto non_audio = m_resource_manager.get_buffer("readme.txt");
        ASSERT_FALSE(non_audio);
        EXPECT_EQ(non_audio.error().code, error_code::unsupported_format);

        auto empty = m_resource_manager.get_buffer("");
        ASSERT_FALSE(empty);
        EXPECT_EQ(empty.error().code, error_code::invalid_argument);
    }
}

//==============================================================================
//                             Uninitialized Errors
//==============================================================================

TEST_F(ResourceManagerTests, UninitializedErrors)
{
    resource_manager uninitialized;

    // Test 1: an empty root directory is rejected and nothing gets initialized
    {
        auto r = uninitialized.initialize("");
        ASSERT_FALSE(r);
        EXPECT_EQ(r.error().code, error_code::invalid_argument);
        EXPECT_FALSE(uninitialized.is_initialized());
    }

    // Test 2: directory, source and buffer operations need an initialized manager
    {
        auto preload = uninitialized.preload_directory("sounds");
        ASSERT_FALSE(preload);
        EXPECT_EQ(preload.error().code, error_code::not_initialized);

        auto unload = uninitialized.unload_directory("sounds");
        ASSERT_FALSE(unload);
        EXPECT_EQ(unload.error().code, error_code::not_initialized);

        std::size_t pool_index;
        auto source = uninitialized.acquire_source(pool_index);
        ASSERT_FALSE(source);
        EXPECT_EQ(source.error().code, error_code::not_initialized);

        auto buffer = uninitialized.get_buffer("test1.wav");
        ASSERT_FALSE(buffer);
        EXPECT_EQ(buffer.error().code, error_code::not_initialized);
    }

    // Test 3: initialize on an already initialized manager is a success
    {
        EXPECT_TRUE(m_resource_manager.initialize(test_audio_files::s_test_root_dir.string()));
        EXPECT_TRUE(m_resource_manager.is_initialized());
    }
}

//==============================================================================
//                            Uninitialized Guards
//==============================================================================

TEST_F(ResourceManagerTests, UninitializedGuards)
{
    resource_manager uninitialized;
    sound_source source;
    sound_buffer buffer;

    // Test 1: getters return empty values
    {
        EXPECT_EQ(uninitialized.get_active_source_count(), 0);
        EXPECT_EQ(uninitialized.get_total_source_count(), 0);
        EXPECT_EQ(uninitialized.get_cached_buffer_count(), 0);
        EXPECT_EQ(uninitialized.get_cache_size_bytes(), 0);
        EXPECT_TRUE(uninitialized.get_loaded_directories().empty());
        EXPECT_FALSE(uninitialized.is_directory_loaded("sounds"));
        EXPECT_EQ(uninitialized.cleanup_unused_buffers(), 0);
    }

    // Test 2: release calls do nothing
    {
        EXPECT_NO_THROW(uninitialized.release_source(std::ref(source)));
        EXPECT_NO_THROW(uninitialized.release_buffer(std::ref(buffer)));
        EXPECT_NO_THROW(uninitialized.release_buffer("test1.wav"));
    }
}

//==============================================================================
//                      Initialize and Shutdown Failures
//==============================================================================

TEST_F(ResourceManagerTests, InitializeFailures)
{
    // Test 1: a failed device open leaves the manager uninitialized
    {
        m_resource_manager.shutdown();
        fail_point_guard guard(fail_point::alc_open_device, 1);

        auto r = m_resource_manager.initialize(test_audio_files::s_test_root_dir.string());

        ASSERT_FALSE(r);
        EXPECT_EQ(r.error().code, error_code::alc_error);
        EXPECT_FALSE(m_resource_manager.is_initialized());
    }

    // Test 2: a failed device close still ends in the shut down state
    {
        ASSERT_TRUE(m_resource_manager.initialize(test_audio_files::s_test_root_dir.string()));
        fail_point_guard guard(fail_point::alc_close_device, 1);

        EXPECT_NO_THROW(m_resource_manager.shutdown());
        EXPECT_FALSE(m_resource_manager.is_initialized());
    }
}

//==============================================================================
//                            Directory Edge Cases
//==============================================================================

TEST_F(ResourceManagerTests, DirectoryEdgeCases)
{
    // Test 1: a directory with no audio files is not marked as loaded
    {
        std::filesystem::create_directories(test_audio_files::s_test_root_dir / "empty");

        EXPECT_TRUE(m_resource_manager.preload_directory("empty"));
        EXPECT_FALSE(m_resource_manager.is_directory_loaded("empty"));
        EXPECT_EQ(m_resource_manager.get_cached_buffer_count(), 0);
    }

    // Test 2: loading a loaded directory again changes nothing
    {
        ASSERT_TRUE(m_resource_manager.preload_directory("sounds"));
        const std::size_t cached = m_resource_manager.get_cached_buffer_count();

        EXPECT_TRUE(m_resource_manager.preload_directory("sounds"));
        EXPECT_EQ(m_resource_manager.get_cached_buffer_count(), cached);
        EXPECT_EQ(m_resource_manager.get_loaded_directories().size(), 1);
    }

    // Test 3: empty names are rejected without an error
    {
        EXPECT_FALSE(m_resource_manager.is_directory_loaded(""));
        EXPECT_TRUE(m_resource_manager.unload_directory(""));
    }

    // Test 4: unloading a directory whose files are gone still unloads it
    {
        auto scratch_dir = test_audio_files::s_test_root_dir / "scratch";
        std::filesystem::create_directories(scratch_dir);
        test_audio_files::create_sized_wav_file(scratch_dir / "gone.wav", 1000);
        ASSERT_TRUE(m_resource_manager.preload_directory("scratch"));
        ASSERT_TRUE(m_resource_manager.is_directory_loaded("scratch"));

        std::filesystem::remove(scratch_dir / "gone.wav");

        EXPECT_TRUE(m_resource_manager.unload_directory("scratch"));
        EXPECT_FALSE(m_resource_manager.is_directory_loaded("scratch"));
    }
}

//==============================================================================
//                             Filesystem Errors
//==============================================================================

TEST_F(ResourceManagerTests, FilesystemErrors)
{
#ifdef _WIN32
    GTEST_SKIP() << "Long names and symlink loops fail differently on Windows";
#endif

    // Test 1: a name over the filesystem limit gives a filesystem error
    {
        const std::string too_long(300, 'a');

        auto r = m_resource_manager.preload_directory(too_long);

        ASSERT_FALSE(r);
        EXPECT_EQ(r.error().code, error_code::filesystem_error);
    }

    // Test 2: a long file name is simply not found in the loaded directories
    {
        ASSERT_TRUE(m_resource_manager.preload_directory("sounds"));

        auto buffer = m_resource_manager.get_buffer(std::string(300, 'a') + ".wav");

        ASSERT_FALSE(buffer);
        EXPECT_EQ(buffer.error().code, error_code::file_not_found);
    }

    // Test 3: a symlink loop is skipped while scanning
    {
        auto loop_dir = test_audio_files::s_test_root_dir / "loops";
        std::filesystem::create_directories(loop_dir);
        std::error_code ec;
        std::filesystem::create_symlink("loop.wav", loop_dir / "loop.wav", ec);
        ASSERT_FALSE(ec);

        EXPECT_TRUE(m_resource_manager.preload_directory("loops"));
        EXPECT_FALSE(m_resource_manager.is_directory_loaded("loops"));
    }
}

//==============================================================================
//                               Buffer Release
//==============================================================================

TEST_F(ResourceManagerTests, BufferRelease)
{
    ASSERT_TRUE(m_resource_manager.preload_directory("sounds"));

    // Test 1: releasing an unknown, unused or evicted buffer changes nothing
    {
        m_resource_manager.release_buffer("nonexistent.wav");
        m_resource_manager.release_buffer("test1.wav");
        EXPECT_EQ(m_resource_manager.get_cached_buffer_count(), 2);

        EXPECT_EQ(m_resource_manager.cleanup_unused_buffers(), 2);
        m_resource_manager.release_buffer("test1.wav");
        EXPECT_EQ(m_resource_manager.get_cached_buffer_count(), 0);
        EXPECT_EQ(m_resource_manager.get_cache_size_bytes(), 0);
    }

    // Test 2: a buffer released by reference can be cleaned up
    {
        auto buffer = m_resource_manager.get_buffer("test1.wav");
        ASSERT_TRUE(buffer);
        EXPECT_EQ(m_resource_manager.cleanup_unused_buffers(), 0);

        m_resource_manager.release_buffer(buffer.value());

        EXPECT_EQ(m_resource_manager.cleanup_unused_buffers(), 1);
    }
}

//==============================================================================
//                             Source Replacement
//==============================================================================

TEST_F(ResourceManagerTests, SourceReplacement)
{
    // Test 1: a stopped source is replaced even by a lower priority request
    {
        ASSERT_TRUE(m_resource_manager.preload_directory("sounds"));
        auto buffer = m_resource_manager.get_buffer("test1.wav");
        ASSERT_TRUE(buffer);

        std::size_t stopped_index = 0;
        for (int i = 0; i < 4; ++i)
        {
            std::size_t pool_index;
            auto source = m_resource_manager.acquire_source(pool_index, sound_priority::high);
            ASSERT_TRUE(source);
            if (i != 2) continue;

            stopped_index = pool_index;
            ASSERT_TRUE(source->get().attach_buffer(buffer->get()));
            ASSERT_TRUE(source->get().play());
            ASSERT_TRUE(source->get().stop());
        }

        std::size_t new_index;
        auto replacement = m_resource_manager.acquire_source(new_index, sound_priority::low);

        ASSERT_TRUE(replacement);
        EXPECT_EQ(new_index, stopped_index);
        EXPECT_EQ(m_resource_manager.get_active_source_count(), 4);
    }

    // Test 2: with equal priorities the oldest source is replaced
    {
        m_resource_manager.shutdown();
        ASSERT_TRUE(m_resource_manager.initialize(test_audio_files::s_test_root_dir.string(), 4, 2));

        std::size_t first_index = 0;
        for (int i = 0; i < 4; ++i)
        {
            std::size_t pool_index;
            ASSERT_TRUE(m_resource_manager.acquire_source(pool_index, sound_priority::medium));
            if (i == 0) first_index = pool_index;
        }

        std::size_t new_index;
        ASSERT_TRUE(m_resource_manager.acquire_source(new_index, sound_priority::medium));
        EXPECT_EQ(new_index, first_index);
    }

    // Test 3: a manager with no sources can't hand one out
    {
        m_resource_manager.shutdown();
        ASSERT_TRUE(m_resource_manager.initialize(test_audio_files::s_test_root_dir.string(), 0, 2));

        std::size_t pool_index;
        auto source = m_resource_manager.acquire_source(pool_index, sound_priority::critical);

        ASSERT_FALSE(source);
        EXPECT_EQ(source.error().code, error_code::resource_exhausted);
    }

    // Test 4: pool entries are looked up by index and a source is released once
    {
        m_resource_manager.shutdown();
        ASSERT_TRUE(m_resource_manager.initialize(test_audio_files::s_test_root_dir.string(), 4, 2));

        std::size_t pool_index;
        auto source = m_resource_manager.acquire_source(pool_index, sound_priority::high);
        ASSERT_TRUE(source);

        auto allocation = m_resource_manager.get_source_allocation(pool_index);
        ASSERT_TRUE(allocation.has_value());
        EXPECT_TRUE(allocation->get().m_active);
        EXPECT_EQ(allocation->get().m_priority, sound_priority::high);
        EXPECT_FALSE(m_resource_manager.get_source_allocation(100).has_value());

        m_resource_manager.release_source(source.value());
        m_resource_manager.release_source(source.value());
        EXPECT_EQ(m_resource_manager.get_active_source_count(), 0);
    }
}

//==============================================================================
//                              Detach Failures
//==============================================================================

TEST_F(ResourceManagerTests, DetachFailures)
{
    ASSERT_TRUE(m_resource_manager.preload_directory("sounds"));

    // Test 1: a failed detach doesn't stop the source from being released
    {
        auto buffer = m_resource_manager.get_buffer("test1.wav");
        std::size_t pool_index;
        auto source = m_resource_manager.acquire_source(pool_index, sound_priority::medium);
        ASSERT_TRUE(buffer);
        ASSERT_TRUE(source);
        ASSERT_TRUE(source->get().attach_buffer(buffer->get()));

        fail_point_guard guard(fail_point::al_get_error, 1);
        m_resource_manager.release_source(source.value());

        EXPECT_EQ(m_resource_manager.get_active_source_count(), 0);
    }

    // Test 2: an OpenAL error at any step doesn't stop the directory from unloading
    {
        for (int nth_call = 1; nth_call <= 6; ++nth_call)
        {
            m_resource_manager.shutdown();
            ASSERT_TRUE(m_resource_manager.initialize(test_audio_files::s_test_root_dir.string(), 4, 2));
            ASSERT_TRUE(m_resource_manager.preload_directory("sounds"));
            auto buffer = m_resource_manager.get_buffer("test1.wav");
            std::size_t pool_index;
            auto source = m_resource_manager.acquire_source(pool_index, sound_priority::medium);
            ASSERT_TRUE(buffer);
            ASSERT_TRUE(source);
            ASSERT_TRUE(source->get().attach_buffer(buffer->get()));

            fail_point_guard guard(fail_point::al_get_error, nth_call);

            EXPECT_TRUE(m_resource_manager.unload_directory("sounds"));
            EXPECT_EQ(m_resource_manager.get_cached_buffer_count(), 0);
        }
    }
}

//==============================================================================
//                                  Eviction
//==============================================================================

TEST_F(ResourceManagerTests, Eviction)
{
    m_resource_manager.shutdown();
    ASSERT_TRUE(m_resource_manager.initialize(test_audio_files::s_test_root_dir.string(), 4, 1));
    create_large_wav("large", "big1.wav");
    create_large_wav("large2", "big2.wav");

    // Test 1: the oldest unused buffer is evicted and its source is freed
    {
        ASSERT_TRUE(m_resource_manager.preload_directory("large"));
        auto buffer = m_resource_manager.get_buffer("big1.wav");
        std::size_t pool_index;
        auto source = m_resource_manager.acquire_source(pool_index, sound_priority::low);
        ASSERT_TRUE(buffer);
        ASSERT_TRUE(source);
        ASSERT_TRUE(source->get().attach_buffer(buffer->get()));
        m_resource_manager.release_buffer(buffer.value());

        ASSERT_TRUE(m_resource_manager.preload_directory("large2"));

        EXPECT_EQ(m_resource_manager.get_cached_buffer_count(), 1);
        EXPECT_LE(m_resource_manager.get_cache_size_bytes(), ONE_MB);
        EXPECT_EQ(m_resource_manager.get_active_source_count(), 0);
    }

    // Test 2: a buffer in use is kept and the one just loaded is evicted instead
    {
        m_resource_manager.shutdown();
        ASSERT_TRUE(m_resource_manager.initialize(test_audio_files::s_test_root_dir.string(), 4, 1));
        ASSERT_TRUE(m_resource_manager.preload_directory("large"));
        ASSERT_TRUE(m_resource_manager.get_buffer("big1.wav"));
        ASSERT_TRUE(m_resource_manager.preload_directory("large2"));
        EXPECT_EQ(m_resource_manager.get_cached_buffer_count(), 1);

        auto evicted = m_resource_manager.get_buffer("big2.wav");

        ASSERT_FALSE(evicted);
        EXPECT_EQ(evicted.error().code, error_code::resource_exhausted);
        EXPECT_EQ(m_resource_manager.get_cached_buffer_count(), 1);
    }

    // Test 3: a buffer used by a higher priority source is kept over the one just loaded
    {
        m_resource_manager.shutdown();
        ASSERT_TRUE(m_resource_manager.initialize(test_audio_files::s_test_root_dir.string(), 4, 1));
        ASSERT_TRUE(m_resource_manager.preload_directory("large"));
        auto buffer = m_resource_manager.get_buffer("big1.wav");
        std::size_t pool_index;
        auto source = m_resource_manager.acquire_source(pool_index, sound_priority::high);
        ASSERT_TRUE(buffer);
        ASSERT_TRUE(source);
        ASSERT_TRUE(source->get().attach_buffer(buffer->get()));
        m_resource_manager.release_buffer(buffer.value());

        ASSERT_TRUE(m_resource_manager.preload_directory("large2"));

        EXPECT_EQ(m_resource_manager.get_cached_buffer_count(), 1);
        EXPECT_EQ(m_resource_manager.get_active_source_count(), 1);
        EXPECT_FALSE(m_resource_manager.get_buffer("big2.wav"));
    }

    // Test 4: every OpenAL error during an eviction leaves the cache within its limit
    {
        for (int nth_call = 1; nth_call <= 30; ++nth_call)
        {
            m_resource_manager.shutdown();
            ASSERT_TRUE(m_resource_manager.initialize(test_audio_files::s_test_root_dir.string(), 4, 1));
            fail_point_guard guard(fail_point::al_get_error, nth_call);

            [[maybe_unused]] auto first_load = m_resource_manager.preload_directory("large");
            std::size_t pool_index;
            auto source = m_resource_manager.acquire_source(pool_index, sound_priority::low);
            auto buffer = m_resource_manager.get_buffer("big1.wav");
            if (source && buffer)
            {
                [[maybe_unused]] auto attached = source->get().attach_buffer(buffer->get());
            }
            if (buffer) m_resource_manager.release_buffer(buffer.value());
            [[maybe_unused]] auto second_load = m_resource_manager.preload_directory("large2");

            EXPECT_LE(m_resource_manager.get_cache_size_bytes(), ONE_MB);
        }
    }
}
