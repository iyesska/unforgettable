#include "services/preview_loader.h"

#include "test_framework.h"

#include <string>
#include <string_view>

namespace {

std::string utf16le_bytes(std::wstring_view text) {
    std::string bytes;
    for (wchar_t character : text) {
        bytes.push_back(static_cast<char>(character & 0xFF));
        bytes.push_back(static_cast<char>((character >> 8) & 0xFF));
    }
    return bytes;
}

} // namespace

UF_TEST(preview_kind_uses_extensions_and_directory_state) {
    using uf::services::PreviewKind;
    using uf::services::preview_kind_for;

    UF_CHECK(preview_kind_for(L"C:\\Pictures\\photo.PNG", false) == PreviewKind::Image);
    UF_CHECK(preview_kind_for(L"C:\\Pictures\\photo.jpeg", false) == PreviewKind::Image);
    UF_CHECK(preview_kind_for(L"C:\\notes\\readme.md", false) == PreviewKind::Text);
    UF_CHECK(preview_kind_for(L"C:\\notes\\CMakeLists.txt", false) == PreviewKind::Text);
    UF_CHECK(preview_kind_for(L"C:\\data\\archive.zip", false) == PreviewKind::None);
    UF_CHECK(preview_kind_for(L"C:\\data\\photo.png", true) == PreviewKind::None);
    UF_CHECK(preview_kind_for(L"C:\\LICENSE", false) == PreviewKind::Text);
    UF_CHECK(preview_kind_for(L"C:\\repo\\.gitignore", false) == PreviewKind::Text);
    UF_CHECK(preview_kind_for(L"C:\\weird\\file.xyz", false) == PreviewKind::None);
    // Quick Look shares the content-search text list instead of keeping a
    // second, narrower extension table that drifts from it.
    UF_CHECK(preview_kind_for(L"C:\\site\\app.vue", false) == PreviewKind::Text);
    UF_CHECK(preview_kind_for(L"C:\\site\\app.svelte", false) == PreviewKind::Text);
    UF_CHECK(preview_kind_for(L"C:\\tools\\deploy.ps1", false) == PreviewKind::Text);
    UF_CHECK(preview_kind_for(L"C:\\data\\query.sql", false) == PreviewKind::Text);
    UF_CHECK(preview_kind_for(L"C:\\data\\settings.jsonc", false) == PreviewKind::Text);
    UF_CHECK(preview_kind_for(L"C:\\data\\app.cfg", false) == PreviewKind::Text);
    UF_CHECK(preview_kind_for(L"C:\\project.with.dot\\Gemfile", false) == PreviewKind::Text);
    UF_CHECK(preview_kind_for(L"C:\\project.with.dot\\README", false) == PreviewKind::Text);
}

UF_TEST(preview_text_normalizes_line_endings_and_controls) {
    const std::string bytes = "Hello\r\nWorld\rAgain\t!\x01";
    const std::wstring snippet = uf::services::make_text_snippet(bytes);
    UF_CHECK(snippet == L"Hello\nWorld\nAgain    !");
}

UF_TEST(preview_text_honours_utf8_bom) {
    std::string bytes = "\xEF\xBB\xBF";
    bytes += "caf\xC3\xA9";
    UF_CHECK(uf::services::make_text_snippet(bytes) == L"caf\u00E9");
}

UF_TEST(preview_text_honours_utf16_bom) {
    std::string bytes;
    bytes.push_back('\xFF');
    bytes.push_back('\xFE');
    bytes += utf16le_bytes(L"Hi\nThere");
    UF_CHECK(uf::services::make_text_snippet(bytes) == L"Hi\nThere");
}

UF_TEST(preview_text_rejects_binary_bytes) {
    const std::string bytes("MZ\0\0\x01\x02", 6);
    UF_CHECK(uf::services::make_text_snippet(bytes).empty());
}

UF_TEST(preview_text_stops_at_the_character_limit) {
    const std::string bytes(200, 'a');
    const std::wstring snippet = uf::services::make_text_snippet(bytes, 24);
    UF_CHECK(snippet.size() == 24);
    UF_CHECK(snippet == std::wstring(24, L'a'));
}
