#pragma once

#include "codec.hpp"
#include "serializer.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>

// What two ends of a byte stream say first: who they are (Magic) and which schema they speak (a hash,
// shapeHashV or one of the protocol's own). The answer to the other end's preamble is one of three:
// the same schema, another schema of the same protocol (an update can fix that), or something else.
namespace aglio {

template<FixedString Magic>
struct Preamble {
    /// What goes on the wire: the magic, then the hash (8 bytes, little endian).
    struct Wire {
        Constant<Magic> magic{};
        std::uint64_t   hash{};

        constexpr bool operator==(Wire const&) const = default;
    };

    enum class Check : std::uint8_t {
        same,          ///< the magic, and the hash given
        otherSchema,   ///< the magic, another hash
        foreign,       ///< not this protocol at all
    };

    /// The magic and the hash: what goes on the wire, before anything else.
    static constexpr std::size_t size = serializedSizeV<Wire, std::uint8_t>;

    using Bytes = std::array<std::byte, size>;

    static constexpr Bytes bytes(std::uint64_t hash) {
        return bytesOf<std::uint8_t>(Wire{.magic = {}, .hash = hash});
    }

    /// The other end's preamble against our hash.
    static constexpr Check check(std::span<std::byte const,
                                           size> theirs,
                                 std::uint64_t   own) {
        Wire read{};
        if(!decode<std::uint8_t>(theirs, read)) { return Check::foreign; }
        return read.hash == own ? Check::same : Check::otherSchema;
    }

    /// Whether the first bytes of a stream can still be this preamble: false at the first byte of
    /// the magic that differs, true once the magic is all there, nullopt while it agrees so far. To
    /// tell protocols apart that share a port by how they start.
    static constexpr std::optional<bool> mayBe(std::span<std::byte const> prefix) {
        return Constant<Magic>::matchesPrefix(prefix);
    }
};

}   // namespace aglio
