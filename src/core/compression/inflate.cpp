#include "core/compression/inflate.h"

#include <array>
#include <cstdint>
#include <functional>
#include <new>
#include <utility>

namespace uf::core {
namespace {

constexpr int kMaxCodeLength = 15;
constexpr int kMaxLiteralCodes = 286;
constexpr int kMaxDistanceCodes = 30;
constexpr int kMaxCodeLengthCodes = 19;
constexpr int kFixedLiteralCodes = 288;

constexpr std::array<int, 29> kLengthBase = {
    3,   4,   5,   6,   7,   8,   9,   10,  11,  13,  15,  17,  19,  23,  27,
    31,  35,  43,  51,  59,  67,  83,  99,  115, 131, 163, 195, 227, 258,
};
constexpr std::array<int, 29> kLengthExtra = {
    0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2,
    2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0,
};
constexpr std::array<int, 30> kDistanceBase = {
    1,    2,    3,    4,    5,    7,    9,    13,   17,   25,   33,   49,   65,   97,   129,
    193,  257,  385,  513,  769,  1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577,
};
constexpr std::array<int, 30> kDistanceExtra = {
    0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6,
    6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13,
};
constexpr std::array<int, 19> kCodeLengthOrder = {
    16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15,
};

/// Little-endian bit reader for the DEFLATE stream.
class BitReader {
public:
    BitReader(const std::uint8_t* data, std::size_t size) : data_(data), size_(size) {}

    bool bits(int count, std::uint32_t& value) {
        while (bit_count_ < count) {
            if (position_ >= size_) {
                return false;
            }
            buffer_ |= static_cast<std::uint64_t>(data_[position_++]) << bit_count_;
            bit_count_ += 8;
        }
        value = static_cast<std::uint32_t>(buffer_ & ((std::uint64_t{1} << count) - 1));
        buffer_ >>= count;
        bit_count_ -= count;
        return true;
    }

    /// Drops the remaining bits of the current byte, as stored blocks require.
    void align_to_byte() {
        const int drop = bit_count_ % 8;
        buffer_ >>= drop;
        bit_count_ -= drop;
    }

private:
    const std::uint8_t* data_ = nullptr;
    std::size_t size_ = 0;
    std::size_t position_ = 0;
    std::uint64_t buffer_ = 0;
    int bit_count_ = 0;
};

struct Huffman {
    std::array<short, kMaxCodeLength + 1> count{};
    std::array<short, kFixedLiteralCodes> symbol{};
};

/// Builds a canonical Huffman table. Returns 0 for a complete code, a positive
/// number when the code is incomplete, and a negative number when it is
/// over-subscribed.
int construct(Huffman& table, const short* lengths, int count) {
    table.count.fill(0);
    for (int index = 0; index < count; ++index) {
        if (lengths[index] < 0 || lengths[index] > kMaxCodeLength) {
            return -1;
        }
        ++table.count[static_cast<std::size_t>(lengths[index])];
    }
    if (table.count[0] == count) {
        return 0;
    }

    int left = 1;
    for (int length = 1; length <= kMaxCodeLength; ++length) {
        left <<= 1;
        left -= table.count[static_cast<std::size_t>(length)];
        if (left < 0) {
            return left;
        }
    }

    std::array<short, kMaxCodeLength + 1> offsets{};
    offsets[1] = 0;
    for (int length = 1; length < kMaxCodeLength; ++length) {
        offsets[static_cast<std::size_t>(length + 1)] =
            static_cast<short>(offsets[static_cast<std::size_t>(length)] +
                               table.count[static_cast<std::size_t>(length)]);
    }
    for (int symbol = 0; symbol < count; ++symbol) {
        if (lengths[symbol] != 0) {
            table.symbol[static_cast<std::size_t>(
                offsets[static_cast<std::size_t>(lengths[symbol])]++)] =
                static_cast<short>(symbol);
        }
    }
    return left;
}

/// Decodes one symbol. Returns a negative value when the bits are not a valid
/// code in the table.
int decode(BitReader& reader, const Huffman& table) {
    int code = 0;
    int first = 0;
    int index = 0;
    for (int length = 1; length <= kMaxCodeLength; ++length) {
        std::uint32_t bit = 0;
        if (!reader.bits(1, bit)) {
            return -1;
        }
        code |= static_cast<int>(bit);
        const int count = table.count[static_cast<std::size_t>(length)];
        if (code - first < count) {
            return table.symbol[static_cast<std::size_t>(index + (code - first))];
        }
        index += count;
        first = (first + count) << 1;
        code <<= 1;
    }
    return -1;
}

bool read_dynamic_tables(BitReader& reader, Huffman& literals, Huffman& distances) {
    std::uint32_t value = 0;
    if (!reader.bits(5, value)) {
        return false;
    }
    const int literal_count = static_cast<int>(value) + 257;
    if (!reader.bits(5, value)) {
        return false;
    }
    const int distance_count = static_cast<int>(value) + 1;
    if (!reader.bits(4, value)) {
        return false;
    }
    const int code_length_count = static_cast<int>(value) + 4;
    if (literal_count > kMaxLiteralCodes || distance_count > kMaxDistanceCodes) {
        return false;
    }

    std::array<short, kMaxLiteralCodes + kMaxDistanceCodes> lengths{};
    for (int index = 0; index < code_length_count; ++index) {
        if (!reader.bits(3, value)) {
            return false;
        }
        lengths[static_cast<std::size_t>(kCodeLengthOrder[static_cast<std::size_t>(index)])] =
            static_cast<short>(value);
    }

    Huffman code_lengths;
    if (construct(code_lengths, lengths.data(), kMaxCodeLengthCodes) != 0) {
        return false;
    }

    const int total = literal_count + distance_count;
    int index = 0;
    while (index < total) {
        const int symbol = decode(reader, code_lengths);
        if (symbol < 0) {
            return false;
        }
        if (symbol < 16) {
            lengths[static_cast<std::size_t>(index++)] = static_cast<short>(symbol);
            continue;
        }

        int repeat = 0;
        short repeated = 0;
        if (symbol == 16) {
            if (index == 0 || !reader.bits(2, value)) {
                return false;
            }
            repeat = 3 + static_cast<int>(value);
            repeated = lengths[static_cast<std::size_t>(index - 1)];
        } else if (symbol == 17) {
            if (!reader.bits(3, value)) {
                return false;
            }
            repeat = 3 + static_cast<int>(value);
        } else {
            if (!reader.bits(7, value)) {
                return false;
            }
            repeat = 11 + static_cast<int>(value);
        }
        if (index + repeat > total) {
            return false;
        }
        for (int step = 0; step < repeat; ++step) {
            lengths[static_cast<std::size_t>(index++)] = repeated;
        }
    }

    int result = construct(literals, lengths.data(), literal_count);
    if (result != 0 &&
        (result < 0 || literal_count != literals.count[0] + literals.count[1])) {
        return false;
    }
    result = construct(distances, lengths.data() + literal_count, distance_count);
    if (result != 0 &&
        (result < 0 || distance_count != distances.count[0] + distances.count[1])) {
        return false;
    }
    return true;
}

template <typename Output>
bool inflate_compressed_block(BitReader& reader, const Huffman& literals,
                              const Huffman& distances, Output& output) {
    while (true) {
        const int symbol = decode(reader, literals);
        if (symbol < 0) {
            return false;
        }
        if (symbol < 256) {
            if (!output.put(static_cast<std::uint8_t>(symbol))) {
                return false;
            }
            continue;
        }
        if (symbol == 256) {
            return true;
        }
        if (symbol > 285) {
            return false;
        }

        std::uint32_t value = 0;
        const std::size_t length_index = static_cast<std::size_t>(symbol - 257);
        const int length_extra = kLengthExtra[length_index];
        if (length_extra > 0 && !reader.bits(length_extra, value)) {
            return false;
        }
        const std::size_t length =
            static_cast<std::size_t>(kLengthBase[length_index]) + value;

        const int distance_symbol = decode(reader, distances);
        if (distance_symbol < 0 || distance_symbol >= kMaxDistanceCodes) {
            return false;
        }
        const std::size_t distance_index = static_cast<std::size_t>(distance_symbol);
        const int distance_extra = kDistanceExtra[distance_index];
        value = 0;
        if (distance_extra > 0 && !reader.bits(distance_extra, value)) {
            return false;
        }
        const std::size_t distance =
            static_cast<std::size_t>(kDistanceBase[distance_index]) + value;
        if (!output.copy(distance, length)) {
            return false;
        }
    }
}

template <typename Output>
bool inflate_blocks(BitReader& reader, Output& output) {
    bool final_block = false;
    while (!final_block) {
        std::uint32_t value = 0;
        if (!reader.bits(1, value)) {
            return false;
        }
        final_block = value != 0;
        if (!reader.bits(2, value)) {
            return false;
        }

        if (value == 0) {
            reader.align_to_byte();
            std::uint32_t length = 0;
            std::uint32_t complement = 0;
            if (!reader.bits(16, length) || !reader.bits(16, complement) ||
                (length ^ complement) != 0xFFFFU) {
                return false;
            }
            for (std::uint32_t index = 0; index < length; ++index) {
                std::uint32_t byte = 0;
                if (!reader.bits(8, byte) ||
                    !output.put(static_cast<std::uint8_t>(byte))) {
                    return false;
                }
            }
            continue;
        }

        Huffman literals;
        Huffman distances;
        if (value == 1) {
            std::array<short, kFixedLiteralCodes> literal_lengths{};
            std::array<short, kMaxDistanceCodes> distance_lengths{};
            for (std::size_t index = 0; index < 144; ++index) {
                literal_lengths[index] = 8;
            }
            for (std::size_t index = 144; index < 256; ++index) {
                literal_lengths[index] = 9;
            }
            for (std::size_t index = 256; index < 280; ++index) {
                literal_lengths[index] = 7;
            }
            for (std::size_t index = 280; index < kFixedLiteralCodes; ++index) {
                literal_lengths[index] = 8;
            }
            distance_lengths.fill(5);
            construct(literals, literal_lengths.data(), kFixedLiteralCodes);
            construct(distances, distance_lengths.data(), kMaxDistanceCodes);
        } else if (value == 2) {
            if (!read_dynamic_tables(reader, literals, distances)) {
                return false;
            }
        } else {
            return false;
        }

        if (!inflate_compressed_block(reader, literals, distances, output)) {
            return false;
        }
    }
    return true;
}

/// Writes into a caller-provided buffer that already has room for the expected
/// output. Keeps the classic in-memory behaviour of `inflate_raw`.
class BufferOutput {
public:
    BufferOutput(std::uint8_t* data, std::size_t capacity)
        : data_(data), capacity_(capacity) {}

    bool put(std::uint8_t byte) {
        if (size_ >= capacity_) {
            return false;
        }
        data_[size_++] = byte;
        return true;
    }

    bool copy(std::size_t distance, std::size_t length) {
        if (distance == 0 || distance > size_ || length > capacity_ - size_) {
            return false;
        }
        for (std::size_t step = 0; step < length; ++step) {
            data_[size_] = data_[size_ - distance];
            ++size_;
        }
        return true;
    }

    [[nodiscard]] std::size_t size() const noexcept {
        return size_;
    }

private:
    std::uint8_t* data_ = nullptr;
    std::size_t capacity_ = 0;
    std::size_t size_ = 0;
};

/// Streams decoded bytes to a sink in bounded chunks while keeping the last
/// 32 KiB of history for DEFLATE back-references.
class StreamOutput {
private:
    static constexpr std::uint64_t kWindowSize = 32768;
    static constexpr std::size_t kStagingSize = 64U * 1024U;

public:
    using Sink = std::function<bool(const std::uint8_t*, std::size_t)>;

    StreamOutput(Sink sink, std::uint64_t expected_size)
        : sink_(std::move(sink)), expected_size_(expected_size) {}

    bool put(std::uint8_t byte) {
        if (failed_ || produced_ >= expected_size_) {
            return false;
        }
        write(byte);
        return !failed_;
    }

    bool copy(std::size_t distance, std::size_t length) {
        if (distance == 0 || distance > produced_ ||
            static_cast<std::uint64_t>(length) > expected_size_ - produced_) {
            return false;
        }
        for (std::size_t step = 0; step < length; ++step) {
            const std::uint8_t byte =
                window_[static_cast<std::size_t>((produced_ - distance) % kWindowSize)];
            write(byte);
            if (failed_) {
                return false;
            }
        }
        return true;
    }

    bool finish() {
        return flush();
    }

    [[nodiscard]] std::uint64_t produced() const noexcept {
        return produced_;
    }

private:
    void write(std::uint8_t byte) {
        window_[static_cast<std::size_t>(produced_ % kWindowSize)] = byte;
        ++produced_;
        staging_[staging_size_++] = byte;
        if (staging_size_ == staging_.size()) {
            flush();
        }
    }

    bool flush() {
        if (failed_) {
            return false;
        }
        if (staging_size_ == 0) {
            return true;
        }
        if (!sink_ || !sink_(staging_.data(), staging_size_)) {
            failed_ = true;
            staging_size_ = 0;
            return false;
        }
        staging_size_ = 0;
        return true;
    }

    Sink sink_;
    std::uint64_t expected_size_ = 0;
    std::uint64_t produced_ = 0;
    std::array<std::uint8_t, kWindowSize> window_{};
    std::array<std::uint8_t, kStagingSize> staging_{};
    std::size_t staging_size_ = 0;
    bool failed_ = false;
};

} // namespace

bool inflate_raw(const std::uint8_t* data, std::size_t size,
                 std::vector<std::uint8_t>& output, std::size_t expected_size) {
    try {
        output.assign(expected_size, 0);
    } catch (const std::bad_alloc&) {
        output.clear();
        return false;
    }

    BitReader reader(data, size);
    BufferOutput sink(output.data(), output.size());
    if (!inflate_blocks(reader, sink)) {
        return false;
    }
    return sink.size() == expected_size;
}

bool inflate_stream(const std::uint8_t* data, std::size_t size,
                    std::uint64_t expected_size,
                    const std::function<bool(const std::uint8_t*, std::size_t)>& sink,
                    std::uint64_t& produced) {
    produced = 0;
    if (!sink) {
        return false;
    }
    BitReader reader(data, size);
    StreamOutput output(sink, expected_size);
    if (!inflate_blocks(reader, output)) {
        return false;
    }
    if (!output.finish()) {
        return false;
    }
    produced = output.produced();
    return produced == expected_size;
}

} // namespace uf::core
