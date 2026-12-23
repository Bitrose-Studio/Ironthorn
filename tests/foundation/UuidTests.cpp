#include "ith/foundation/Uuid.h"

// The SHA-1 is tested directly: the published FIPS vectors are what prove a frozen format correct.
#include "ith/foundation/UuidInternal.h"

#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_set>
#include <vector>

namespace {

bool isVersion4RfcVariant(const ith::Uuid& id) {
    return ((id.high() >> 12) & 0xfu) == 4 && (id.low() >> 62) == 0b10u;
}

bool isVersion5RfcVariant(const ith::Uuid& id) {
    return ((id.high() >> 12) & 0xfu) == 5 && (id.low() >> 62) == 0b10u;
}

std::span<const std::byte> bytesOf(std::string_view text) {
    return std::as_bytes(std::span<const char>(text.data(), text.size()));
}

std::string sha1Hex(std::span<const std::byte> message) {
    constexpr std::string_view kDigits = "0123456789abcdef";
    std::string text;
    for (const std::uint8_t value : ith::detail::sha1(message)) {
        const auto digit = static_cast<std::size_t>(value);
        text += kDigits[digit >> 4u];
        text += kDigits[digit & 0xfu];
    }
    return text;
}

std::string sha1Hex(std::string_view message) {
    return sha1Hex(bytesOf(message));
}

// The message 0, 1, 2, ... of `size` bytes (each byte the index modulo 256).
std::string sha1HexOfCountingBytes(std::size_t size) {
    std::vector<std::byte> message(size);
    for (std::size_t index = 0; index < size; ++index) {
        message[index] = static_cast<std::byte>(index & 0xffu);
    }
    return sha1Hex(message);
}

ith::Uuid uuidOf(std::string_view text) {
    const ith::Expected<ith::Uuid> parsed = ith::Uuid::parse(text);
    REQUIRE(parsed.hasValue());
    return *parsed;
}

void checkMalformed(std::string_view text) {
    const ith::Expected<ith::Uuid> parsed = ith::Uuid::parse(text);
    REQUIRE_FALSE(parsed.hasValue());
    CHECK(parsed.error().code == "uuid.malformed");
    CHECK_FALSE(parsed.error().message.empty());
}

} // namespace

TEST_SUITE("foundation.uuid") {
    TEST_CASE("the default Uuid is nil") {
        constexpr ith::Uuid id;
        static_assert(id.isNil());
        CHECK(id.toString() == "00000000-0000-0000-0000-000000000000");
        CHECK(id == ith::Uuid(0, 0));
        CHECK_FALSE(ith::Uuid(0, 1).isNil());
        CHECK_FALSE(ith::Uuid(1, 0).isNil());
    }

    TEST_CASE("generate gives version 4, RFC variant identifiers") {
        for (int index = 0; index < 100; ++index) {
            const ith::Uuid id = ith::Uuid::generate();
            CHECK_FALSE(id.isNil());
            CHECK(isVersion4RfcVariant(id));

            const std::string text = id.toString();
            CHECK(text.size() == 36);
            CHECK(text[14] == '4');
            const char variant = text[19];
            CHECK((variant == '8' || variant == '9' || variant == 'a' || variant == 'b'));
        }
    }

    TEST_CASE("generated identifiers do not collide") {
        std::unordered_set<ith::Uuid> seen;
        for (int index = 0; index < 20000; ++index) {
            CHECK(seen.insert(ith::Uuid::generate()).second);
        }
    }

    TEST_CASE("generate is safe to call from several threads, and threads get different values") {
        constexpr int kThreads = 8;
        constexpr int kPerThread = 2000;
        std::vector<std::vector<ith::Uuid>> results(kThreads);
        std::vector<std::thread> threads;
        threads.reserve(kThreads);
        for (int thread = 0; thread < kThreads; ++thread) {
            threads.emplace_back([&results, thread] {
                std::vector<ith::Uuid>& list = results[static_cast<std::size_t>(thread)];
                list.reserve(kPerThread);
                for (int index = 0; index < kPerThread; ++index) {
                    list.push_back(ith::Uuid::generate());
                }
            });
        }
        for (std::thread& thread : threads) {
            thread.join();
        }

        std::set<ith::Uuid> all;
        for (const std::vector<ith::Uuid>& list : results) {
            all.insert(list.begin(), list.end());
        }
        CHECK(all.size() == static_cast<std::size_t>(kThreads * kPerThread));
    }

    TEST_CASE("toString and parse round-trip") {
        const ith::Uuid original(0x0123456789abcdefull, 0x8edcba9876543210ull);
        const std::string text = original.toString();
        CHECK(text == "01234567-89ab-cdef-8edc-ba9876543210");

        const ith::Expected<ith::Uuid> parsed = ith::Uuid::parse(text);
        REQUIRE(parsed.hasValue());
        CHECK(*parsed == original);
        CHECK(parsed->high() == 0x0123456789abcdefull);
        CHECK(parsed->low() == 0x8edcba9876543210ull);
    }

    TEST_CASE("toString and parse round-trip the extreme values") {
        const ith::Uuid max(~0ull, ~0ull);
        CHECK(max.toString() == "ffffffff-ffff-ffff-ffff-ffffffffffff");
        CHECK(*ith::Uuid::parse(max.toString()) == max);

        const ith::Uuid generated = ith::Uuid::generate();
        CHECK(*ith::Uuid::parse(generated.toString()) == generated);
    }

    TEST_CASE("parse accepts uppercase and mixed case") {
        const ith::Expected<ith::Uuid> upper = ith::Uuid::parse("01234567-89AB-CDEF-8EDC-BA9876543210");
        REQUIRE(upper.hasValue());
        CHECK(upper->toString() == "01234567-89ab-cdef-8edc-ba9876543210");

        const ith::Expected<ith::Uuid> mixed = ith::Uuid::parse("01234567-89aB-CdEf-8eDc-bA9876543210");
        REQUIRE(mixed.hasValue());
        CHECK(*mixed == *upper);
    }

    TEST_CASE("parse rejects malformed text") {
        checkMalformed("");
        checkMalformed("01234567-89ab-cdef-8edc-ba987654321");
        checkMalformed("01234567-89ab-cdef-8edc-ba98765432100");
        checkMalformed("0123456789abcdef8edcba9876543210");
        checkMalformed("01234567_89ab_cdef_8edc_ba9876543210");
        checkMalformed("0123456g-89ab-cdef-8edc-ba9876543210");
        checkMalformed("01234567-89ab-cdef-8edc-ba987654321-");
        checkMalformed("-01234567-89ab-cdef-8edc-ba987654321");
        checkMalformed("{1234567-89ab-cdef-8edc-ba987654321}");
        checkMalformed(" 1234567-89ab-cdef-8edc-ba9876543210");
        checkMalformed("0123456789-ab-cdef-8edc-ba9876543210");
        checkMalformed(std::string_view("01234567-89ab-cdef-8edc-ba987654321\0", 36));
    }

    TEST_CASE("Uuids order like their text forms and hash consistently") {
        const ith::Uuid low(1, 5);
        const ith::Uuid high(2, 0);
        CHECK(low < high);
        CHECK(low.toString() < high.toString());
        CHECK(ith::Uuid(1, 4) < low);
        CHECK(std::hash<ith::Uuid>()(low) == std::hash<ith::Uuid>()(ith::Uuid(1, 5)));
    }

    TEST_CASE("equality compares both halves") {
        CHECK(ith::Uuid(1, 2) == ith::Uuid(1, 2));
        CHECK(ith::Uuid(1, 2) != ith::Uuid(1, 3));
        CHECK(ith::Uuid(1, 2) != ith::Uuid(0, 2));
        CHECK(ith::Uuid() == ith::Uuid(0, 0));
        static_assert(ith::Uuid(7, 8) == ith::Uuid(7, 8));
    }

    TEST_CASE("value algorithms work on ranges of Uuids") {
        // A defaulted == let one standard library pick a vectorized find that rejects 16-byte
        // elements at compile time; these calls must keep compiling and give the right answers.
        std::vector<ith::Uuid> ids = {ith::Uuid(1, 1), ith::Uuid(2, 2), ith::Uuid(2, 2), ith::Uuid(3, 3)};
        CHECK(std::ranges::find(ids, ith::Uuid(2, 2)) == ids.begin() + 1);
        CHECK(std::ranges::find(ids, ith::Uuid(4, 4)) == ids.end());
        CHECK(std::find(ids.begin(), ids.end(), ith::Uuid(3, 3)) == ids.begin() + 3);
        CHECK(std::ranges::count(ids, ith::Uuid(2, 2)) == 2);
        ids.erase(std::ranges::unique(ids).begin(), ids.end());
        CHECK(ids == std::vector<ith::Uuid>{ith::Uuid(1, 1), ith::Uuid(2, 2), ith::Uuid(3, 3)});
        CHECK(std::erase(ids, ith::Uuid(1, 1)) == 1);
        CHECK(std::ranges::find(ids, ith::Uuid(1, 1)) == ids.end());
        CHECK(ids.size() == 2);
    }

    TEST_CASE("sha1 matches the FIPS 180 test vectors") {
        CHECK(sha1Hex("") == "da39a3ee5e6b4b0d3255bfef95601890afd80709");
        CHECK(sha1Hex("abc") == "a9993e364706816aba3e25717850c26c9cd0d89d");
        // 56 bytes: the padding needs a second block.
        CHECK(sha1Hex("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq") ==
              "84983e441c3bd26ebaae4aa1f95129e5e54670f1");
        // 112 bytes: two blocks of message, then padding.
        CHECK(sha1Hex("abcdefghbcdefghicdefghijdefghijkefghijklfghijklmghijklmnhijklmnoijklmnopjklmnopqklmnopqrlmn"
                      "opqrsmnopqrstnopqrstu") == "a49b2446a02c645bf419f995b67091253a04a259");
        const std::string million(1'000'000, 'a');
        CHECK(sha1Hex(million) == "34aa973cd4c4daa4f61eeb2bdbad27316534016f");
    }

    TEST_CASE("sha1 pads correctly at every block boundary") {
        // 55 bytes is the longest message whose padding fits in its block; 56 to 63 need another;
        // 64 fills a block exactly. Values from an independent SHA-1 implementation.
        CHECK(sha1HexOfCountingBytes(55) == "8ae2d46729cfe68ff927af5eec9c7d1b66d65ac2");
        CHECK(sha1HexOfCountingBytes(56) == "636e2ec698dac903498e648bd2f3af641d3c88cb");
        CHECK(sha1HexOfCountingBytes(63) == "6d942da0c4392b123528f2905c713a3ce28364bd");
        CHECK(sha1HexOfCountingBytes(64) == "c6138d514ffa2135bfce0ed0b8fac65669917ec7");
        CHECK(sha1HexOfCountingBytes(65) == "69bd728ad6e13cd76ff19751fde427b00e395746");
        CHECK(sha1HexOfCountingBytes(119) == "41c89d06001bab4ab78736b44efe7ce18ce6ae08");
        CHECK(sha1HexOfCountingBytes(120) == "d3dbd653bd8597b7475321b60a36891278e6a04a");
    }

    TEST_CASE("nameBasedUuid matches the RFC 9562 version 5 example") {
        // RFC 9562 appendix A.4: the DNS namespace and the name "www.example.com".
        const ith::Uuid dns = uuidOf("6ba7b810-9dad-11d1-80b4-00c04fd430c8");
        const ith::Uuid id = ith::detail::nameBasedUuid(dns, bytesOf("www.example.com"));
        CHECK(id.toString() == "2ed6657d-e927-568b-95e1-2665a8aea6a2");
        CHECK(isVersion5RfcVariant(id));
    }

    TEST_CASE("derive is the version 5 Uuid of the parent and the name's 16 bytes") {
        const ith::Uuid parent = uuidOf("3f2b8c1e-9d4a-4c1b-8e2f-0a1b2c3d4e5f");
        const ith::Uuid name = uuidOf("01234567-89ab-cdef-8edc-ba9876543210");
        constexpr std::array<std::uint8_t, 16> kNameBytes{0x01, 0x23, 0x45, 0x67, 0x89, 0xab, 0xcd, 0xef,
                                                          0x8e, 0xdc, 0xba, 0x98, 0x76, 0x54, 0x32, 0x10};
        const ith::Uuid derived = ith::Uuid::derive(parent, name);
        CHECK(derived == ith::detail::nameBasedUuid(parent, std::as_bytes(std::span(kNameBytes))));
        CHECK(isVersion5RfcVariant(derived));
        CHECK(derived == ith::Uuid::derive(parent, name));
        CHECK(derived != parent);
        CHECK(derived != name);
        CHECK(ith::Uuid::derive(name, parent) != derived);
    }

    TEST_CASE("derive is frozen: these values are stored in files and must never change") {
        // ADR-0061 rule 4. If this test fails, the change to Uuid::derive is wrong: every saved
        // prefab instance would get new ids. Values from an independent UUIDv5 implementation.
        const ith::Uuid a = uuidOf("3f2b8c1e-9d4a-4c1b-8e2f-0a1b2c3d4e5f");
        const ith::Uuid b = uuidOf("01234567-89ab-cdef-8edc-ba9876543210");
        const ith::Uuid c = uuidOf("c0ffee00-1234-4abc-9def-00112233aabb");
        const ith::Uuid dns = uuidOf("6ba7b810-9dad-11d1-80b4-00c04fd430c8");

        CHECK(ith::Uuid::derive(ith::Uuid(), ith::Uuid()).toString() == "de8a847b-ff8c-543d-a9b8-53a215e6ee77");
        CHECK(ith::Uuid::derive(a, b).toString() == "0806beb6-450a-5b0b-8afb-e0ba2a6a04d4");
        CHECK(ith::Uuid::derive(b, a).toString() == "a0405365-82ef-5a76-8b21-768ee471eb08");
        CHECK(ith::Uuid::derive(dns, b).toString() == "87bf6c40-7371-5278-8895-e51785815b31");
        // A chained key k1/k2 of instance a, as ADR-0061 rule 5 derives it.
        CHECK(ith::Uuid::derive(ith::Uuid::derive(a, b), c).toString() == "01cf07ac-7fa7-50f4-989e-c40a7785ebcb");
    }
}
