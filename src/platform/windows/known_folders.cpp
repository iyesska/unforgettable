#include "platform/windows/known_folders.h"
#include "core/filesystem/path_utils.h"
#include "core/text/localization.h"

#include <windows.h>
#include <knownfolders.h>
#include <shlobj.h>

#include <array>
#include <utility>

namespace uf::platform {
namespace {

struct FolderDefinition {
    const wchar_t* id;
    const wchar_t* label;
    KNOWNFOLDERID folder_id;
};

const std::array<FolderDefinition, 8> kFolders{ {
    { L"home", L"Home", FOLDERID_Profile },
    { L"desktop", L"Desktop", FOLDERID_Desktop },
    { L"downloads", L"Downloads", FOLDERID_Downloads },
    { L"documents", L"Documents", FOLDERID_Documents },
    { L"pictures", L"Pictures", FOLDERID_Pictures },
    { L"music", L"Music", FOLDERID_Music },
    { L"videos", L"Videos", FOLDERID_Videos },
    { L"onedrive", L"OneDrive", FOLDERID_OneDrive },
} };

bool directory_exists(const std::wstring& path) {
    const DWORD attributes = GetFileAttributesW(path.c_str());
    return attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
}

/// Explorer's own localized name for a known folder, so the sidebar matches the
/// names Windows uses in every display language.
std::wstring shell_display_name(const KNOWNFOLDERID& folder_id) {
    PIDLIST_ABSOLUTE pidl = nullptr;
    if (FAILED(SHGetKnownFolderIDList(folder_id, KF_FLAG_DEFAULT, nullptr, &pidl)) ||
        pidl == nullptr) {
        return {};
    }
    PWSTR name = nullptr;
    std::wstring display;
    if (SUCCEEDED(SHGetNameFromIDList(pidl, SIGDN_NORMALDISPLAY, &name)) && name != nullptr) {
        display.assign(name);
        CoTaskMemFree(name);
    }
    CoTaskMemFree(pidl);
    return display;
}

} // namespace

std::vector<UserPlace> load_user_places() {
    std::vector<UserPlace> places;
    places.reserve(kFolders.size());

    for (const FolderDefinition& definition : kFolders) {
        PWSTR raw_path = nullptr;
        if (FAILED(SHGetKnownFolderPath(definition.folder_id, KF_FLAG_DEFAULT, nullptr, &raw_path)) ||
            raw_path == nullptr) {
            continue;
        }
        std::wstring path(raw_path);
        CoTaskMemFree(raw_path);

        if (path.empty() || !directory_exists(path)) {
            continue;
        }

        bool duplicate = false;
        for (const UserPlace& existing : places) {
            if (uf::core::paths_equal(existing.path, path)) {
                duplicate = true;
                break;
            }
        }
        if (duplicate) {
            continue;
        }

        std::wstring label = shell_display_name(definition.folder_id);
        if (label.empty()) {
            label = core::tr(definition.label);
        }
        places.push_back({ definition.id, std::move(label), path });
    }
    return places;
}

} // namespace uf::platform
