#pragma once

#include <windows.h>

#include <string>
#include <vector>

namespace uf::platform {

/// Removes entries from a ZIP archive by rewriting it. Names are archive-internal
/// paths with either separator; removing a folder also removes everything below
/// it. The rewrite goes to a temporary file in the same folder and replaces the
/// original only after the new archive has been written. ZIP64 archives are
/// supported, but multi-disk archives are rejected because their offsets can't
/// be rebuilt safely here.
HRESULT remove_zip_entries(const std::wstring& archive_path,
                           const std::vector<std::wstring>& names);

} // namespace uf::platform
