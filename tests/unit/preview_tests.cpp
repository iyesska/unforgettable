#include "services/preview_loader.h"

#include "test_framework.h"

#include <windows.h>

#include <shlwapi.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace {

std::string utf16le_bytes(std::wstring_view text) {
    std::string bytes;
    for (wchar_t character : text) {
        bytes.push_back(static_cast<char>(character & 0xFF));
        bytes.push_back(static_cast<char>((character >> 8) & 0xFF));
    }
    return bytes;
}

uf::services::PreviewResult make_pixel_grid(std::uint32_t width, std::uint32_t height) {
    uf::services::PreviewResult result;
    result.image_width = width;
    result.image_height = height;
    result.width = width;
    result.height = height;
    result.stride = width * 4;
    result.pixels.resize(static_cast<std::size_t>(result.stride) * height);
    for (std::uint32_t y = 0; y < height; ++y) {
        for (std::uint32_t x = 0; x < width; ++x) {
            std::uint8_t* pixel =
                result.pixels.data() + static_cast<std::size_t>(y) * result.stride + x * 4;
            pixel[0] = static_cast<std::uint8_t>(1 + x + y * width);
            pixel[1] = 0;
            pixel[2] = 0;
            pixel[3] = 0xFF;
        }
    }
    return result;
}

std::uint8_t pixel_at(const uf::services::PreviewResult& result, std::uint32_t x,
                      std::uint32_t y) {
    return result.pixels[static_cast<std::size_t>(y) * result.stride + x * 4];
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

UF_TEST(preview_exif_orientation_reorients_pixels) {
    using uf::services::apply_exif_orientation;
    using uf::services::PreviewResult;

    constexpr std::uint16_t kMirror = 2;
    constexpr std::uint16_t kRotate180 = 3;
    constexpr std::uint16_t kFlip = 4;
    constexpr std::uint16_t kTranspose = 5;
    constexpr std::uint16_t kRotate90 = 6;
    constexpr std::uint16_t kTransverse = 7;
    constexpr std::uint16_t kRotate270 = 8;

    {
        PreviewResult result = make_pixel_grid(2, 3);
        apply_exif_orientation(result, 1);
        UF_CHECK(result.width == 2);
        UF_CHECK(result.height == 3);
        UF_CHECK(pixel_at(result, 0, 0) == 1);
        UF_CHECK(pixel_at(result, 1, 2) == 6);
    }
    {
        PreviewResult result = make_pixel_grid(2, 3);
        apply_exif_orientation(result, kMirror);
        UF_CHECK(result.width == 2);
        UF_CHECK(result.height == 3);
        UF_CHECK(pixel_at(result, 0, 0) == 2);
        UF_CHECK(pixel_at(result, 1, 0) == 1);
        UF_CHECK(pixel_at(result, 0, 2) == 6);
    }
    {
        PreviewResult result = make_pixel_grid(2, 3);
        apply_exif_orientation(result, kRotate180);
        UF_CHECK(result.width == 2);
        UF_CHECK(result.height == 3);
        UF_CHECK(pixel_at(result, 0, 0) == 6);
        UF_CHECK(pixel_at(result, 1, 2) == 1);
    }
    {
        PreviewResult result = make_pixel_grid(2, 3);
        apply_exif_orientation(result, kFlip);
        UF_CHECK(result.width == 2);
        UF_CHECK(result.height == 3);
        UF_CHECK(pixel_at(result, 0, 0) == 5);
        UF_CHECK(pixel_at(result, 1, 2) == 2);
    }
    {
        PreviewResult result = make_pixel_grid(2, 3);
        apply_exif_orientation(result, kTranspose);
        UF_CHECK(result.width == 3);
        UF_CHECK(result.height == 2);
        UF_CHECK(result.image_width == 3);
        UF_CHECK(result.image_height == 2);
        UF_CHECK(pixel_at(result, 0, 0) == 1);
        UF_CHECK(pixel_at(result, 2, 0) == 5);
        UF_CHECK(pixel_at(result, 0, 1) == 2);
        UF_CHECK(pixel_at(result, 2, 1) == 6);
    }
    {
        PreviewResult result = make_pixel_grid(2, 3);
        apply_exif_orientation(result, kRotate90);
        UF_CHECK(result.width == 3);
        UF_CHECK(result.height == 2);
        UF_CHECK(result.image_width == 3);
        UF_CHECK(result.image_height == 2);
        UF_CHECK(pixel_at(result, 0, 0) == 5);
        UF_CHECK(pixel_at(result, 2, 0) == 1);
        UF_CHECK(pixel_at(result, 0, 1) == 6);
        UF_CHECK(pixel_at(result, 2, 1) == 2);
    }
    {
        PreviewResult result = make_pixel_grid(2, 3);
        apply_exif_orientation(result, kTransverse);
        UF_CHECK(result.width == 3);
        UF_CHECK(result.height == 2);
        UF_CHECK(pixel_at(result, 0, 0) == 6);
        UF_CHECK(pixel_at(result, 2, 1) == 1);
    }
    {
        PreviewResult result = make_pixel_grid(2, 3);
        apply_exif_orientation(result, kRotate270);
        UF_CHECK(result.width == 3);
        UF_CHECK(result.height == 2);
        UF_CHECK(result.image_width == 3);
        UF_CHECK(result.image_height == 2);
        UF_CHECK(pixel_at(result, 0, 0) == 2);
        UF_CHECK(pixel_at(result, 2, 0) == 6);
        UF_CHECK(pixel_at(result, 0, 1) == 1);
        UF_CHECK(pixel_at(result, 2, 1) == 5);
    }
    {
        PreviewResult result = make_pixel_grid(2, 3);
        apply_exif_orientation(result, 9);
        UF_CHECK(result.width == 2);
        UF_CHECK(result.height == 3);
        UF_CHECK(pixel_at(result, 0, 0) == 1);
        PreviewResult empty;
        apply_exif_orientation(empty, kRotate90);
        UF_CHECK(empty.width == 0);
        UF_CHECK(empty.pixels.empty());
    }
}

UF_TEST(preview_reads_jpeg_exif_orientation) {
    using Microsoft::WRL::ComPtr;
    using uf::services::PreviewKind;
    using uf::services::PreviewLoader;
    using uf::services::PreviewResult;

    const HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    auto cleanup_com = [com] {
        if (SUCCEEDED(com)) {
            CoUninitialize();
        }
    };

    wchar_t temp_dir[MAX_PATH]{};
    GetTempPathW(MAX_PATH, temp_dir);
    const std::wstring path = std::wstring(temp_dir) + L"unforgettable-exif-" +
                              std::to_wstring(GetCurrentProcessId()) + L".jpg";
    std::filesystem::remove(path);

    ComPtr<IWICImagingFactory> factory;
    const HRESULT factory_result = CoCreateInstance(
        CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(factory.GetAddressOf()));
    UF_REQUIRE(SUCCEEDED(factory_result) && factory != nullptr);

    // 8x4 BGR source with four solid quadrants, so JPEG chroma subsampling
    // cannot blur the colours used to check the rotation.
    constexpr UINT kWidth = 8;
    constexpr UINT kHeight = 4;
    constexpr UINT kStride = kWidth * 3;
    std::vector<std::uint8_t> pixels(static_cast<std::size_t>(kStride) * kHeight, 0);
    for (UINT y = 0; y < kHeight; ++y) {
        for (UINT x = 0; x < kWidth; ++x) {
            std::uint8_t* pixel = pixels.data() + static_cast<std::size_t>(y) * kStride + x * 3;
            const bool bottom = y >= kHeight / 2;
            const bool right = x >= kWidth / 2;
            // blue, white, red, green quadrants; each still fully saturated.
            if (bottom && !right) {
                pixel[0] = 255; // blue
            } else if (bottom && right) {
                pixel[0] = 255;
                pixel[1] = 255;
                pixel[2] = 255;
            } else if (!bottom && !right) {
                pixel[2] = 255; // red
            } else {
                pixel[1] = 255; // green
            }
        }
    }

    ComPtr<IWICBitmap> bitmap;
    UF_REQUIRE(SUCCEEDED(factory->CreateBitmapFromMemory(
        kWidth, kHeight, GUID_WICPixelFormat24bppBGR, kStride,
        static_cast<UINT>(pixels.size()), pixels.data(), bitmap.GetAddressOf())));

    bool wrote_orientation = false;
    {
        ComPtr<IStream> stream;
        if (SUCCEEDED(SHCreateStreamOnFileEx(
                path.c_str(), STGM_CREATE | STGM_READWRITE | STGM_SHARE_EXCLUSIVE,
                FILE_ATTRIBUTE_NORMAL, TRUE, nullptr, stream.GetAddressOf()))) {
            ComPtr<IWICBitmapEncoder> encoder;
            if (SUCCEEDED(factory->CreateEncoder(GUID_ContainerFormatJpeg, nullptr,
                                                 encoder.GetAddressOf())) &&
                SUCCEEDED(encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache))) {
                ComPtr<IWICBitmapFrameEncode> frame;
                ComPtr<IPropertyBag2> options;
                if (SUCCEEDED(encoder->CreateNewFrame(frame.GetAddressOf(),
                                                      options.GetAddressOf())) &&
                    SUCCEEDED(frame->Initialize(options.Get())) &&
                    SUCCEEDED(frame->SetSize(kWidth, kHeight))) {
                    WICPixelFormatGUID format = GUID_WICPixelFormat24bppBGR;
                    if (SUCCEEDED(frame->SetPixelFormat(&format))) {
                        ComPtr<IWICMetadataQueryWriter> writer;
                        if (SUCCEEDED(frame->GetMetadataQueryWriter(
                                writer.GetAddressOf()))) {
                            PROPVARIANT value;
                            PropVariantInit(&value);
                            value.vt = VT_UI2;
                            value.uiVal = 6;
                            wrote_orientation = SUCCEEDED(writer->SetMetadataByName(
                                L"/app1/ifd/{ushort=274}", &value));
                            PropVariantClear(&value);
                        }
                        if (SUCCEEDED(frame->WriteSource(bitmap.Get(), nullptr)) &&
                            SUCCEEDED(frame->Commit())) {
                            encoder->Commit();
                        }
                    }
                }
            }
        }
    }

    if (!wrote_orientation) {
        std::filesystem::remove(path);
        cleanup_com();
        UF_CHECK(false);
        return;
    }

    PreviewLoader loader(nullptr, 0);
    loader.Request(path, false, 1);
    PreviewResult result;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (std::chrono::steady_clock::now() < deadline) {
        if (loader.TryTake(1, result)) {
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    loader.Stop();
    std::filesystem::remove(path);

    UF_CHECK(result.kind == PreviewKind::Image);
    UF_CHECK(result.image_width == kHeight);
    UF_CHECK(result.image_height == kWidth);
    UF_CHECK(result.width == kHeight);
    UF_CHECK(result.height == kWidth);
    if (result.pixels.size() >= 4) {
        // Orientation 6 turns the image 90 degrees clockwise, so the blue
        // bottom-left source corner becomes the top-left output pixel.
        UF_CHECK(result.pixels[0] > 180);
        UF_CHECK(result.pixels[1] < 80);
        UF_CHECK(result.pixels[2] < 80);
        UF_CHECK(result.pixels[3] == 0xFF);
    }
    cleanup_com();
}
