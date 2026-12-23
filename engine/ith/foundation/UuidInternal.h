#pragma once

// SHA-1 and name-based Uuids, the pieces under Uuid::derive. Internal to the foundation module:
// engine code calls Uuid::derive, and only the foundation tests include this header, to check the
// published test vectors.

#include "ith/foundation/Uuid.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

namespace ith::detail {

// The SHA-1 digest (FIPS 180-4) of `message`, in the standard byte order. Thread-safe and
// allocation-free. SHA-1 is broken for security: use it only where collisions can't be forced to
// matter, as for derived ids.
[[nodiscard]] std::array<std::uint8_t, 20> sha1(std::span<const std::byte> message) noexcept;

// The RFC 9562 version 5 Uuid of `name` in the namespace `space`: the first 16 bytes of the SHA-1
// of the namespace's 16 bytes (in text order) followed by `name`, with version 5 and the RFC
// variant set. Thread-safe and allocation-free.
[[nodiscard]] Uuid nameBasedUuid(const Uuid& space, std::span<const std::byte> name) noexcept;

} // namespace ith::detail
