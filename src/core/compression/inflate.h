#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <vector>

namespace uf::core {

/// Decompresses a raw DEFLATE stream (RFC 1951) into exactly `expected_size`
/// bytes. Returns false when the stream is damaged, truncated, or produces a
/// different amount of data. Trailing bytes after the final block are ignored.
bool inflate_raw(const std::uint8_t* data, std::size_t size,
                 std::vector<std::uint8_t>& output, std::size_t expected_size);

/// Decompresses a raw DEFLATE stream into `sink` in bounded chunks, without
/// allocating the full output. `sink` returns false to abort. `produced`
/// receives the number of bytes emitted. Returns false when the stream is
/// damaged, the sink aborts, or the output length differs from `expected_size`.
bool inflate_stream(const std::uint8_t* data, std::size_t size,
                    std::uint64_t expected_size,
                    const std::function<bool(const std::uint8_t*, std::size_t)>& sink,
                    std::uint64_t& produced);

} // namespace uf::core
