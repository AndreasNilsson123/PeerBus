#pragma once

#include <cstddef>
#include <cstdint>

namespace peerbus {

// Wire protocol version, see docs/wire-protocol.md.
inline constexpr std::uint32_t kProtocolVersion = 1;

// The largest payload a node sends unless configured otherwise: 1 MiB.
inline constexpr std::size_t kDefaultMaxPayload = 1024 * 1024;

}  // namespace peerbus
