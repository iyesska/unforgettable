#include "test_framework.h"

#include "core/filesystem/thumbnail.h"

using namespace uf::core;

UF_TEST(thumbnail_candidates) {
    UF_CHECK(is_thumbnail_candidate(L"photo.jpg"));
    UF_CHECK(is_thumbnail_candidate(L"photo.JPEG"));
    UF_CHECK(is_thumbnail_candidate(L"clip.MP4"));
    UF_CHECK(is_thumbnail_candidate(L"book.pdf"));
    UF_CHECK(is_thumbnail_candidate(L"design.psd"));
    UF_CHECK(is_thumbnail_candidate(L"archive.epub"));
    UF_CHECK(!is_thumbnail_candidate(L"notes.txt"));
    UF_CHECK(!is_thumbnail_candidate(L"report.docx"));
    UF_CHECK(!is_thumbnail_candidate(L"README"));
    UF_CHECK(!is_thumbnail_candidate(L".gitignore"));
    UF_CHECK(!is_thumbnail_candidate(L"folder.jpg\\"));
}

UF_TEST(thumbnail_candidates_with_paths) {
    UF_CHECK(is_thumbnail_candidate(L"C:\\Pictures\\holiday.png"));
    UF_CHECK(!is_thumbnail_candidate(L"C:\\Documents\\letter.txt"));
}
