#include "../src/operations.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <filesystem>
#include <iostream>
#include <stdexcept>

namespace {
using namespace nf;
using Clock = std::chrono::steady_clock;
namespace fs = std::filesystem;
constexpr std::size_t flatCount = 50000, nestedCount = 16000, syntheticCount = 2000000;

void require(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}
double elapsed(Clock::time_point start) {
    return std::chrono::duration<double, std::milli>(Clock::now() - start).count();
}
void makeFile(const fs::path& path, unsigned size) {
    const auto h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    require(h != INVALID_HANDLE_VALUE, "create benchmark file");
    LARGE_INTEGER pos{};
    pos.QuadPart = size;
    const bool ok = SetFilePointerEx(h, pos, nullptr, FILE_BEGIN) && SetEndOfFile(h);
    CloseHandle(h);
    require(ok, "set benchmark file size");
}
void populate(const fs::path& dir, std::size_t count) {
    fs::create_directories(dir);
    constexpr unsigned sizes[]{0, 1024, 2048, 4096};
    for (std::size_t i = 0; i < count; ++i) {
        makeFile(dir / (L"export_frame_" + std::to_wstring(10000000 + i) + L".png"), sizes[i % 4]);
    }
}
void prepare(const fs::path& root) {
    populate(root / L"flat", flatCount);
    for (unsigned i = 0; i < 16; ++i)
        populate(root / L"tree" / (L"sub_" + std::to_wstring(i)) / L"inner", nestedCount / 16);
}
void measure(const fs::path& root) {
    Progress progress;
    const auto path = (root / L"flat").wstring();
    const auto listing = readDirectory(path, {}, progress);
    require(listing.directory->fileCount == flatCount && listing.order.size() == flatCount, "flat file count");
    std::array<double, 7> reads{}, nameSorts{};
    for (std::size_t i = 0; i < reads.size(); ++i) {
        auto start = Clock::now();
        const auto fresh = readDirectory(path, {}, progress);
        reads[i] = elapsed(start);
        require(fresh.directory->fileCount == flatCount && fresh.order.size() == flatCount, "repeated flat count");
        start = Clock::now();
        const auto names = sortDirectory(*fresh.directory, {Column::Name, false}, progress);
        nameSorts[i] = elapsed(start);
        require(names == fresh.order, "name sort parity");
    }
    std::sort(reads.begin(), reads.end());
    std::sort(nameSorts.begin(), nameSorts.end());
    const auto readMs = reads[3], nameSortMs = nameSorts[3];
    auto start = Clock::now();
    const auto order = sortDirectory(*listing.directory, {Column::Size, true}, progress);
    const auto sortMs = elapsed(start);
    require(order.size() == flatCount, "flat sort count");
    for (std::size_t i = 1; i < order.size(); ++i)
        require(listing.directory->entries[order[i - 1]].size >= listing.directory->entries[order[i]].size, "flat sort order");

    Directory synthetic;
    synthetic.entries.reserve(syntheticCount);
    synthetic.names.reserve(syntheticCount * 24);
    for (std::size_t i = 0; i < syntheticCount; ++i) {
        const auto name = L"export_frame_" + std::to_wstring(10000000 + (i * 65537ULL % syntheticCount)) + L".png";
        synthetic.add(name, 1000 + i % 3000, false);
    }
    start = Clock::now();
    const auto sorted = sortDirectory(synthetic, {Column::Size, false}, progress);
    const auto syntheticMs = elapsed(start);
    require(sorted.size() == syntheticCount, "synthetic count");
    for (std::size_t i = 1; i < sorted.size(); ++i)
        require(synthetic.entries[sorted[i - 1]].size <= synthetic.entries[sorted[i]].size, "synthetic order");

    std::size_t matches = 0;
    start = Clock::now();
    for (std::uint64_t pass = 0; pass < 16; ++pass) {
        const auto limit = 2048 + pass;
#ifndef NOTFAR_PERF_BASELINE
        const SizeFilter filter{limit, SizeDirection::Smaller};
#endif
        for (const auto& entry : synthetic.entries) {
#ifdef NOTFAR_PERF_BASELINE
            matches += !entry.folder() && entry.size < limit;
#else
            matches += !entry.folder() && filter.matches(entry.size);
#endif
        }
    }
    const auto localMs = elapsed(start);
    start = Clock::now();
#ifdef NOTFAR_PERF_BASELINE
    const auto recursive = findSmallFiles((root / L"tree").wstring(), 2048, {}, progress);
#else
    const auto recursive = findFilesBySize((root / L"tree").wstring(), {2048, SizeDirection::Smaller}, {}, progress);
#endif
    const auto recursiveMs = elapsed(start);
    require(recursive.order.size() == nestedCount / 2, "recursive smaller count");
    std::cout << "{\"read_name_sort_ms\":" << readMs << ",\"name_sort_only_ms\":" << nameSortMs
              << ",\"flat_size_sort_ms\":" << sortMs
              << ",\"synthetic_size_sort_ms\":" << syntheticMs << ",\"local_filter_ms\":" << localMs
              << ",\"recursive_smaller_ms\":" << recursiveMs << ",\"local_matches\":" << matches;
#ifndef NOTFAR_PERF_BASELINE
    start = Clock::now();
    const auto bigger = findFilesBySize((root / L"tree").wstring(), {2048, SizeDirection::Bigger}, {}, progress);
    const auto biggerMs = elapsed(start);
    require(bigger.order.size() == nestedCount / 4, "recursive bigger count");
    std::cout << ",\"recursive_bigger_ms\":" << biggerMs;
#endif
    std::cout << "}\n";
}
}

int wmain(int argc, wchar_t** argv) {
    if (argc == 1) return 0;
    try {
        require(argc == 3, "usage: performance --prepare/--measure root");
        if (Name(argv[1]) == L"--prepare") prepare(argv[2]);
        else if (Name(argv[1]) == L"--measure") measure(argv[2]);
        else throw std::runtime_error("unknown benchmark command");
        return 0;
    } catch (DWORD error) {
        std::cerr << "Windows error " << error << '\n';
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
    }
    return 1;
}
