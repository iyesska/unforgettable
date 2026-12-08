#include "core/filesystem/file_entry.h"

#include "core/filesystem/format_utils.h"
#include "core/text/localization.h"

#include <algorithm>
#include <array>
#include <utility>

namespace uf::core {
namespace {

struct TypeMapping {
    std::wstring_view extension;
    std::wstring_view label;
};

constexpr std::array<TypeMapping, 100> kTypeMappings{ {
    // Images
    { L"png", L"PNG image" }, { L"jpg", L"JPEG image" }, { L"jpeg", L"JPEG image" },
    { L"gif", L"GIF image" }, { L"bmp", L"Bitmap image" }, { L"webp", L"WebP image" },
    { L"svg", L"SVG image" }, { L"ico", L"Icon" }, { L"tif", L"TIFF image" },
    { L"tiff", L"TIFF image" }, { L"heic", L"HEIC image" }, { L"psd", L"Photoshop document" },
    { L"ai", L"Illustrator document" }, { L"raw", L"RAW image" },
    // Documents
    { L"txt", L"Text document" }, { L"md", L"Markdown document" }, { L"pdf", L"PDF document" },
    { L"doc", L"Word document" }, { L"docx", L"Word document" }, { L"xls", L"Excel worksheet" },
    { L"xlsx", L"Excel worksheet" }, { L"ppt", L"PowerPoint presentation" },
    { L"pptx", L"PowerPoint presentation" }, { L"rtf", L"Rich text document" },
    { L"csv", L"CSV file" }, { L"epub", L"EPUB book" }, { L"log", L"Log file" },
    { L"ini", L"Configuration file" }, { L"toml", L"Configuration file" },
    { L"json", L"JSON file" }, { L"xml", L"XML document" }, { L"yaml", L"YAML file" },
    { L"yml", L"YAML file" },
    // Web and code
    { L"html", L"HTML document" }, { L"htm", L"HTML document" }, { L"css", L"CSS stylesheet" },
    { L"js", L"JavaScript file" }, { L"mjs", L"JavaScript module" }, { L"ts", L"TypeScript file" },
    { L"jsx", L"React component" }, { L"tsx", L"React component" }, { L"vue", L"Vue component" },
    { L"c", L"C source file" }, { L"h", L"C header" }, { L"cpp", L"C++ source file" },
    { L"cxx", L"C++ source file" }, { L"hpp", L"C++ header" }, { L"cs", L"C# source file" },
    { L"py", L"Python file" }, { L"rs", L"Rust source file" }, { L"go", L"Go source file" },
    { L"java", L"Java source file" }, { L"kt", L"Kotlin source file" }, { L"swift", L"Swift file" },
    { L"php", L"PHP file" }, { L"rb", L"Ruby file" }, { L"lua", L"Lua file" },
    { L"dart", L"Dart file" }, { L"sh", L"Shell script" }, { L"ps1", L"PowerShell script" },
    { L"bat", L"Windows batch file" }, { L"cmd", L"Windows batch file" }, { L"sql", L"SQL file" },
    // Archives
    { L"zip", L"ZIP archive" }, { L"7z", L"7Z archive" }, { L"rar", L"RAR archive" },
    { L"tar", L"TAR archive" }, { L"gz", L"GZIP archive" }, { L"bz2", L"BZIP2 archive" },
    { L"xz", L"XZ archive" }, { L"iso", L"Disc image" }, { L"cab", L"Cabinet file" },
    { L"tgz", L"TAR.GZ archive" },
    // Media
    { L"mp3", L"MP3 audio" }, { L"wav", L"WAV audio" }, { L"flac", L"FLAC audio" },
    { L"m4a", L"AAC audio" }, { L"aac", L"AAC audio" }, { L"ogg", L"OGG audio" },
    { L"mp4", L"MP4 video" }, { L"mkv", L"MKV video" }, { L"avi", L"AVI video" },
    { L"mov", L"QuickTime video" }, { L"webm", L"WebM video" }, { L"wmv", L"WMV video" },
    // Applications and system
    { L"exe", L"Application" }, { L"msi", L"Windows installer" }, { L"dll", L"Application extension" },
    { L"sys", L"System file" }, { L"lnk", L"Shortcut" }, { L"db", L"Database file" },
    { L"sqlite", L"SQLite database" }, { L"torrent", L"Torrent file" },
    // Fonts
    { L"ttf", L"TrueType font" }, { L"otf", L"OpenType font" }, { L"woff", L"Web font" },
    { L"woff2", L"Web font" },
} };

} // namespace

bool FileEntry::is_hidden() const noexcept {
    return (attributes & FILE_ATTRIBUTE_HIDDEN) != 0;
}

bool FileEntry::is_system() const noexcept {
    return (attributes & FILE_ATTRIBUTE_SYSTEM) != 0;
}

bool FileEntry::is_reparse_point() const noexcept {
    return (attributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0;
}

bool FileEntry::is_read_only() const noexcept {
    return (attributes & FILE_ATTRIBUTE_READONLY) != 0;
}

std::wstring FileEntry::extension_lower() const {
    const std::size_t dot = name.find_last_of(L'.');
    if (dot == std::wstring::npos || dot == 0 || dot + 1 >= name.size()) {
        return {};
    }
    return lowercase_ascii(std::wstring_view(name).substr(dot + 1));
}

std::wstring FileEntry::type_label() const {
    return file_type_label(name, is_directory);
}

std::wstring file_type_label(std::wstring_view name, bool is_directory) {
    if (is_directory) {
        return tr(L"Folder");
    }

    const std::size_t slash = name.find_last_of(L"\\/");
    if (slash != std::wstring_view::npos) {
        name.remove_prefix(slash + 1);
    }
    const std::size_t dot = name.find_last_of(L'.');
    if (dot == std::wstring_view::npos || dot == 0 || dot + 1 >= name.size()) {
        return tr(L"File");
    }

    const std::wstring extension = lowercase_ascii(name.substr(dot + 1));
    for (const auto& mapping : kTypeMappings) {
        if (extension == mapping.extension) {
            return tr(mapping.label);
        }
    }

    std::wstring upper(extension);
    std::ranges::transform(upper, upper.begin(), [](wchar_t ch) {
        return (ch >= L'a' && ch <= L'z') ? static_cast<wchar_t>(ch - L'a' + L'A') : ch;
    });
    return tr(L"{} file", { upper });
}

} // namespace uf::core
