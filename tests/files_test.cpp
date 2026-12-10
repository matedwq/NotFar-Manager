#include "../src/operations.hpp"
#include "../src/text_files.hpp"
#include "../src/resource.h"
#include "../third_party/miniz/miniz.h"

#include <aclapi.h>
#include <sddl.h>

#include <array>
#include <chrono>
#include <filesystem>
#include <cstring>
#include <fstream>
#include <iterator>
#include <iostream>
#include <stdexcept>

namespace {
using namespace nf;
namespace fs = std::filesystem;
using Clock = std::chrono::steady_clock;

void check(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}

void embeddedResources(const wchar_t* path) {
    const auto module = LoadLibraryExW(path, nullptr, LOAD_LIBRARY_AS_DATAFILE | LOAD_LIBRARY_AS_IMAGE_RESOURCE);
    check(module != nullptr, "open built PE resources");
    struct ModuleGuard { HMODULE module; ~ModuleGuard() { FreeLibrary(module); } } guard{module};
    auto resource = [&](int id, LPCWSTR type) {
        const auto found = FindResourceW(module, MAKEINTRESOURCEW(id), type);
        check(found != nullptr, "embedded PE resource exists");
        const auto loaded = LoadResource(module, found);
        const auto data = loaded ? static_cast<const unsigned char*>(LockResource(loaded)) : nullptr;
        const auto size = SizeofResource(module, found);
        check(data && size, "embedded PE resource readable");
        return std::span<const unsigned char>(data, size);
    };
    const auto le16 = [](auto bytes, std::size_t at) {
        return static_cast<unsigned>(bytes[at]) | (static_cast<unsigned>(bytes[at + 1]) << 8);
    };
    const auto be32 = [](auto bytes, std::size_t at) {
        std::uint32_t value = 0;
        for (unsigned i = 0; i < 4; ++i) value = (value << 8) | bytes[at + i];
        return value;
    };
    const auto group = resource(IDI_NOTFAR, RT_GROUP_ICON);
    constexpr std::array<unsigned, 7> dimensions{16, 24, 32, 48, 64, 128, 256};
    constexpr std::array<std::uint32_t, 7> originalAdler{
        0x3e401e83, 0x04d5e9d5, 0x63e69d9c, 0x6fc20d1e, 0x24f06a76, 0x8567dc8a, 0x1c1731f2};
    check(group.size() == 6 + 14 * dimensions.size() && le16(group, 0) == 0 &&
          le16(group, 2) == 1 && le16(group, 4) == dimensions.size(), "all seven icon sizes in PE");
    std::size_t iconBytes = 6 + 16 * dimensions.size();
    for (std::size_t i = 0; i < dimensions.size(); ++i) {
        const auto entry = 6 + 14 * i;
        const auto dim = dimensions[i];
        const auto png = resource(le16(group, entry + 12), RT_ICON);
        constexpr unsigned char signature[]{137, 80, 78, 71, 13, 10, 26, 10};
        check(png.size() >= 57 && std::memcmp(png.data(), signature, sizeof(signature)) == 0 &&
              be32(png, 16) == dim && be32(png, 20) == dim, "original PNG dimensions");
        const auto length = be32(png, 33);
        check(png.size() == 57u + length && std::memcmp(png.data() + 37, "IDAT", 4) == 0,
              "PNG IDAT layout");
        check(mz_crc32(0, png.data() + 37, length + 4) == be32(png, 41 + length), "PNG IDAT CRC");
        std::vector<unsigned char> pixels((dim * 4 + 1) * dim);
        mz_ulong rawLength = static_cast<mz_ulong>(pixels.size());
        check(mz_uncompress(pixels.data(), &rawLength, png.data() + 41, length) == MZ_OK &&
              rawLength == pixels.size() &&
              mz_adler32(1, pixels.data(), pixels.size()) == originalAdler[i],
              "lossless PNG scanlines match original");
        iconBytes += png.size();
    }
    check(iconBytes <= 15126, "optimized icon size");
    const auto license = resource(IDR_LICENSE, RT_RCDATA);
    std::ifstream source("LICENSE", std::ios::binary);
    const std::string expected((std::istreambuf_iterator<char>(source)), std::istreambuf_iterator<char>());
    check(source.is_open() && license.size() == expected.size() &&
          std::memcmp(license.data(), expected.data(), license.size()) == 0, "complete MIT license embedded");
    std::cout << "Embedded icon: " << iconBytes << " bytes, seven verified PNG sizes; MIT license verified\n";
}

struct Fixture {
    fs::path path = fs::temp_directory_path() /
        (L"notfar-test-" + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(GetTickCount64()));

    Fixture() { fs::create_directory(path); }
    ~Fixture() {
        std::error_code ignored;
        fs::remove_all(L"\\\\?\\" + path.wstring(), ignored);
    }

    void file(Name name, DWORD bytes, char contents = 'A') {
        const auto full = L"\\\\?\\" + childPath(path.wstring(), name);
        HANDLE file = CreateFileW(full.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
        check(file != INVALID_HANDLE_VALUE, "create fixture file");
        std::string data(bytes, contents);
        DWORD written = 0;
        const bool ok = WriteFile(file, data.data(), bytes, &written, nullptr) && written == bytes;
        CloseHandle(file);
        check(ok, "write fixture file");
    }

    Listing read(Sort sort = {}) const {
        Progress progress;
        return readDirectory(path.wstring(), sort, progress);
    }

    bool exists(Name name) const { return fs::exists(path / name); }

    char firstByte(Name name) const {
        const auto full = childPath(path.wstring(), name);
        HANDLE file = CreateFileW(full.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                                  OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        check(file != INVALID_HANDLE_VALUE, "open renamed file");
        char byte = 0;
        DWORD count = 0;
        const bool ok = ReadFile(file, &byte, 1, &count, nullptr) && count == 1;
        CloseHandle(file);
        check(ok, "read renamed file");
        return byte;
    }
};

Index find(const Directory& dir, Name name) {
    for (Index i = 0; i < dir.entries.size(); ++i) if (dir.name(i) == name) return i;
    throw std::runtime_error("fixture file missing from listing");
}

void listingAndDelete() {
    Fixture f;
    fs::create_directory(f.path / L"folder");
    f.file(L"альфа.PNG", 2047);
    f.file(L"Beta.png", 2048);
    f.file(L"a.bin", 0);
    f.file(L".env", 17);
    const auto bySize = f.read({Column::Size, false});
    const auto& dir = *bySize.directory;
    check(dir.fileCount == 4 && dir.entries.size() == 5, "enumerate files and folders");
    check(dir.entries[bySize.order.front()].folder(), "folders first");
    check(dir.name(bySize.order[1]) == L"a.bin" && dir.name(bySize.order.back()) == L"Beta.png", "size sort");
    check(dir.extension(find(dir, L".env")).empty(), "leading dot without extension");
    check(dir.extension(find(dir, L"альфа.PNG")) == L"PNG", "original extension");
    const auto byType = f.read({Column::Type, true});
    check(byType.directory->name(byType.order[1]) == L"Beta.png", "type sort and stable tie breaker");

    Progress pickerProgress;
    const auto folders = readDirectory(dir.path, {}, pickerProgress, DirectoryContents::FoldersOnly);
    check(folders.directory->fileCount == 0 && folders.order.size() == 1 &&
          folders.directory->name(folders.order.front()) == L"folder", "folder picker excludes files");
    try {
        readDirectory(childPath(dir.path, L"Beta.png"), {}, pickerProgress, DirectoryContents::FoldersOnly);
        check(false, "folder picker rejects a file as a folder");
    } catch (DWORD error) {
        check(error == ERROR_DIRECTORY, "folder picker reports a non-folder path");
    }

    std::vector<Index> belowLimit;
    for (const auto index : bySize.order) {
        if (!dir.entries[index].folder() && dir.entries[index].size < 2048) belowLimit.push_back(index);
    }
    Progress progress;
    auto result = deleteFiles(dir, belowLimit, progress);
    check(result.changed == 3 && !result.failed && f.exists(L"Beta.png") && f.exists(L"folder"), "strict size cutoff and file-only deletion");
    progress.cancel = true;
    result = deleteFiles(dir, {find(dir, L"Beta.png")}, progress);
    check(!result.changed && result.cancelled && f.exists(L"Beta.png"), "delete cancellation");
}

void recursiveSelection() {
    Fixture f;
    fs::create_directories(f.path / L"nested.ext" / L"inner");
    fs::create_directory(f.path / L"other");
    fs::create_directory(f.path / L"copies");
    f.file(L"root.bin", 0);
    f.file(L"nested.ext\\inner\\first.txt", 2047);
    f.file(L"nested.ext\\inner\\at-limit.txt", 2048);
    f.file(L"other\\.hidden", 10);
    Progress progress;
    const auto listing = findFilesBySize(f.path.wstring(), {2048, SizeDirection::Smaller}, {Column::Size, false}, progress);
    const auto& dir = *listing.directory;
    check(dir.recursive && listing.order.size() == 3 && dir.name(listing.order.front()) == L"root.bin",
          "recursive search includes root and nested files strictly below threshold");
    const auto nested = find(dir, L"nested.ext\\inner\\first.txt");
    check(dir.stem(nested) == L"first" && dir.extension(nested) == L"txt" &&
          dir.extension(find(dir, L"other\\.hidden")).empty(), "relative names use leaf extensions");
    check(findFilesBySize(dir.path, {0, SizeDirection::Smaller}, {}, progress).order.empty(), "zero smaller threshold");
    const auto bigger = findFilesBySize(dir.path, {2047, SizeDirection::Bigger}, {}, progress);
    check(bigger.order.size() == 1 &&
          bigger.directory->name(bigger.order.front()) == L"nested.ext\\inner\\at-limit.txt",
          "recursive bigger search excludes equal sizes and folders");
    check(findFilesBySize(dir.path, {2048, SizeDirection::Bigger}, {}, progress).order.empty(),
          "bigger search excludes exact threshold");
    check(findFilesBySize(dir.path, {0, SizeDirection::Bigger}, {}, progress).order.size() == 3,
          "bigger than zero excludes empty files");
    constexpr auto maxSize = ~std::uint64_t{0};
    check(findFilesBySize(dir.path, {maxSize, SizeDirection::Bigger}, {}, progress).order.empty(),
          "maximum threshold does not overflow");
    constexpr SizeFilter smaller{2048, SizeDirection::Smaller}, larger{2048, SizeDirection::Bigger};
    static_assert(smaller.matches(2047) && !smaller.matches(2048) && !smaller.matches(2049));
    static_assert(!larger.matches(2047) && !larger.matches(2048) && larger.matches(2049));
    static_assert(SizeFilter{maxSize, SizeDirection::Smaller}.matches(maxSize - 1));
    static_assert(!SizeFilter{maxSize, SizeDirection::Bigger}.matches(maxSize));

    auto result = transferItems(dir, {&nested, 1}, (f.path / L"copies").wstring(), false, progress, Language::English);
    check(result.changed == 1 && f.exists(L"copies\\first.txt"), "copy search result by its leaf name");
    RenameOptions options;
    options.stem = L"at-limit";
    result = renameFiles(dir, {nested}, options, progress);
    check(!result.rejected.empty() && f.exists(dir.name(nested)), "rename checks files outside search results");
    result = renameFiles(dir, {nested}, {}, progress);
    check(result.changed == 1 && f.exists(L"nested.ext\\inner\\00000001.txt"), "batch rename keeps original parent");
    const auto fresh = findFilesBySize(dir.path, {2048, SizeDirection::Smaller}, {}, progress);
    result = deleteFiles(*fresh.directory, {find(*fresh.directory, L"nested.ext\\inner\\00000001.txt")}, progress);
    check(result.changed == 1 && !f.exists(L"nested.ext\\inner\\00000001.txt") &&
          f.exists(L"nested.ext\\inner\\at-limit.txt"), "delete selected result by its full relative path");
}

void readOnlyDelete() {
    Fixture f;
    f.file(L"readonly.txt", 1);
    const auto file = f.path / L"readonly.txt";
    check(SetFileAttributesW(file.c_str(), FILE_ATTRIBUTE_READONLY), "set read-only attribute");
    const auto listing = f.read();

    HANDLE locked = CreateFileW(file.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                                OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    check(locked != INVALID_HANDLE_VALUE, "open read-only file without sharing deletion");
    Progress progress;
    const auto blocked = deleteFiles(*listing.directory, listing.order, progress);
    CloseHandle(locked);
    check(blocked.changed == 0 && blocked.failed == 1 && f.exists(L"readonly.txt") &&
          (GetFileAttributesW(file.c_str()) & FILE_ATTRIBUTE_READONLY), "blocked deletion preserves file and attributes");

    const auto removed = deleteFiles(*listing.directory, listing.order, progress);
    const bool exists = f.exists(L"readonly.txt");
    if (exists) SetFileAttributesW(file.c_str(), FILE_ATTRIBUTE_NORMAL);
    check(removed.changed == 1 && removed.failed == 0 && !exists, "delete a read-only file");
}

void normalRename() {
    Fixture f;
    f.file(L"z.PNG", 12, 'Z');
    f.file(L"a.jpg", 10, 'A');
    f.file(L".env", 7, 'E');
    const auto listing = f.read({Column::Size, true});
    const auto& dir = *listing.directory;
    RenameOptions options;
    options.start = 7;
    options.step = 3;
    Progress progress;
    const auto result = renameFiles(dir, listing.order, options, progress);
    check(result.changed == 3 && !result.failed, "rename in display order");
    check(f.firstByte(L"00000007.PNG") == 'Z' && f.firstByte(L"00000010.jpg") == 'A' &&
          f.firstByte(L"00000013") == 'E', "width, start, step and extensions");
    options.start = 1;
    options.step = -2;
    options.digits = 4;
    check(targetName(dir, listing.order[1], options, 1) == L"-0001.jpg", "negative counter");
    options.digits = 15;
    check(renameOptionsError(options, 2).empty() &&
          targetName(dir, listing.order[1], options, 1) == L"-000000000000001.jpg", "15-digit counter padding");
    options.digits = 16;
    check(!renameOptionsError(options, 2).empty(), "counter width above the dropdown range is rejected");
    options.digits = 4;
    options.start = INT64_MIN;
    check(!renameOptionsError(options, 2).empty(), "negative counter overflow");
    options.start = INT64_MAX;
    options.step = 1;
    check(!renameOptionsError(options, 2).empty(), "positive counter overflow");
    check(parseCounter(L"-9223372036854775808") == INT64_MIN && !parseCounter(L"9223372036854775808"), "parse counter limits");
}

void singleRename() {
    Fixture f;
    f.file(L"original.txt", 1, 'A');
    f.file(L"existing.txt", 1, 'B');
    const auto listing = f.read();
    const auto& dir = *listing.directory;
    const auto source = find(dir, L"original.txt");

    check(renameFile(dir, source, L"..\\outside.txt") == ERROR_INVALID_NAME, "rename takes a filename");
    check(renameFile(dir, source, L"existing.txt") != ERROR_SUCCESS &&
          f.firstByte(L"original.txt") == 'A' && f.firstByte(L"existing.txt") == 'B',
          "single rename protects existing files");
    check(renameFile(dir, source, L"[C] отчёт.txt") == ERROR_SUCCESS &&
          !f.exists(L"original.txt") && f.firstByte(L"[C] отчёт.txt") == 'A',
          "single rename treats brackets and Unicode as literal text");
}

void conflictsAndCycles() {
    Fixture f;
    f.file(L"1.txt", 1, 'A');
    f.file(L"2.txt", 1, 'B');
    const auto listing = f.read();
    const auto& dir = *listing.directory;
    const auto one = find(dir, L"1.txt");
    const auto two = find(dir, L"2.txt");
    Progress progress;
    RenameOptions options;
    options.digits = 1;
    options.start = 2;
    auto result = renameFiles(dir, {one}, options, progress);
    check(result.rejected.starts_with(L"This name already exists:") && f.firstByte(L"2.txt") == 'B',
          "existing target is protected with an English diagnostic by default");
    result = renameFiles(dir, {one}, options, progress, Language::Russian);
    check(result.rejected.starts_with(L"Имя уже занято:") && f.firstByte(L"2.txt") == 'B',
          "existing target is protected with a Russian diagnostic");

    options.stem = L"same";
    result = renameFiles(dir, {one, two}, options, progress);
    check(!result.rejected.empty() && !f.exists(L"same.txt"), "duplicate target rejected");

    options.stem = L"[C]";
    HANDLE locked = CreateFileW((f.path / L"2.txt").c_str(), GENERIC_READ, FILE_SHARE_READ,
                                nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    check(locked != INVALID_HANDLE_VALUE, "hold file open without FILE_SHARE_DELETE");
    options.step = -1;
    result = renameFiles(dir, {one, two}, options, progress);
    CloseHandle(locked);
    check(result.failed == 2 && !result.changed && f.read().directory->fileCount == 2 &&
          f.firstByte(L"1.txt") == 'A' && f.firstByte(L"2.txt") == 'B', "cycle rollback on I/O failure");

    result = renameFiles(dir, {one, two}, options, progress);
    check(result.changed == 2 && !result.failed && f.read().directory->fileCount == 2 &&
          f.firstByte(L"1.txt") == 'B' && f.firstByte(L"2.txt") == 'A', "swap without overwriting");

    options.step = 1;
    result = renameFiles(dir, {one, two}, options, progress);
    check(result.changed == 2 && f.firstByte(L"2.txt") == 'B' && f.firstByte(L"3.txt") == 'A', "rename dependency chain");

    const auto newer = f.read();
    f.file(L"4.txt", 1, 'C');
    options.start = 4;
    result = renameFiles(*newer.directory, {find(*newer.directory, L"3.txt")}, options, progress);
    check(result.failed == 1 && f.firstByte(L"4.txt") == 'C' && f.firstByte(L"3.txt") == 'A', "late conflict does not overwrite");
}

void longPaths() {
    Fixture f;
    const auto level = std::wstring(118, L'я');
    auto path = f.path.wstring();
    for (int i = 0; i < 3; ++i) {
        path = childPath(path, level);
        check(CreateDirectoryW((L"\\\\?\\" + path).c_str(), nullptr), "create deep test path");
    }
    const auto full = L"\\\\?\\" + childPath(path, L"Юникод.txt");
    HANDLE handle = CreateFileW(full.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    check(handle != INVALID_HANDLE_VALUE, "long Unicode filename");
    CloseHandle(handle);
    Progress progress;
    check(absolutePath(path) == path && parentPath(path).size() < path.size(), "normalize long path");
    const auto listing = readDirectory(path, {}, progress);
    check(listing.directory->fileCount == 1 && listing.directory->name(0) == L"Юникод.txt", "read long Unicode path");
    const auto renamed = renameFiles(*listing.directory, listing.order, {}, progress);
    check(renamed.changed == 1, "rename long Unicode path");
    const auto fresh = readDirectory(path, {}, progress);
    check(deleteFiles(*fresh.directory, fresh.order, progress).changed == 1, "delete long Unicode path");
}

void folderActions() {
    Fixture f;
    fs::create_directories(f.path / L"source" / L"sub");
    fs::create_directory(f.path / L"target");
    f.file(L"source\\sub\\data.txt", 9);
    const auto listing = f.read();
    const auto& dir = *listing.directory;
    const auto source = find(dir, L"source");
    const std::array selected{source};
    Progress progress;

    auto result = transferItems(dir, selected, (f.path / L"source" / L"sub").wstring(), false, progress, Language::English);
    check(result.failed == 1 && !f.exists(L"source\\sub\\source"), "prevent copy into own subtree");
    result = transferItems(dir, selected, (f.path / L"target").wstring(), false, progress, Language::English);
    check(result.changed == 1 && f.exists(L"target\\source\\sub\\data.txt"), "copy folder contents");
    result = transferItems(dir, selected, (f.path / L"target").wstring(), true, progress, Language::English);
    check(result.failed == 1 && f.exists(L"source\\sub\\data.txt"), "move preserves source on collision");

    progress.done = 0;
    const auto info = inspectItems(dir, selected, progress);
    check(info.files == 1 && info.folders == 2 && info.bytes == 9, "recursive folder totals");
    result = renameFiles(dir, {source}, {}, progress);
    check(result.changed == 1 && f.exists(L"00000001\\sub\\data.txt"), "batch rename folder");
    const auto after = f.read();
    result = deleteFiles(*after.directory, {find(*after.directory, L"00000001")}, progress);
    check(result.changed == 1 && !f.exists(L"00000001") && f.exists(L"target"), "delete selected tree only");
    check(matchesMask(L"*.txt", L"Report.TXT") && !matchesMask(L"a?.txt", L"abc.txt") &&
          matchesMask(L"*.*", L"folder"), "selection masks");
}

std::vector<BYTE> protectedAcl(const fs::path& path) {
    std::array<DWORD, 1024> buffer{};
    DWORD needed = 0;
    check(GetFileSecurityW(path.c_str(), DACL_SECURITY_INFORMATION, buffer.data(), sizeof(buffer), &needed),
          "read fixture DACL");
    SECURITY_DESCRIPTOR_CONTROL control{};
    DWORD revision = 0;
    check(GetSecurityDescriptorControl(buffer.data(), &control, &revision), "read DACL protection");
    if (!(control & SE_DACL_PROTECTED)) return {};
    PACL acl = nullptr;
    BOOL present = FALSE, defaulted = FALSE;
    check(GetSecurityDescriptorDacl(buffer.data(), &present, &acl, &defaulted) && present && acl,
          "read protected ACL rules");
    ACL_SIZE_INFORMATION size{};
    check(GetAclInformation(acl, &size, sizeof(size), AclSizeInformation), "read ACL size");
    auto* bytes = reinterpret_cast<BYTE*>(acl);
    return {bytes + sizeof(ACL), bytes + size.AclBytesInUse};
}

void copyPermissions() {
    Fixture f;
    const auto volume = f.path.root_path();
    DWORD flags = 0;
    check(GetVolumeInformationW(volume.c_str(), nullptr, 0, nullptr, nullptr, &flags, nullptr, 0),
          "read temporary volume capabilities");
    if (!(flags & FILE_PERSISTENT_ACLS)) return;
    fs::create_directory(f.path / L"source");
    fs::create_directory(f.path / L"normal");
    fs::create_directory(f.path / L"protected");
    f.file(L"source\\data.txt", 1);
    PSECURITY_DESCRIPTOR raw = nullptr;
    check(ConvertStringSecurityDescriptorToSecurityDescriptorW(L"D:P(A;;FA;;;WD)(A;;FR;;;AN)",
          SDDL_REVISION_1, &raw, nullptr), "build test permissions");
    std::unique_ptr<void, decltype(&LocalFree)> descriptor(raw, LocalFree);
    const auto folder = f.path / L"source";
    const auto file = folder / L"data.txt";
    constexpr SECURITY_INFORMATION info = DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION;
    PACL dacl = nullptr;
    BOOL present = FALSE, defaulted = FALSE;
    check(GetSecurityDescriptorDacl(raw, &present, &dacl, &defaulted) && present && dacl, "get source ACL");
    for (const auto& path : {folder, file}) {
        auto writable = path.wstring();
        check(SetNamedSecurityInfoW(writable.data(), SE_FILE_OBJECT, info, nullptr, nullptr, dacl, nullptr) == ERROR_SUCCESS,
              "set source permissions");
    }
    const auto sourceRules = protectedAcl(file);
    if (sourceRules.empty() && GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "wine_get_version")) {
        std::cout << "Skipping native ACL inheritance checks under Wine\n";
        return;
    }
    check(!sourceRules.empty(), "fixture permissions are protected");
    const auto listing = f.read();
    const std::array selected{find(*listing.directory, L"source")};
    Progress progress;
    auto result = transferItems(*listing.directory, selected, (f.path / L"normal").wstring(), false, progress, Language::English);
    check(result.changed == 1 && protectedAcl(f.path / L"normal" / L"source" / L"data.txt") != sourceRules,
          "default copies inherit destination permissions");
    result = transferItems(*listing.directory, selected, (f.path / L"protected").wstring(), false, progress,
                           Language::English, true);
    for (const auto& error : result.errors) {
        for (auto ch : error) std::cerr << (ch < 128 ? static_cast<char>(ch) : '?');
        std::cerr << '\n';
    }
    check(result.changed == 1, "copy folder with permissions");
    check(protectedAcl(f.path / L"protected" / L"source") == protectedAcl(folder), "copy folder DACL and protection");
    check(protectedAcl(f.path / L"protected" / L"source" / L"data.txt") == sourceRules, "copy file DACL and protection");
    const std::array clipboard{file.wstring()};
    result = pasteItems(clipboard, (f.path / L"protected").wstring(), false, progress, Language::English, true);
    for (const auto& error : result.errors) {
        for (auto ch : error) std::cerr << (ch < 128 ? static_cast<char>(ch) : '?');
        std::cerr << '\n';
    }
    check(result.changed == 1 && protectedAcl(f.path / L"protected" / L"data.txt") == sourceRules,
          "paste uses the same permission copy");
}

void zipAndTextActions() {
    Fixture f;
    fs::create_directories(f.path / L"folder");
    f.file(L"folder\\пример.txt", 6, 'Z');
    f.file(L"notes.txt", 3, 'A');
    const auto filePath = (f.path / L"notes.txt").wstring();
    const auto text = loadTextFile(filePath);
    check(text.text == L"AAA" && saveTextFile(text, L"updated\r\n") == ERROR_SUCCESS, "save text atomically");
    check(loadTextFile(filePath).text == L"updated\r\n", "read edited text");

    const auto listing = f.read();
    const auto& dir = *listing.directory;
    const std::array selected{find(dir, L"folder"), find(dir, L"notes.txt")};
    Progress progress;
    auto result = describeItems(dir, selected, L"Description", progress, Language::English);
    check(result.changed == 2 && loadTextFile((f.path / L"descript.ion").wstring()).text.find(L"Description") != Name::npos,
          "write descriptions");

    const auto archive = (f.path / L"archive.zip").wstring();
    result = createArchive(dir, selected, archive, progress, Language::English);
    check(result.changed == 2 && listArchive(archive, Language::English).find(L"folder/пример.txt") != Name::npos,
          "create ZIP64 with Unicode names");
    const auto listingAfter = f.read();
    const std::array zip{find(*listingAfter.directory, L"archive.zip")};
    result = processArchives(*listingAfter.directory, zip, {}, false, progress, Language::English);
    check(result.changed == 1 && !result.failed, "verify ZIP checksums");
    result = processArchives(*listingAfter.directory, zip, f.path.wstring(), true, progress, Language::English);
    check(result.changed == 1 && f.firstByte(L"archive.extracted\\folder\\пример.txt") == 'Z', "extract ZIP tree");
    result = processArchives(*listingAfter.directory, zip, f.path.wstring(), true, progress, Language::English);
    check(result.failed == 1 && f.firstByte(L"archive.extracted\\folder\\пример.txt") == 'Z', "extract never overwrites");
}

void scan(Name path, std::size_t expected) {
    const auto from = Clock::now();
    Progress progress;
    const auto listing = readDirectory(absolutePath(path), {}, progress);
    const auto listed = Clock::now();
    const auto order = sortDirectory(*listing.directory, {Column::Size, true}, progress);
    const auto sorted = Clock::now();
    check(listing.directory->fileCount == expected && order.size() == expected, "large directory count");
    using Ms = std::chrono::milliseconds;
    std::cout << "Files: " << expected << "\nRead + name sort: "
              << std::chrono::duration_cast<Ms>(listed - from).count() << " ms\nSize sort: "
              << std::chrono::duration_cast<Ms>(sorted - listed).count() << " ms\n";
}
void dataset(std::size_t count) {
    Fixture fixture;
    const auto base = fixture.path.wstring();
    const auto from = Clock::now();
    for (std::size_t i = 0; i < count; ++i) {
        const auto name = childPath(base, L"export_frame_" + std::to_wstring(10000000 + i) + L".png");
        HANDLE handle = CreateFileW(name.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
        check(handle != INVALID_HANDLE_VALUE, "create large directory fixture");
        CloseHandle(handle);
    }
    std::cout << "Fixture creation: "
              << std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - from).count() << " ms\n";
    scan(base, count);
}

void syntheticSort(std::size_t count) {
    Directory dir;
    dir.entries.reserve(count);
    dir.names.reserve(count * 24);
    for (std::size_t i = 0; i < count; ++i) {
        const auto name = L"export_frame_" + std::to_wstring(10000000 + (i * 65537 % count)) + L".png";
        dir.add(name, 1000 + (i % 3000), false);
    }
    Progress progress;
    const auto from = Clock::now();
    const auto order = sortDirectory(dir, {Column::Size, false}, progress);
    check(order.size() == count, "synthetic count");
    for (std::size_t i = 1; i < order.size(); ++i) {
        check(dir.entries[order[i - 1]].size <= dir.entries[order[i]].size, "synthetic size order");
    }
    std::cout << "Synthetic size sort (" << count << " entries): "
              << std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - from).count() << " ms\n";
}
} // namespace

int wmain(int argc, wchar_t** argv) {
    try {
        if (argc == 3 && Name(argv[1]) == L"--resources") {
            embeddedResources(argv[2]);
        } else if (argc == 4 && Name(argv[1]) == L"--scan") {
            const auto count = parseNumber(argv[3]);
            check(count.has_value(), "expected count");
            scan(argv[2], static_cast<std::size_t>(*count));
        } else if (argc == 3 && (Name(argv[1]) == L"--benchmark" || Name(argv[1]) == L"--synthetic")) {
            const auto count = parseNumber(argv[2]);
            check(count && *count > 0 && *count < 10000000, "benchmark count");
            if (Name(argv[1]) == L"--benchmark") dataset(static_cast<std::size_t>(*count));
            else syntheticSort(static_cast<std::size_t>(*count));
        } else {
            listingAndDelete();
            recursiveSelection();
            readOnlyDelete();
            normalRename();
            singleRename();
            conflictsAndCycles();
            longPaths();
            folderActions();
            copyPermissions();
            zipAndTextActions();
            std::cout << "Filesystem checks passed\n";
        }
        return 0;
    } catch (DWORD code) {
        std::wcerr << L"Windows error " << code << L": " << windowsError(code) << L'\n';
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
    }
    return 1;
}
