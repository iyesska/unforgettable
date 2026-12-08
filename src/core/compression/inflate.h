#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

namespace uf::core {

/// Decompresses a raw DEFLATE stream (RFC 1951) into exactly `expected_size`
/// bytes. Returns false when the stream is damaged, truncated, or produces a
/// different amount of data. Trailing bytes after the final block are ignored.
bool inflate_raw(const std::uint8_t* data, std::size_t size,
                 std::vector<std::uint8_t>& output, std::size_t expected_size);

} // namespace uf::core
