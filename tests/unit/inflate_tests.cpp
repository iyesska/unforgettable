#include "core/compression/inflate.h"

#include "test_framework.h"

#include <cstdint>
#include <string>
#include <vector>

namespace {

std::vector<std::uint8_t> fixed_huffman_fixture() {
    return {
        0x4b, 0x49, 0x4d, 0xcb, 0x49, 0x2c, 0x49, 0x4d, 0x51, 0x48, 0xce, 0xcf, 0x2b,
        0x49, 0xcd, 0x2b, 0x51, 0x28, 0xc9, 0x48, 0x2c, 0x51, 0x28, 0x4a, 0x2d, 0x48,
        0x4d, 0x2c, 0x29, 0xb6, 0x52, 0x48, 0x4c, 0x4a, 0xc6, 0x8a, 0x00,
    };
}

std::vector<std::uint8_t> dynamic_huffman_fixture() {
    return {
        0xed, 0x8c, 0xc1, 0x09, 0x00, 0x21, 0x0c, 0x04, 0x5b, 0xd9, 0xd6, 0x56,
        0x0c, 0x2a, 0x97, 0x9c, 0x01, 0xf5, 0x63, 0xf5, 0x9a, 0xcf, 0x55, 0x71,
        0x8f, 0x1d, 0x16, 0x06, 0x86, 0xea, 0x95, 0x48, 0x32, 0x89, 0x42, 0x33,
        0x22, 0x8b, 0xde, 0x2f, 0x3e, 0x9a, 0xf6, 0x17, 0x3b, 0x44, 0x6c, 0xd6,
        0x60, 0xeb, 0x17, 0x0f, 0xdd, 0x09, 0xa5, 0xa5, 0x4c, 0xd8, 0x02, 0xff,
        0xc4, 0x97, 0x38,
    };
}

std::vector<std::uint8_t> stored_fixture() {
    return {
        0x01, 0x22, 0x00, 0xdd, 0xff, 0x73, 0x74, 0x6f, 0x72, 0x65, 0x64, 0x20,
        0x62, 0x6c, 0x6f, 0x63, 0x6b, 0x20, 0x64, 0x61, 0x74, 0x61, 0x20, 0x77,
        0x69, 0x74, 0x68, 0x20, 0x61, 0x20, 0x66, 0x65, 0x77, 0x20, 0x77, 0x6f,
        0x72, 0x64, 0x73,
    };
}

std::string inflate_to_string(const std::vector<std::uint8_t>& compressed,
                              std::size_t expected_size) {
    std::vector<std::uint8_t> output;
    if (!uf::core::inflate_raw(compressed.data(), compressed.size(), output, expected_size)) {
        return {};
    }
    return std::string(output.begin(), output.end());
}

} // namespace

UF_TEST(inflate_raw_decodes_fixed_huffman_block) {
    const std::string expected = "deflated content that repeats: abcabcabcabcabcabcabcabc";
    const std::vector<std::uint8_t> compressed = fixed_huffman_fixture();
    std::vector<std::uint8_t> output;
    UF_REQUIRE(uf::core::inflate_raw(compressed.data(), compressed.size(), output,
                                     expected.size()));
    UF_CHECK(std::string(output.begin(), output.end()) == expected);
}

UF_TEST(inflate_raw_decodes_dynamic_huffman_block) {
    std::string expected;
    for (int repeat = 0; repeat < 5; ++repeat) {
        expected += "alpha beta gamma delta epsilon zeta eta theta iota kappa lambda mu ";
    }
    const std::vector<std::uint8_t> compressed = dynamic_huffman_fixture();
    UF_CHECK(inflate_to_string(compressed, expected.size()) == expected);
}

UF_TEST(inflate_raw_decodes_stored_block) {
    const std::string expected = "stored block data with a few words";
    const std::vector<std::uint8_t> compressed = stored_fixture();
    UF_CHECK(inflate_to_string(compressed, expected.size()) == expected);
}

UF_TEST(inflate_raw_rejects_truncated_stream) {
    const std::vector<std::uint8_t> compressed = fixed_huffman_fixture();
    std::vector<std::uint8_t> truncated(compressed.begin(), compressed.begin() + 10);
    std::vector<std::uint8_t> output;
    UF_CHECK(!uf::core::inflate_raw(truncated.data(), truncated.size(), output, 55));
}

UF_TEST(inflate_raw_rejects_wrong_output_size) {
    const std::vector<std::uint8_t> compressed = fixed_huffman_fixture();
    std::vector<std::uint8_t> output;
    UF_CHECK(!uf::core::inflate_raw(compressed.data(), compressed.size(), output, 54));
    UF_CHECK(!uf::core::inflate_raw(compressed.data(), compressed.size(), output, 56));
}
