#include "core/filesystem/directory_size.h"

#include "core/filesystem/path_utils.h"

#include <string>
#include <utility>
#include <vector>

namespace uf::core {
namespace {

std::wstring join_directory(const std::wstring& directory, const wchar_t* name) {
    std::wstring path = directory;
    if (!path.empty() && path.back() != L'\\') {
        path.push_back(L'\\');
    }
    path += name;
    return path;
}

} // namespace

DirectorySize calculate_directory_size(const std::wstring& root,
                                       const std::function<bool()>& is_canceled) {
    DirectorySize result;
    if (root.empty()) {
        result.error_code = ERROR_PATH_NOT_FOUND;
        return result;
    }
    if (is_canceled && is_canceled()) {
        result.canceled = true;
        return result;
    }

    const std::wstring root_path = to_extended_path(root);
    const DWORD attributes = GetFileAttributesW(root_path.c_str());
    if (attributes == INVALID_FILE_ATTRIBUTES) {
        result.error_code = GetLastError();
        return result;
    }
    if ((attributes & FILE_ATTRIBUTE_DIRECTORY) == 0) {
        result.error_code = ERROR_DIRECTORY;
        return result;
    }

    std::vector<std::wstring> pending;
    pending.push_back(root_path);
    std::uint64_t visited = 0;
    bool root_opened = false;

    while (!pending.empty()) {
        std::wstring directory = std::move(pending.back());
        pending.pop_back();

        if (is_canceled && is_canceled()) {
            result.canceled = true;
            return result;
        }

        WIN32_FIND_DATAW data{};
        const HANDLE find = FindFirstFileExW(
            join_directory(directory, L"*").c_str(), FindExInfoBasic, &data,
            FindExSearchNameMatch, nullptr, FIND_FIRST_EX_LARGE_FETCH);
        if (find == INVALID_HANDLE_VALUE) {
            if (!root_opened) {
                result.error_code = GetLastError();
                return result;
            }
            continue;
        }
        root_opened = true;

        do {
            if (wcscmp(data.cFileName, L".") == 0 || wcscmp(data.cFileName, L"..") == 0) {
                continue;
            }
            const bool is_directory = (data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
            if (is_directory) {
                ++result.directory_count;
                if ((data.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) == 0) {
                    pending.push_back(join_directory(directory, data.cFileName));
                }
            } else {
                ++result.file_count;
                result.bytes += (static_cast<std::uint64_t>(data.nFileSizeHigh) << 32U) |
                                data.nFileSizeLow;
            }
            if ((++visited & 0xFFU) == 0 && is_canceled && is_canceled()) {
                FindClose(find);
                result.canceled = true;
                return result;
            }
        } while (FindNextFileW(find, &data) != FALSE);
        FindClose(find);
    }

    return result;
}

} // namespace uf::core
