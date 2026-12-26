#pragma once

#include <aglio/packager.hpp>
#include <cstddef>
#include <cstdint>
#include <span>

// Packager configurations shared by the Catch2 tests, the fuzz target and the fuzz corpus
// generator. Kept free of Catch2 so the fuzz binaries do not need to link it.
namespace Test::packager {

struct MyCrc {
    using type = std::uint32_t;

    static constexpr type calc(std::span<std::byte const> data) {
        type crc = 0;
        for(auto const b : data) { crc += static_cast<type>(b); }
        return crc;
    }
};

struct MsgId {
    std::uint8_t   msgType{};
    std::uint8_t   channel{};
    constexpr bool operator==(MsgId const&) const = default;
};

struct MsgIdCrc {
    using type = MsgId;

    // The wraparound is intentional for a checksum, so it is done in unsigned arithmetic with an
    // explicit narrowing cast - `+=` on a std::uint8_t promotes to int and trips UBSan's
    // implicit-conversion check, which is fatal in the fuzz build.
    static constexpr type calc(std::span<std::byte const> data) {
        type r{};
        for(auto const b : data) {
            r.msgType = static_cast<std::uint8_t>((r.msgType + static_cast<unsigned>(b)) & 0xFFU);
            r.channel
              = static_cast<std::uint8_t>((r.channel + static_cast<unsigned>(b) * 3U) & 0xFFU);
        }
        return r;
    }
};

namespace Configs {

    struct Minimal {
        using Size_t = std::uint32_t;
    };

    struct SimplePackageStart {
        using Size_t                                = std::uint32_t;
        static constexpr std::uint16_t packageStart = 0xABCD;
    };

    struct SimpleCrc {
        using Crc    = MyCrc;
        using Size_t = std::uint32_t;
    };

    struct CrcNoHeader {
        using Crc                          = MyCrc;
        using Size_t                       = std::uint32_t;
        static constexpr bool useHeaderCrc = false;
    };

    struct Full {
        using Crc                                   = MyCrc;
        using Size_t                                = std::uint32_t;
        static constexpr std::uint16_t packageStart = 0xABCD;
    };

    struct FullNoHeaderCrc {
        using Crc                                   = MyCrc;
        using Size_t                                = std::uint32_t;
        static constexpr std::uint16_t packageStart = 0xABCD;
        static constexpr bool          useHeaderCrc = false;
    };

    struct WithHeaderData {
        using Crc                                   = MyCrc;
        using Size_t                                = std::uint32_t;
        using HeaderData                            = std::uint8_t;
        static constexpr std::uint16_t packageStart = 0xABCD;
    };

    struct WithDescribedHeaderData {
        using Crc                                   = MyCrc;
        using Size_t                                = std::uint32_t;
        using HeaderData                            = MsgId;
        static constexpr std::uint16_t packageStart = 0xABCD;
    };

    struct WithDescribedCrc {
        using Crc                                   = MsgIdCrc;
        using Size_t                                = std::uint32_t;
        static constexpr std::uint16_t packageStart = 0xABCD;
    };

    // A frame limit far below what the message types serialize to, so the maxSize rejection path
    // is reachable: maxSize caps the whole frame, and the 6-byte header leaves 2 body bytes.
    struct SmallMax {
        using Size_t                                = std::uint32_t;
        static constexpr std::uint32_t maxSize      = 8;
        static constexpr std::uint16_t packageStart = 0xABCD;
    };

    // Narrow size field: a 16 bit Size_t makes the header layout differ from the uint32_t
    // configs above and keeps maxSize small enough to be hit by fuzzed bodies.
    struct NarrowSize {
        using Crc                                   = MyCrc;
        using Size_t                                = std::uint16_t;
        static constexpr Size_t        maxSize      = 512;
        static constexpr std::uint16_t packageStart = 0x55AA;
    };

    // One byte size field, for both the framing and the length prefixes the serializer writes.
    // A range with more than 255 elements cannot be expressed, which is how the serializer's
    // "size exceeds Size_t" guard becomes reachable from small inputs.
    struct TinySize {
        using Crc                                  = MyCrc;
        using Size_t                               = std::uint8_t;
        static constexpr Size_t       maxSize      = 200;
        static constexpr std::uint8_t packageStart = 0x7E;
    };

}   // namespace Configs

}   // namespace Test::packager
