#pragma once

#include <windows.h>

#include <atomic>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace uf::test {

class TempDirectory {
public:
    TempDirectory() {
        static std::atomic<unsigned long> counter{ 0 };
        wchar_t temp_path[MAX_PATH]{};
        const DWORD length = GetTempPathW(MAX_PATH, temp_path);
        std::wstring base = length > 0 ? std::wstring(temp_path, length) : L".\\";
        const std::wstring name = L"unforgettable-test-" + std::to_wstring(GetCurrentProcessId()) +
                                  L"-" + std::to_wstring(GetTickCount64()) + L"-" +
                                  std::to_wstring(counter.fetch_add(1));
        path_ = (std::filesystem::path(base) / name).wstring();
        std::error_code error;
        std::filesystem::create_directories(path_, error);
    }

    ~TempDirectory() {
        std::error_code error;
        std::filesystem::remove_all(path_, error);
    }

    TempDirectory(const TempDirectory&) = delete;
    TempDirectory& operator=(const TempDirectory&) = delete;

    [[nodiscard]] const std::wstring& path() const {
        return path_;
    }

    std::wstring child(const std::wstring& name) const {
        return (std::filesystem::path(path_) / name).wstring();
    }

    bool make_directory(const std::wstring& name) const {
        std::error_code error;
        return std::filesystem::create_directories(std::filesystem::path(path_) / name, error) && !error;
    }

    bool write_file(const std::wstring& name, const std::string& bytes) const {
        const std::wstring full_path = child(name);
        HANDLE file = CreateFileW(full_path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                                  FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file == INVALID_HANDLE_VALUE) {
            return false;
        }
        DWORD written = 0;
        const BOOL ok = WriteFile(file, bytes.data(), static_cast<DWORD>(bytes.size()), &written, nullptr);
        CloseHandle(file);
        return ok != FALSE && written == bytes.size();
    }

    bool write_file_bytes(const std::wstring& name, std::size_t count) const {
        return write_file(name, std::string(count, 'x'));
    }

    bool set_attributes(const std::wstring& name, DWORD attributes) const {
        return SetFileAttributesW(child(name).c_str(), attributes) != FALSE;
    }

private:
    std::wstring path_;
};

} // namespace uf::test
