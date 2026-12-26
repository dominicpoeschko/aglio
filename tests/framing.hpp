#pragma once

#include "packager_configs.hpp"
#include "types.hpp"

#include <aglio/codec.hpp>
#include <aglio/inbox.hpp>
#include <aglio/packager.hpp>
#include <aglio/preamble.hpp>
#include <aglio/serialization_buffers.hpp>
#include <aglio/serializer.hpp>
#include <aglio/shape.hpp>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <variant>
#include <vector>

// Constant, BytesView, the whole-buffer codec, strict framing (take/wanted), the one meaning of
// maxSize, shapeHash, Preamble and Inbox.
namespace Test::Framing {

using Magic = aglio::Constant<"AgT\n">;

struct Hello {
    Magic         magic{};
    std::uint32_t version{};
    bool          operator==(Hello const&) const = default;
};

struct Data {
    std::uint32_t        offset{};
    aglio::BytesView<16> bytes{};
    bool                 operator==(Data const&) const = default;
};

struct Strict {
    using Size_t                    = std::uint32_t;
    static constexpr Size_t maxSize = 4 + 32;   // the whole frame
};

struct StrictCrc {
    using Crc                                   = packager::MyCrc;
    using Size_t                                = std::uint16_t;
    static constexpr std::uint16_t packageStart = 0x55AA;
    static constexpr Size_t        maxSize      = 64;
};

struct StrictCrcNoHeader {
    using Crc                            = packager::MyCrc;
    using Size_t                         = std::uint16_t;
    static constexpr bool   useHeaderCrc = false;
    static constexpr Size_t maxSize      = 64;
};

inline std::vector<std::byte> bytesOfText(std::string_view s) {
    std::vector<std::byte> b;
    for(char const c : s) { b.push_back(static_cast<std::byte>(c)); }
    return b;
}

template<typename T>
std::vector<std::byte> packed(T const& v) {
    std::vector<std::byte> out;
    REQUIRE(aglio::Packager<Strict>::pack(out, v));
    return out;
}

// ---------------------------------------------------------------- compile time

static_assert(Magic::size == 4);
static_assert(aglio::serializedSizeV<Magic,
                                     std::uint8_t>
              == 4);
static_assert(aglio::serializedSizeV<Magic,
                                     std::uint32_t>
              == 4);
static_assert(aglio::serializedSizeV<Hello,
                                     std::uint32_t>
              == 8);
static_assert(!aglio::Described<Magic>);
static_assert(!aglio::Described<aglio::BytesView<4>>);
static_assert(aglio::maxSerializedSizeV<aglio::BytesView<16>,
                                        std::uint16_t>
              == 18);
static_assert(aglio::maxSerializedSizeV<Data,
                                        std::uint32_t>
              == 4 + 4 + 16);
static_assert(aglio::StaticCapacityRange<std::array<int,
                                                    3>>);
static_assert(aglio::StaticCapacityRange<Types::StaticVec<int,
                                                          3>>);
static_assert(!aglio::StaticCapacityRange<std::vector<int>>);
static_assert(aglio::FixedCapacityBuffer<Types::StaticVec<std::byte,
                                                          8>>);
static_assert(aglio::FixedCapacityBuffer<aglio::SpanBuffer>);
static_assert(!aglio::FixedCapacityBuffer<std::vector<std::byte>>);

// bytesOf and the golden bytes the users rely on: little-endian numbers, a one byte bool, a one byte
// variant index, a Size_t range count, a Constant without count or terminator.
static_assert(aglio::bytesOf<std::uint8_t>(Hello{.magic   = {},
                                                 .version = 0x01020304})
              == std::array{std::byte{'A'},
                            std::byte{'g'},
                            std::byte{'T'},
                            std::byte{'\n'},
                            std::byte{4},
                            std::byte{3},
                            std::byte{2},
                            std::byte{1}});
static_assert(aglio::bytesOf<std::uint8_t>(true) == std::array{std::byte{1}});
static_assert(aglio::bytesOf<std::uint16_t>(std::array<std::uint8_t,
                                                       2>{7,
                                                          9})
              == std::array{std::byte{2},
                            std::byte{0},
                            std::byte{7},
                            std::byte{9}});

constexpr bool constantRoundTrips() {
    std::array<std::byte, 8> const bytes
      = aglio::bytesOf<std::uint32_t>(Hello{.magic = {}, .version = 5});
    Hello back{};
    return aglio::decode<std::uint32_t>(bytes, back) && back.version == 5;
}

static_assert(constantRoundTrips());

constexpr bool constantRefusesOtherBytes() {
    std::array<std::byte, 8> bytes = aglio::bytesOf<std::uint32_t>(Hello{});
    bytes[2]                       = std::byte{'X'};
    Hello back{};
    return !aglio::decode<std::uint32_t>(bytes, back);
}

static_assert(constantRefusesOtherBytes());

static_assert(Magic::matchesPrefix(std::array{std::byte{'A'},
                                              std::byte{'g'}})
              == std::nullopt);
static_assert(Magic::matchesPrefix(std::array{std::byte{'A'},
                                              std::byte{'x'}})
              == false);
static_assert(Magic::matchesPrefix(aglio::bytesOf<std::uint8_t>(Hello{})) == true);

// take in constant evaluation, through a BytesView into the input
constexpr bool takesInConstantEvaluation() {
    std::array<std::byte, 3> const payload{std::byte{1}, std::byte{2}, std::byte{3}};
    std::vector<std::byte>         wire;
    if(!aglio::Packager<Strict>::pack(wire, Data{.offset = 9, .bytes = {payload}})) {
        return false;
    }
    Data       back{};
    auto const r = aglio::Packager<Strict>::take(wire, back);
    return r && *r == wire.size() && back.offset == 9 && back.bytes.bytes.size() == 3
        && back.bytes.bytes.data() == std::span{wire}.subspan(4 + 4 + 4).data();
}

static_assert(takesInConstantEvaluation());

// the Inbox over a static vector in constant evaluation
constexpr bool inboxInConstantEvaluation() {
    std::vector<std::byte> wire;
    if(!aglio::Packager<Strict>::pack(wire, std::uint32_t{7})) { return false; }
    if(!aglio::Packager<Strict>::pack(wire, std::uint32_t{8})) { return false; }
    aglio::Inbox<aglio::Packager<Strict>, Types::StaticVec<std::byte, 64>> inbox;
    if(inbox.append(wire) != wire.size()) { return false; }
    std::uint32_t a{};
    std::uint32_t b{};
    std::uint32_t c{};
    return inbox.take(a) && inbox.take(b) && !inbox.take(c) && a == 7 && b == 8
        && inbox.pending().empty();
}

static_assert(inboxInConstantEvaluation());

// shapeHash: the same shape from a static and a dynamic container family, another from another
// width, field name, order or Constant
struct ShapeA {
    std::uint16_t             id{};
    std::vector<std::uint8_t> payload{};
};

struct ShapeAStatic {
    std::uint16_t                      id{};
    Types::StaticVec<std::uint8_t, 16> payload{};
};

struct ShapeWider {
    std::uint32_t             id{};
    std::vector<std::uint8_t> payload{};
};

struct ShapeRenamed {
    std::uint16_t             key{};
    std::vector<std::uint8_t> payload{};
};

struct ShapeSwapped {
    std::vector<std::uint8_t> payload{};
    std::uint16_t             id{};
};

static_assert(aglio::shapeHashV<std::uint32_t,
                                ShapeA>
              == aglio::shapeHashV<std::uint32_t,
                                   ShapeAStatic>);
static_assert(aglio::shapeHashV<std::uint32_t,
                                ShapeA>
              != aglio::shapeHashV<std::uint32_t,
                                   ShapeWider>);
static_assert(aglio::shapeHashV<std::uint32_t,
                                ShapeA>
              != aglio::shapeHashV<std::uint32_t,
                                   ShapeRenamed>);
static_assert(aglio::shapeHashV<std::uint32_t,
                                ShapeA>
              != aglio::shapeHashV<std::uint32_t,
                                   ShapeSwapped>);
static_assert(aglio::shapeHashV<std::uint32_t,
                                ShapeA>
              != aglio::shapeHashV<std::uint16_t,
                                   ShapeA>);
// a std::array's reader takes only its own count: the count is part of its shape, unlike a capacity
static_assert(aglio::shapeHashV<std::uint32_t,
                                std::array<int,
                                           3>>
              != aglio::shapeHashV<std::uint32_t,
                                   std::vector<int>>);
static_assert(aglio::shapeHashV<std::uint32_t,
                                std::array<int,
                                           3>>
              != aglio::shapeHashV<std::uint32_t,
                                   std::array<int,
                                              4>>);
static_assert(aglio::shapeHashV<std::uint32_t,
                                std::vector<int>>
              == aglio::shapeHashV<std::uint32_t,
                                   Types::StaticVec<int,
                                                    3>>);
// so is the count of a C array and of a static-extent span (not tuple-like, but their type fixes the count) ...
static_assert(aglio::shapeHashV<std::uint16_t,
                                std::uint8_t[4]>
              != aglio::shapeHashV<std::uint16_t,
                                   std::uint8_t[5]>);
static_assert(aglio::shapeHashV<std::uint16_t,
                                std::uint8_t[4]>
              == aglio::shapeHashV<std::uint16_t,
                                   std::array<std::uint8_t,
                                              4>>);
static_assert(aglio::shapeHashV<std::uint16_t,
                                std::span<std::uint8_t const,
                                          4>>
              != aglio::shapeHashV<std::uint16_t,
                                   std::span<std::uint8_t const,
                                             5>>);
static_assert(aglio::shapeHashV<std::uint16_t,
                                std::span<std::uint8_t const,
                                          4>>
              == aglio::shapeHashV<std::uint16_t,
                                   std::array<std::uint8_t,
                                              4>>);
static_assert(aglio::shapeHashV<std::uint16_t,
                                std::span<std::uint8_t const>>
              == aglio::shapeHashV<std::uint16_t,
                                   std::vector<std::uint8_t>>);
// ... and not a subrange's: tuple-like, but its 2 are its iterators - its count is the object's
static_assert(aglio::shapeHashV<std::uint16_t,
                                std::ranges::subrange<std::uint8_t const*>>
              == aglio::shapeHashV<std::uint16_t,
                                   std::vector<std::uint8_t>>);
static_assert(aglio::serializedSizeV<std::uint8_t[4],
                                     std::uint16_t>
              == 6);
static_assert(aglio::maxSerializedSizeV<std::span<std::uint16_t const,
                                                  3>,
                                        std::uint16_t>
              == 8);
static_assert(!aglio::HasFixedSerializedSize<std::ranges::subrange<std::uint8_t const*>,
                                             std::uint16_t>);
static_assert(!aglio::HasMaxSerializedSize<std::ranges::subrange<std::uint8_t const*>,
                                           std::uint16_t>);
// a BytesView is a count and bytes, as any range of std::byte: its most is a capacity
static_assert(aglio::shapeHashV<std::uint32_t,
                                aglio::BytesView<32>>
              == aglio::shapeHashV<std::uint32_t,
                                   std::vector<std::byte>>);
static_assert(aglio::shapeHashV<std::uint32_t,
                                aglio::BytesView<32>>
              == aglio::shapeHashV<std::uint32_t,
                                   aglio::BytesView<8>>);
static_assert(aglio::shapeHashV<std::uint32_t,
                                aglio::BytesView<8>>
              != aglio::shapeHashV<std::uint32_t,
                                   std::vector<std::uint8_t>>);
static_assert(aglio::shapeHashV<std::uint32_t,
                                aglio::Constant<"ab">>
              != aglio::shapeHashV<std::uint32_t,
                                   aglio::Constant<"ac">>);
static_assert(aglio::shapeHashV<std::uint32_t,
                                std::variant<int,
                                             bool>>
              != aglio::shapeHashV<std::uint32_t,
                                   std::variant<bool,
                                                int>>);
static_assert(aglio::shapeHashV<std::uint32_t,
                                std::chrono::milliseconds>
              != aglio::shapeHashV<std::uint32_t,
                                   std::chrono::microseconds>);
static_assert(aglio::shapeHashV<std::uint32_t,
                                int,
                                bool>
              != aglio::shapeHashV<std::uint32_t,
                                   bool,
                                   int>);

// A serializer of one's own: shapeTag for a wire form of its own, genericShape for aglio's bytes
struct OwnForm {
    std::uint16_t value{};
};

struct SameForm {
    std::uint16_t value{};
};

struct PlainForm {
    std::uint16_t value{};
};

/// Four bytes in memory, one on the wire.
struct Flags {
    bool a{};
    bool b{};
    bool c{};
    bool d{};
    bool operator==(Flags const&) const = default;
};

struct HoldsFlags {
    std::uint16_t before{};
    Flags         flags{};
    std::uint8_t  after{};
    bool          operator==(HoldsFlags const&) const = default;
};

struct Nothing {};

/// 64 bits of hours in memory on every host, 32 on the wire: the large counts are refused.
using Hours64 = std::chrono::duration<std::int64_t, std::ratio<3600>>;

}   // namespace Test::Framing

template<typename SizeT>
struct aglio::TypeSerializer<Test::Framing::Flags, SizeT> {
    static constexpr std::uint64_t shapeTag          = 0x466c6167;
    static constexpr std::size_t   maxSerializedSize = 1;

    static constexpr bool serialize(Test::Framing::Flags const& v,
                                    auto&                       buffer) {
        auto const bits = static_cast<std::uint8_t>((v.a ? 1U : 0U) | (v.b ? 2U : 0U)
                                                    | (v.c ? 4U : 0U) | (v.d ? 8U : 0U));
        return aglio::TypeSerializer<std::uint8_t, SizeT>::serialize(bits, buffer);
    }

    static constexpr bool deserialize(Test::Framing::Flags& v,
                                      auto&                 buffer) {
        std::uint8_t bits{};
        if(!aglio::TypeSerializer<std::uint8_t, SizeT>::deserialize(bits, buffer)) { return false; }
        v = {.a = (bits & 1U) != 0,
             .b = (bits & 2U) != 0,
             .c = (bits & 4U) != 0,
             .d = (bits & 8U) != 0};
        return true;
    }
};

template<typename SizeT>
struct aglio::TypeSerializer<Test::Framing::OwnForm, SizeT> {
    static constexpr std::uint64_t shapeTag = 0x4f776e;

    static constexpr bool serialize(Test::Framing::OwnForm const& v,
                                    auto&                         buffer) {
        return aglio::TypeSerializer<std::uint16_t, SizeT>::serialize(v.value, buffer);
    }
};

template<typename SizeT>
struct aglio::TypeSerializer<Test::Framing::SameForm, SizeT> {
    static constexpr bool genericShape = true;

    static constexpr bool serialize(Test::Framing::SameForm const& v,
                                    auto&                          buffer) {
        return aglio::TypeSerializer<std::uint16_t, SizeT>::serialize(v.value, buffer);
    }
};

namespace Test::Framing {

static_assert(aglio::shapeHashV<std::uint32_t,
                                SameForm>
              != aglio::shapeHashV<std::uint32_t,
                                   OwnForm>);
// genericShape: hashed by its type's shape - a described struct with one member named value
static_assert(aglio::shapeHashV<std::uint32_t,
                                SameForm>
              == aglio::shapeHashV<std::uint32_t,
                                   PlainForm>);

enum class GoldenKind : std::uint8_t { a, b };

/// Pinned by a test: the same number from gcc and clang, on every host. A change of it is a change
/// of the wire (or of shapeHash): look at which before changing the pin.
struct Golden {
    aglio::Constant<"GOLD">                     magic{};
    GoldenKind                                  kind{};
    std::int64_t                                at{};
    std::optional<std::chrono::milliseconds>    timeout{};
    std::variant<std::uint32_t, std::string>    either{};
    std::map<std::uint16_t, std::vector<float>> table{};
    std::expected<bool, std::uint8_t>           result{};
    aglio::BytesView<32>                        blob{};
    std::tuple<double, std::uint8_t>            pair{};
};

inline constexpr std::uint64_t goldenShape = aglio::shapeHashV<std::uint32_t, Golden>;

}   // namespace Test::Framing

TEST_CASE("Constant: written without count, read only as its own bytes",
          "[framing]") {
    using namespace Test::Framing;
    std::vector<std::byte> out;
    REQUIRE(aglio::encode<std::uint16_t>(out, Hello{.magic = {}, .version = 3}));
    CHECK((out
           == std::vector{std::byte{'A'},
                          std::byte{'g'},
                          std::byte{'T'},
                          std::byte{'\n'},
                          std::byte{3},
                          std::byte{0},
                          std::byte{0},
                          std::byte{0}}));
    for(std::size_t i = 0; i < 4; ++i) {
        auto bad = out;
        bad[i]   = std::byte{0};
        Hello back{};
        CHECK_FALSE(aglio::decode<std::uint16_t>(bad, back));
    }
    // inside a fixed-size struct read from a stream-like buffer (the claim path is not taken)
    Hello back{};
    CHECK(aglio::decode<std::uint16_t>(out, back));
    CHECK(back.version == 3);
}

TEST_CASE("BytesView: points into the input; Most taken, Most+1 refused",
          "[framing]") {
    using namespace Test::Framing;
    std::array<std::byte, 17> payload{};
    for(std::size_t i = 0; i < payload.size(); ++i) { payload[i] = static_cast<std::byte>(i); }

    std::vector<std::byte> out;
    REQUIRE(
      aglio::encode<std::uint32_t>(out,
                                   Data{.offset = 1, .bytes = {std::span{payload}.first(16)}}));
    CHECK(out.size() == 4 + 4 + 16);
    Data back{};
    REQUIRE(aglio::decode<std::uint32_t>(out, back));
    CHECK(back.bytes.bytes.data() == std::span{out}.subspan(8).data());
    CHECK(std::ranges::equal(back.bytes.bytes, std::span{payload}.first(16)));

    CHECK_FALSE(aglio::encode<std::uint32_t>(out, Data{.offset = 1, .bytes = {payload}}));
    CHECK(out.empty());

    // a count of 17 on the wire is refused before any byte is claimed
    std::vector<std::byte> wire{std::byte{1},
                                std::byte{0},
                                std::byte{0},
                                std::byte{0},
                                std::byte{17},
                                std::byte{0},
                                std::byte{0},
                                std::byte{0}};
    wire.resize(wire.size() + 17);
    CHECK_FALSE(aglio::decode<std::uint32_t>(wire, back));

    // empty
    REQUIRE(aglio::encode<std::uint32_t>(out, Data{}));
    REQUIRE(aglio::decode<std::uint32_t>(out, back));
    CHECK(back.bytes.bytes.empty());

    // too short for the count it announces
    std::vector<std::byte> shortWire{std::byte{0},
                                     std::byte{0},
                                     std::byte{0},
                                     std::byte{0},
                                     std::byte{4},
                                     std::byte{0},
                                     std::byte{0},
                                     std::byte{0},
                                     std::byte{1}};
    CHECK_FALSE(aglio::decode<std::uint32_t>(shortWire, back));
}

TEST_CASE("decode: the whole buffer or nothing; serializedSize",
          "[framing]") {
    std::vector<std::byte> out;
    REQUIRE(aglio::encode<std::uint8_t>(out, std::string{"abc"}));
    CHECK(aglio::serializedSize<std::uint8_t>(std::string{"abc"}) == out.size());
    CHECK(aglio::serializedSize<std::uint8_t>(std::uint32_t{}) == 4);
    // a range Size_t cannot count has no size
    CHECK(aglio::serializedSize<std::uint8_t>(std::string(300, 'x')) == 0);
    std::string back;
    CHECK(aglio::decode<std::uint8_t>(out, back));
    out.push_back(std::byte{0});
    CHECK_FALSE(aglio::decode<std::uint8_t>(out, back));
}

TEST_CASE("serializedSize: 0 for a fixed-size value that is refused",
          "[framing]") {
    using Test::Framing::Hours64;
    std::vector<std::byte> out;
    Hours64 const          tooMany{std::int64_t{1} << 40};
    REQUIRE_FALSE(aglio::encode<std::uint16_t>(out, tooMany));
    CHECK(aglio::serializedSize<std::uint16_t>(tooMany) == 0);
    CHECK(aglio::serializedSize<std::uint16_t>(Hours64{5}) == 4);

    // more elements than a one byte count holds
    std::array<std::uint8_t, 300> const tooLong{};
    REQUIRE_FALSE(aglio::encode<std::uint8_t>(out, tooLong));
    CHECK(aglio::serializedSize<std::uint8_t>(tooLong) == 0);
    CHECK(aglio::serializedSize<std::uint16_t>(tooLong) == 302);
}

TEST_CASE("a serializer of one's own: the sizes are what it writes, alone and as a member",
          "[framing]") {
    using namespace Test::Framing;
    using P = aglio::Packager<Strict>;
    using S = std::uint32_t;
    // the generic size of its members is not its size; what holds it has no fixed size either
    static_assert(!aglio::HasFixedSerializedSize<Flags, S>);
    static_assert(!aglio::HasFixedSerializedSize<HoldsFlags, S>);
    static_assert(!aglio::HasFixedSerializedSize<std::array<Flags, 2>, S>);
    static_assert(!aglio::HasFixedSerializedSize<std::tuple<Flags, bool>, S>);
    static_assert(aglio::maxSerializedSizeV<HoldsFlags, S> == 2 + 1 + 1);
    // genericShape: aglio's bytes, so aglio's size
    static_assert(aglio::serializedSizeV<SameForm, S> == 2);

    Flags const            flags{.a = true, .b = false, .c = true, .d = false};
    std::vector<std::byte> out;
    REQUIRE(aglio::encode<S>(out, flags));
    CHECK(out.size() == 1);
    CHECK(aglio::serializedSize<S>(flags) == 1);
    std::vector<std::byte> frame;
    REQUIRE(P::pack(frame, flags));
    CHECK(P::packedSize(flags) == frame.size());

    HoldsFlags const holds{.before = 7, .flags = flags, .after = 9};
    frame.clear();
    REQUIRE(P::pack(frame, holds));
    CHECK(P::packedSize(holds) == frame.size());
    HoldsFlags back{};
    REQUIRE(P::take(frame, back));
    CHECK(back == holds);
}

TEST_CASE("packedSize: 0 for what pack refuses",
          "[framing]") {
    using namespace Test::Framing;
    using P16 = aglio::Packager<StrictCrc>;   // maxSize 64, a 16-bit count
    std::vector<std::byte> out;
    // no count for it, and a count but no frame for it
    for(std::size_t const n : std::array<std::size_t, 2>{70000, 64}) {
        std::string const text(n, 'x');
        REQUIRE_FALSE(P16::pack(out, text));
        CHECK(P16::packedSize(text) == 0);
    }
    // the longest that fits, and one more
    std::string text(P16::maxFrameSize - P16::frameOverhead - 2, 'x');
    REQUIRE(P16::pack(out, text));
    CHECK(P16::packedSize(text) == P16::maxFrameSize);
    CHECK(out.size() == P16::maxFrameSize);
    text.push_back('x');
    out.clear();
    REQUIRE_FALSE(P16::pack(out, text));
    CHECK(P16::packedSize(text) == 0);

    Hours64 const tooMany{std::int64_t{1} << 40};
    REQUIRE_FALSE(P16::pack(out, tooMany));
    CHECK(P16::packedSize(tooMany) == 0);

    // an empty struct writes no body, which is no refusal
    REQUIRE(P16::pack(out, Nothing{}));
    CHECK(P16::packedSize(Nothing{}) == P16::frameOverhead);
    CHECK(out.size() == P16::frameOverhead);
}

TEST_CASE("SpanBuffer: pack into the caller's memory, never past it",
          "[framing]") {
    using namespace Test::Framing;
    std::array<std::byte, 12> memory{};
    aglio::SpanBuffer         buffer{memory};
    REQUIRE(aglio::Packager<Strict>::pack(buffer, std::uint32_t{0xAABBCCDD}));
    CHECK(buffer.size() == 8);
    CHECK_FALSE(aglio::Packager<Strict>::pack(buffer, std::uint32_t{1}));
    CHECK(buffer.size() == 8);
    std::uint32_t back{};
    auto const    r = aglio::Packager<Strict>::take(buffer.written(), back);
    REQUIRE(r);
    CHECK(*r == 8);
    CHECK(back == 0xAABBCCDD);

    // reused for the next frame: clear() empties it, the memory stays
    CHECK_FALSE(buffer.empty());
    buffer.clear();
    CHECK(buffer.empty());
    CHECK(buffer.size() == 0);
    CHECK(buffer.max_size() == memory.size());
    REQUIRE(aglio::Packager<Strict>::pack(buffer, std::uint32_t{1}));
    CHECK(buffer.size() == 8);
    CHECK(buffer.data() == memory.data());
}

namespace Test::Framing {
using StrictConfigs = std::tuple<Strict, StrictCrc, StrictCrcNoHeader>;
}   // namespace Test::Framing

TEMPLATE_LIST_TEST_CASE("take: strict framing",
                        "[framing]",
                        Test::Framing::StrictConfigs) {
    using P = aglio::Packager<TestType>;
    std::vector<std::byte> one;
    REQUIRE(P::pack(one, std::string{"hello"}));
    CHECK(P::packedSize(std::string{"hello"}) == one.size());

    SECTION("needMore at every cut, with the right wanted") {
        for(std::size_t cut = 0; cut < one.size(); ++cut) {
            std::string v;
            auto const  r = P::take(std::span{one}.first(cut), v);
            REQUIRE_FALSE(r);
            CHECK(r.error().kind == aglio::TakeErrorKind::needMore);
            CHECK(r.error().wanted == (cut < P::frameHeaderSize ? P::frameHeaderSize : one.size()));
            CHECK(P::wanted(std::span{one}.first(cut)) == r.error().wanted);
        }
    }
    SECTION("two frames back to back") {
        std::vector<std::byte> two = one;
        REQUIRE(P::pack(two, std::string{"x"}));
        std::string a;
        auto const  r1 = P::take(two, a);
        REQUIRE(r1);
        CHECK(*r1 == one.size());
        std::string b;
        auto const  r2 = P::take(std::span{two}.subspan(*r1), b);
        REQUIRE(r2);
        CHECK(a == "hello");
        CHECK(b == "x");
        CHECK(P::wanted(two) == one.size());
    }
    SECTION("garbage in front is malformed, not skipped") {
        if constexpr(requires { TestType::packageStart; }) {
            std::vector<std::byte> bad{std::byte{0x00}};
            bad.insert(bad.end(), one.begin(), one.end());
            std::string v;
            auto const  r = P::take(bad, v);
            REQUIRE_FALSE(r);
            CHECK(r.error().kind == aglio::TakeErrorKind::malformed);
            CHECK(P::wanted(bad) == P::frameHeaderSize);
        }
    }
    SECTION("a body that is no T, or one with a byte left over, is malformed") {
        std::vector<std::byte> extra;
        REQUIRE(P::pack(extra, std::tuple<std::string, std::uint8_t>{"hello", 1}));
        std::string v;
        auto const  r = P::take(extra, v);
        REQUIRE_FALSE(r);
        CHECK(r.error().kind == aglio::TakeErrorKind::malformed);
    }
    SECTION("a flipped body byte") {
        auto bad = one;
        bad.back() ^= std::byte{0x01};
        std::string v;
        auto const  r = P::take(bad, v);
        if constexpr(requires { typename TestType::Crc; }) {
            REQUIRE_FALSE(r);
            CHECK(r.error().kind == aglio::TakeErrorKind::malformed);
        } else {
            // without a CRC the last character just differs
            REQUIRE(r);
            CHECK(v != "hello");
        }
    }
}

TEST_CASE("maxSize caps the whole frame: pack and take agree at the limit",
          "[framing]") {
    using namespace Test::Framing;
    using P = aglio::Packager<Strict>;                         // maxSize 36: header 4 + body 32
    std::vector<std::uint8_t> body(32 - 4, std::uint8_t{7});   // count 4 + 28 = 32
    std::vector<std::byte>    wire;
    REQUIRE(P::pack(wire, body));
    CHECK(wire.size() == P::maxFrameSize);
    std::vector<std::uint8_t> back;
    REQUIRE(P::take(wire, back));
    REQUIRE(P::unpack(wire, back).has_value());

    body.push_back(1);
    std::vector<std::byte> tooBig;
    CHECK_FALSE(P::pack(tooBig, body));

    // a header announcing one byte more than fits: tooLong at once, before any body
    std::vector<std::byte> header{std::byte{33}, std::byte{0}, std::byte{0}, std::byte{0}};
    auto const             r = P::take(header, back);
    REQUIRE_FALSE(r);
    CHECK(r.error().kind == aglio::TakeErrorKind::tooLong);
    CHECK(r.error().wanted == 37);
    CHECK(P::wanted(header) == 4);
    // and unpack skips it, as it skips any frame no pack() can write
    header.resize(37);
    auto const u = P::unpack(header, back);
    CHECK_FALSE(u.has_value());
}

TEST_CASE("shapeHash: pinned across compilers",
          "[framing]") {
    // the value gcc 16 printed first; clang 23 gives the same (CI runs both)
    CHECK(Test::Framing::goldenShape == 0xbd08667f1ee0186fULL);
}

TEST_CASE("Preamble: same, other schema, foreign; a prefix sniff",
          "[framing]") {
    using Pre = aglio::Preamble<"AgP\n">;
    static_assert(Pre::size == 4 + 8);
    constexpr auto mine = Pre::bytes(0x1122334455667788ULL);
    CHECK(std::to_integer<int>(mine[4]) == 0x88);
    CHECK(Pre::check(mine, 0x1122334455667788ULL) == Pre::Check::same);
    CHECK(Pre::check(mine, 1) == Pre::Check::otherSchema);
    auto other = mine;
    other[0]   = std::byte{'X'};
    CHECK(Pre::check(other, 0x1122334455667788ULL) == Pre::Check::foreign);
    CHECK(Pre::mayBe(std::span{mine}.first(2)) == std::nullopt);
    CHECK(Pre::mayBe(std::span{other}.first(2)) == false);
    CHECK(Pre::mayBe(mine) == true);
}

TEST_CASE("Inbox: strict take across reads, the last frame valid until the next",
          "[framing]") {
    using namespace Test::Framing;
    using P = aglio::Packager<Strict>;
    std::array<std::byte, 5> payload{std::byte{1},
                                     std::byte{2},
                                     std::byte{3},
                                     std::byte{4},
                                     std::byte{5}};
    std::vector<std::byte>   wire;
    for(std::uint32_t i = 0; i < 20; ++i) {
        REQUIRE(P::pack(wire, Data{.offset = i, .bytes = {payload}}));
    }

    SECTION("a growing std::vector, fed in pieces of every size") {
        for(std::size_t piece = 1; piece < 40; ++piece) {
            aglio::Inbox<P, std::vector<std::byte>> inbox;
            std::uint32_t                           next{};
            for(std::size_t at = 0; at < wire.size(); at += piece) {
                auto const chunk = std::span{wire}.subspan(at, std::min(piece, wire.size() - at));
                auto const room  = inbox.writable(chunk.size());
                REQUIRE(room.size() == chunk.size());
                std::ranges::copy(chunk, room.begin());
                inbox.commit(chunk.size());
                while(true) {
                    Data       d{};
                    auto const r = inbox.take(d);
                    if(!r) {
                        REQUIRE(r.error().kind == aglio::TakeErrorKind::needMore);
                        break;
                    }
                    CHECK(d.offset == next++);
                    CHECK(std::ranges::equal(d.bytes.bytes, payload));
                }
            }
            CHECK(next == 20);
            CHECK(inbox.pending().empty());
        }
    }
    SECTION("a static vector: back-pressure, then tooLong for a frame it cannot hold") {
        aglio::Inbox<P, Types::StaticVec<std::byte, 24>> inbox;
        std::size_t                                      fed{};
        std::uint32_t                                    next{};
        while(next < 20) {
            fed += inbox.append(std::span{wire}.subspan(fed));
            Data d{};
            while(auto const r = inbox.take(d)) { CHECK(d.offset == next++); }
        }
        CHECK(fed == wire.size());

        aglio::Inbox<P, Types::StaticVec<std::byte, 8>> small;
        small.append(wire);
        Data       d{};
        auto const r = small.take(d);
        REQUIRE_FALSE(r);
        CHECK(r.error().kind == aglio::TakeErrorKind::tooLong);
        CHECK(small.full());
    }
    SECTION("a malformed frame stays where it is, the caller decides") {
        aglio::Inbox<P, std::vector<std::byte>> inbox;
        std::vector<std::byte>                  bad{std::byte{0xFF},
                                                    std::byte{0xFF},
                                                    std::byte{0xFF},
                                                    std::byte{0xFF}};
        inbox.append(bad);
        Data       d{};
        auto const r = inbox.take(d);
        REQUIRE_FALSE(r);
        CHECK(r.error().kind == aglio::TakeErrorKind::tooLong);
        CHECK(inbox.pending().size() == 4);
        inbox.consume(4);
        CHECK(inbox.pending().empty());
    }
    SECTION("searching unpack drops garbage at once") {
        using PS = aglio::Packager<StrictCrc>;
        aglio::Inbox<PS, std::vector<std::byte>> inbox;
        std::vector<std::byte>                   stream{std::byte{0x01}, std::byte{0x02}};
        REQUIRE(PS::pack(stream, std::string{"one"}));
        stream.push_back(std::byte{0x03});
        REQUIRE(PS::pack(stream, std::string{"two"}));
        inbox.append(stream);
        std::string a;
        std::string b;
        std::string c;
        REQUIRE(inbox.unpack(a).has_value());
        REQUIRE(inbox.unpack(b).has_value());
        CHECK_FALSE(inbox.unpack(c).has_value());
        CHECK(a == "one");
        CHECK(b == "two");
        CHECK(inbox.pending().empty());
    }
    SECTION("release: the frame handed out goes now, append has its room") {
        aglio::Inbox<P, Types::StaticVec<std::byte, 24>> inbox;   // a frame here is 17 bytes
        REQUIRE(inbox.append(wire) == 24);
        Data d{};
        REQUIRE(inbox.take(d));
        CHECK(d.offset == 0);
        auto const rest = std::span{wire}.subspan(24);
        // the frame still holds its bytes: nothing moves, no room
        CHECK(inbox.append(rest) == 0);
        inbox.release();
        CHECK(inbox.pending().size() == 24 - 17);
        CHECK(inbox.append(rest) == 17);
        REQUIRE(inbox.take(d));
        CHECK(d.offset == 1);
    }
    SECTION("abandonFront: a header whose body never comes is searched past") {
        using PS = aglio::Packager<StrictCrc>;
        std::vector<std::byte> stalled;
        REQUIRE(PS::pack(stalled, std::string(40, 'x')));
        stalled.resize(10);   // its header holds, its body does not come
        REQUIRE(PS::pack(stalled, std::string{"two"}));
        aglio::Inbox<PS, Types::StaticVec<std::byte, 64>> inbox;
        REQUIRE(inbox.append(stalled) == stalled.size());
        std::string v;
        auto const  waiting = inbox.unpack(v);
        REQUIRE_FALSE(waiting.has_value());
        CHECK(waiting.error().kind == aglio::UnpackErrorKind::needMoreData);
        CHECK(inbox.pending().size() == stalled.size());   // the header is where a frame can start
        inbox.abandonFront();
        CHECK(inbox.pending().size() == stalled.size() - 1);
        REQUIRE(inbox.unpack(v).has_value());
        CHECK(v == "two");
        // behind the last frame: abandonFront drops it first, then one byte more
        inbox.append(std::array{std::byte{0x01}, std::byte{0x02}});
        inbox.abandonFront();
        CHECK(inbox.pending().size() == 1);
    }
    SECTION("writable: what was not committed is not there") {
        aglio::Inbox<P, std::vector<std::byte>> inbox;
        auto const                              frame = std::span{wire}.first(17);
        // a read that failed, its commit(0) left out: nothing came
        REQUIRE(inbox.writable(16).size() == 16);
        CHECK(inbox.pending().empty());
        inbox.append(frame);
        CHECK(inbox.pending().size() == frame.size());
        Data d{};
        REQUIRE(inbox.take(d));
        CHECK(d.offset == 0);

        // room asked for again: the new room starts where the old did
        REQUIRE(inbox.writable(40).size() == 40);
        auto const room = inbox.writable(frame.size());
        REQUIRE(room.size() == frame.size());
        std::ranges::copy(frame, room.begin());
        // a take between writable and commit sees nothing of it, and leaves the room as it is
        auto const early = inbox.take(d);
        REQUIRE_FALSE(early);
        CHECK(early.error().kind == aglio::TakeErrorKind::needMore);
        inbox.commit(frame.size());
        REQUIRE(inbox.take(d));
        CHECK(std::ranges::equal(d.bytes.bytes, payload));

        // consume and clear do not reach into the room either
        inbox.release();
        REQUIRE(inbox.writable(8).size() == 8);
        inbox.consume(8);
        inbox.append(frame);
        REQUIRE(inbox.take(d));
        REQUIRE(inbox.writable(8).size() == 8);
        inbox.clear();
        inbox.commit(8);
        CHECK(inbox.pending().empty());
    }
    SECTION("writable in a full static vector: uncommitted room does not count") {
        aglio::Inbox<P, Types::StaticVec<std::byte, 24>> inbox;
        REQUIRE(inbox.writable(24).size() == 24);
        CHECK_FALSE(inbox.full());
        CHECK(inbox.append(wire) == 24);
        CHECK(inbox.full());
        CHECK(inbox.writable(1).empty());
        Data d{};
        REQUIRE(inbox.take(d));
        CHECK(d.offset == 0);
    }
    SECTION("a preamble read by hand, then frames") {
        using Pre = aglio::Preamble<"AgP\n">;
        aglio::Inbox<P, std::vector<std::byte>> inbox;
        auto const                              pre = Pre::bytes(5);
        inbox.append(pre);
        inbox.append(std::span{wire}.first(10));
        REQUIRE(inbox.pending().size() >= Pre::size);
        CHECK(Pre::check(inbox.pending().first<Pre::size>(), 5) == Pre::Check::same);
        inbox.consume(Pre::size);
        inbox.append(std::span{wire}.subspan(10));
        Data d{};
        REQUIRE(inbox.take(d));
        CHECK(d.offset == 0);
    }
}
