#include <gtest/gtest.h>
#include <filesystem>
#include <fstream>
#include <string>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <Windows.h>
#pragma comment(lib, "advapi32.lib")
#endif

// The executables carry a longPathAware manifest (Core/App/LongPathAware.manifest). With Windows long paths enabled,
// std::filesystem must create, write and remove a tree deeper than MAX_PATH (the JFM recovery checkpoint failed there).
TEST(LongPaths, DirectoriesAndFilesBeyondMaxPathWorkWhenWindowsAllowsThem) {
#ifdef _WIN32
    // Skip only when the MACHINE forbids long paths; a missing manifest must fail, not skip.
    DWORD enabled = 0, size = sizeof(enabled);
    if (RegGetValueW(HKEY_LOCAL_MACHINE, L"SYSTEM\\CurrentControlSet\\Control\\FileSystem", L"LongPathsEnabled", RRF_RT_REG_DWORD, nullptr, &enabled, &size) != ERROR_SUCCESS || !enabled)
        GTEST_SKIP() << "Windows long paths are disabled on this machine (LongPathsEnabled=0)";
    using Probe = BOOLEAN(NTAPI *)();
    const auto probe = reinterpret_cast<Probe>(GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "RtlAreLongPathsEnabled"));
    ASSERT_TRUE(probe && probe()) << "the executable lacks the longPathAware manifest (Core/App/LongPathAware.manifest)";
#endif
    namespace fs = std::filesystem;
    const auto root = fs::temp_directory_path() / ("sst-longpath-" + std::to_string(::testing::UnitTest::GetInstance()->random_seed()));
    auto deep = root;
    while (deep.native().size() < 320) deep /= std::string(40, 'd');
    std::error_code error;
    fs::create_directories(deep, error);
    ASSERT_FALSE(error) << error.message() << " (" << deep.native().size() << " chars)";
    const auto file = deep / "project.jfmb";
    { std::ofstream out(file); out << "payload"; }
    std::string text;
    { std::ifstream in(file); in >> text; }   // closed before remove_all (an open handle blocks deletion on Windows)
    EXPECT_EQ(text, "payload");
    EXPECT_GT(file.native().size(), 260u);
    fs::remove_all(root, error);
    EXPECT_FALSE(error) << error.message();
    EXPECT_FALSE(fs::exists(root));
}
