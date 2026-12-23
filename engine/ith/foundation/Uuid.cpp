#include "ith/foundation/Uuid.h"

#include "ith/foundation/StringUtils.h"
#include "ith/foundation/UuidInternal.h"

#include <array>
#include <bit>
#include <cstddef>
#include <random>
#include <span>

namespace ith {
namespace {

constexpr std::size_t kTextLength = 36;
constexpr std::uint64_t kVersionMask = 0x000000000000f000ull;
constexpr std::uint64_t kVersion4 = 0x0000000000004000ull;
constexpr std::uint64_t kVersion5 = 0x0000000000005000ull;
constexpr std::uint64_t kVariantMask = 0xc000000000000000ull;
constexpr std::uint64_t kVariantRfc = 0x8000000000000000ull;

bool isDashPosition(std::size_t index) {
    return index == 8 || index == 13 || index == 18 || index == 23;
}

std::mt19937_64 makeSeededGenerator() {
    // 256 bits of seed spread over the generator's whole state by seed_seq.
    std::random_device device;
    std::array<std::uint32_t, 8> seedData{};
    for (std::uint32_t& word : seedData) {
        word = device();
    }
    std::seed_seq seed(seedData.begin(), seedData.end());
    return std::mt19937_64(seed);
}

// Streaming SHA-1 (FIPS 180-4, section 6.1). Bytes go in through update(); finish() pads the message
// and returns the digest.
class Sha1 {
public:
    void update(std::span<const std::byte> bytes) noexcept {
        for (const std::byte value : bytes) {
            m_block[m_blockSize] = static_cast<std::uint8_t>(value);
            ++m_blockSize;
            if (m_blockSize == m_block.size()) {
                processBlock();
                m_blockSize = 0;
            }
        }
        m_messageSize += bytes.size();
    }

    std::array<std::uint8_t, 20> finish() noexcept {
        // A one bit, zeros up to 56 bytes into a block, then the message length in bits as a
        // big-endian 64-bit number.
        const std::uint64_t bitLength = static_cast<std::uint64_t>(m_messageSize) * 8u;
        const std::byte marker{0x80};
        update(std::span(&marker, 1));
        const std::byte zero{0};
        while (m_blockSize != 56) {
            update(std::span(&zero, 1));
        }
        std::array<std::byte, 8> length{};
        for (std::size_t index = 0; index < length.size(); ++index) {
            length[index] = static_cast<std::byte>(bitLength >> (56 - (8 * index)));
        }
        update(length);

        std::array<std::uint8_t, 20> digest{};
        for (std::size_t index = 0; index < digest.size(); ++index) {
            digest[index] = static_cast<std::uint8_t>(m_state[index / 4] >> (24 - (8 * (index % 4))));
        }
        return digest;
    }

private:
    void processBlock() noexcept {
        std::array<std::uint32_t, 80> schedule{};
        for (std::size_t index = 0; index < 16; ++index) {
            schedule[index] = (static_cast<std::uint32_t>(m_block[4 * index]) << 24) |
                              (static_cast<std::uint32_t>(m_block[(4 * index) + 1]) << 16) |
                              (static_cast<std::uint32_t>(m_block[(4 * index) + 2]) << 8) |
                              static_cast<std::uint32_t>(m_block[(4 * index) + 3]);
        }
        for (std::size_t index = 16; index < schedule.size(); ++index) {
            schedule[index] =
                std::rotl(schedule[index - 3] ^ schedule[index - 8] ^ schedule[index - 14] ^ schedule[index - 16], 1);
        }

        std::uint32_t a = m_state[0];
        std::uint32_t b = m_state[1];
        std::uint32_t c = m_state[2];
        std::uint32_t d = m_state[3];
        std::uint32_t e = m_state[4];
        for (std::size_t index = 0; index < schedule.size(); ++index) {
            std::uint32_t mix = 0;
            std::uint32_t constant = 0;
            if (index < 20) {
                mix = (b & c) | (~b & d);
                constant = 0x5a827999u;
            } else if (index < 40) {
                mix = b ^ c ^ d;
                constant = 0x6ed9eba1u;
            } else if (index < 60) {
                mix = (b & c) | (b & d) | (c & d);
                constant = 0x8f1bbcdcu;
            } else {
                mix = b ^ c ^ d;
                constant = 0xca62c1d6u;
            }
            const std::uint32_t next = std::rotl(a, 5) + mix + e + constant + schedule[index];
            e = d;
            d = c;
            c = std::rotl(b, 30);
            b = a;
            a = next;
        }
        m_state[0] += a;
        m_state[1] += b;
        m_state[2] += c;
        m_state[3] += d;
        m_state[4] += e;
    }

    std::array<std::uint32_t, 5> m_state{0x67452301u, 0xefcdab89u, 0x98badcfeu, 0x10325476u, 0xc3d2e1f0u};
    std::array<std::uint8_t, 64> m_block{};
    std::size_t m_blockSize = 0;
    std::size_t m_messageSize = 0;
};

// The 16 bytes of `id` in text order (high() first, each half big-endian).
std::array<std::byte, 16> bytesOf(const Uuid& id) noexcept {
    std::array<std::byte, 16> bytes{};
    for (std::size_t index = 0; index < 8; ++index) {
        const auto shift = static_cast<unsigned>(56 - (8 * index));
        bytes[index] = static_cast<std::byte>(id.high() >> shift);
        bytes[index + 8] = static_cast<std::byte>(id.low() >> shift);
    }
    return bytes;
}

} // namespace

namespace detail {

std::array<std::uint8_t, 20> sha1(std::span<const std::byte> message) noexcept {
    Sha1 hash;
    hash.update(message);
    return hash.finish();
}

Uuid nameBasedUuid(const Uuid& space, std::span<const std::byte> name) noexcept {
    Sha1 hash;
    hash.update(bytesOf(space));
    hash.update(name);
    const std::array<std::uint8_t, 20> digest = hash.finish();

    std::uint64_t first = 0;
    std::uint64_t second = 0;
    for (std::size_t index = 0; index < 8; ++index) {
        first = (first << 8) | static_cast<std::uint64_t>(digest[index]);
        second = (second << 8) | static_cast<std::uint64_t>(digest[index + 8]);
    }
    return {(first & ~kVersionMask) | kVersion5, (second & ~kVariantMask) | kVariantRfc};
}

} // namespace detail

Uuid Uuid::derive(const Uuid& parent, const Uuid& name) noexcept {
    return detail::nameBasedUuid(parent, bytesOf(name));
}

Uuid Uuid::generate() {
    static thread_local std::mt19937_64 generator = makeSeededGenerator();
    const std::uint64_t high = generator();
    const std::uint64_t low = generator();
    return {(high & ~kVersionMask) | kVersion4, (low & ~kVariantMask) | kVariantRfc};
}

Expected<Uuid> Uuid::parse(std::string_view text) {
    if (text.size() != kTextLength) {
        return makeError("uuid.malformed", "a Uuid must be 36 characters in the form 8-4-4-4-12");
    }

    std::array<std::uint64_t, 2> halves{};
    std::size_t digitCount = 0;
    for (std::size_t index = 0; index < kTextLength; ++index) {
        if (isDashPosition(index)) {
            if (text[index] != '-') {
                return makeError("uuid.malformed", "a Uuid must have dashes in the form 8-4-4-4-12");
            }
            continue;
        }

        const int digit = hexDigitValue(text[index]);
        if (digit < 0) {
            return makeError("uuid.malformed", "a Uuid may contain only hexadecimal digits and dashes");
        }
        std::uint64_t& half = halves[digitCount / 16];
        half = (half << 4) | static_cast<std::uint64_t>(digit);
        ++digitCount;
    }
    return Uuid{halves[0], halves[1]};
}

std::string Uuid::toString() const {
    constexpr std::string_view kDigits = "0123456789abcdef";
    std::string text(kTextLength, '-');
    std::size_t digitIndex = 0;
    for (std::size_t index = 0; index < kTextLength; ++index) {
        if (isDashPosition(index)) {
            continue;
        }
        const std::uint64_t half = digitIndex < 16 ? m_high : m_low;
        const auto shift = static_cast<unsigned>(60 - (4 * (digitIndex % 16)));
        text[index] = kDigits[(half >> shift) & 0xfu];
        ++digitIndex;
    }
    return text;
}

} // namespace ith
