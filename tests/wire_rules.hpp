#pragma once

#include <aglio/codec.hpp>
#include <aglio/packager.hpp>
#include <aglio/serializer.hpp>
#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <tuple>
#include <variant>
#include <vector>
#ifdef AGLIO_USE_MP_UNITS
    #include <mp-units/systems/si.h>
#endif

// The wire, rule by rule, as golden bytes: what two ends built from different aglio versions, compilers or targets
// rely on to read each other. A failing check here is a change of the encoding: deliberate only together with a bump
// of aglio::wireFormat (shape.hpp) and a "Wire:" line in CHANGELOG.md - never by editing the bytes to match.
namespace Test::WireRules {

template<typename... B>
constexpr std::array<std::byte,
                     sizeof...(B)>
wire(B... b) {
    return {static_cast<std::byte>(b)...};
}

template<typename T,
         std::size_t N>
constexpr bool encodesAs(T const&             v,
                         std::array<std::byte,
                                    N> const& want) {
    std::vector<std::byte> out;
    return aglio::encode<std::uint16_t>(out, v) && std::ranges::equal(out, want);
}

template<typename T,
         std::size_t N>
constexpr T decoded(std::array<std::byte,
                               N> const& in) {
    T out{};
    if(!aglio::decode<std::uint16_t>(in, out)) { return T{}; }
    return out;
}

template<typename T,
         std::size_t N>
constexpr bool refused(std::array<std::byte,
                                  N> const& in) {
    T out{};
    return !aglio::decode<std::uint16_t>(in, out);
}

// ---- the encoding rules, with a 16-bit count type

// numbers: their bytes, little-endian, at their own width
static_assert(encodesAs(std::uint8_t{0xAB},
                        wire(0xAB)));
static_assert(encodesAs(std::uint16_t{0x0102},
                        wire(0x02,
                             0x01)));
static_assert(encodesAs(std::int32_t{-2},
                        wire(0xFE,
                             0xFF,
                             0xFF,
                             0xFF)));
static_assert(encodesAs(1.5F,
                        wire(0x00,
                             0x00,
                             0xC0,
                             0x3F)));

// bool: one byte, 0 or 1; any other byte reads as true
static_assert(encodesAs(true,
                        wire(0x01)));
static_assert(encodesAs(false,
                        wire(0x00)));
static_assert(decoded<bool>(wire(0x02)));

// an enum: its underlying integer, read unchecked - a value no enumerator has is kept as it is
enum class Level : std::uint16_t { low = 0x0102 };
enum class Fault : std::uint8_t { none = 0, busy = 1 };
static_assert(encodesAs(Level::low,
                        wire(0x02,
                             0x01)));
static_assert(static_cast<std::uint8_t>(decoded<Fault>(wire(0x77))) == 0x77);

// a range: a Size_t count, then the elements; a std::array too, with its count
static_assert(encodesAs(std::vector<std::uint8_t>{7,
                                                  9},
                        wire(0x02,
                             0x00,
                             0x07,
                             0x09)));
static_assert(encodesAs(std::string{"ab"},
                        wire(0x02,
                             0x00,
                             'a',
                             'b')));
static_assert(encodesAs(std::array<std::uint16_t,
                                   2>{1,
                                      2},
                        wire(0x02,
                             0x00,
                             0x01,
                             0x00,
                             0x02,
                             0x00)));
static_assert(encodesAs(std::vector<std::uint8_t>{},
                        wire(0x00,
                             0x00)));
// a std::array reads only its own count
static_assert(refused<std::array<std::uint8_t,
                                 2>>(wire(0x01,
                                          0x00,
                                          0x07)));
static_assert(refused<std::array<std::uint8_t,
                                 2>>(wire(0x03,
                                          0x00,
                                          0x07,
                                          0x08,
                                          0x09)));
static_assert(decoded<std::array<std::uint8_t,
                                 2>>(wire(0x02,
                                          0x00,
                                          0x07,
                                          0x08))
              == std::array<std::uint8_t,
                            2>{7,
                               8});
// a C array: the same bytes as the std::array of its extent, and it too reads only its own count
constexpr std::uint8_t cArray[2]{7, 8};
static_assert(encodesAs(cArray,
                        wire(0x02,
                             0x00,
                             0x07,
                             0x08)));
static_assert(refused<std::uint8_t[3]>(wire(0x02,
                                            0x00,
                                            0x07,
                                            0x08)));

// a map (in TEST_CASE below: std::map is no constexpr type): a count, then key and value of each entry, in order

// optional: a one-byte flag (1 = a value follows)
static_assert(encodesAs(std::optional<std::uint16_t>{},
                        wire(0x00)));
static_assert(encodesAs(std::optional<std::uint16_t>{0x0102},
                        wire(0x01,
                             0x02,
                             0x01)));

// expected: a one-byte flag (1 = the value, 0 = the error), then that one; void has nothing
static_assert(encodesAs(std::expected<std::uint16_t,
                                      Fault>{0x0102},
                        wire(0x01,
                             0x02,
                             0x01)));
static_assert(encodesAs(std::expected<std::uint16_t,
                                      Fault>{std::unexpected{Fault::busy}},
                        wire(0x00,
                             0x01)));
static_assert(encodesAs(std::expected<void,
                                      Fault>{},
                        wire(0x01)));
static_assert(encodesAs(std::expected<void,
                                      Fault>{std::unexpected{Fault::busy}},
                        wire(0x00,
                             0x01)));

// variant: a one-byte index, then the alternative
static_assert(encodesAs(std::variant<std::uint8_t,
                                     std::uint16_t>{std::uint16_t{0x0304}},
                        wire(0x01,
                             0x04,
                             0x03)));

// a tuple and a struct: the members in order, nothing between them, no count
struct Pair {
    std::uint8_t  first{};
    std::uint16_t second{};
};

static_assert(encodesAs(Pair{.first  = 1,
                             .second = 0x0203},
                        wire(0x01,
                             0x03,
                             0x02)));
static_assert(encodesAs(std::tuple<std::uint8_t,
                                   std::uint16_t>{1,
                                                  0x0203},
                        wire(0x01,
                             0x03,
                             0x02)));

// a duration: its count at its own rep - a minute or longer as a 32-bit count
static_assert(encodesAs(std::chrono::duration<std::int64_t,
                                              std::milli>{1000},
                        wire(0xE8,
                             0x03,
                             0x00,
                             0x00,
                             0x00,
                             0x00,
                             0x00,
                             0x00)));
static_assert(encodesAs(std::chrono::duration<std::int16_t,
                                              std::milli>{-1},
                        wire(0xFF,
                             0xFF)));
static_assert(encodesAs(std::chrono::minutes{2},
                        wire(0x02,
                             0x00,
                             0x00,
                             0x00)));
static_assert(encodesAs(std::chrono::hours{1},
                        wire(0x01,
                             0x00,
                             0x00,
                             0x00)));

#ifdef AGLIO_USE_MP_UNITS
// a quantity: its number, at its rep (the unit is the type's, not the wire's)
static_assert(
  encodesAs(mp_units::quantity<mp_units::si::milli<mp_units::si::ampere>,
                               std::uint16_t>{std::uint16_t{0x0102},
                                              mp_units::si::milli<mp_units::si::ampere>},
            wire(0x02,
                 0x01)));
#endif

// ---- frames: start 0x55AA, a 16-bit size, header data, a header CRC and a body CRC, both CRC-16/IBM-3740

/// CRC-16/IBM-3740: poly 0x1021, init 0xFFFF, not reflected, no final xor (check value 0x29B1).
struct Crc16 {
    using type = std::uint16_t;

    static constexpr type calc(std::span<std::byte const> data) {
        std::uint16_t crc = 0xFFFF;
        for(auto const b : data) {
            crc = static_cast<std::uint16_t>(
              crc ^ static_cast<std::uint16_t>(std::to_integer<unsigned>(b) << 8U));
            for(int i = 0; i < 8; ++i) {
                unsigned const u = crc;
                crc = static_cast<std::uint16_t>((u & 0x8000U) != 0U ? ((u << 1U) ^ 0x1021U)
                                                                     : (u << 1U));
            }
        }
        return crc;
    }
};

static_assert(Crc16::calc(wire('1',
                               '2',
                               '3',
                               '4',
                               '5',
                               '6',
                               '7',
                               '8',
                               '9'))
              == 0x29B1);

struct FrameId {
    std::uint32_t  value{};
    constexpr bool operator==(FrameId const&) const = default;
};

struct FrameConfig {
    using Crc                                   = Crc16;
    using Size_t                                = std::uint16_t;
    static constexpr bool          useHeaderCrc = true;
    static constexpr std::uint16_t packageStart = 0x55AA;
    static constexpr Size_t        maxSize      = 4096;
    using HeaderData                            = FrameId;
};

using P = aglio::Packager<FrameConfig>;

struct Empty {
    constexpr bool operator==(Empty const&) const = default;
};

struct Setting {
    bool                                            enable{};
    float                                           level{};
    std::chrono::duration<std::int64_t, std::milli> window{};
    constexpr bool                                  operator==(Setting const&) const = default;
};

using Request  = std::variant<Empty, Setting>;
using Response = std::variant<std::uint32_t, std::expected<void, Fault>, Fault>;
/// The last alternative of Response as its index and value: the same bytes.
using FaultReply = std::tuple<std::uint8_t, Fault>;

// start AA 55, size (body + its CRC), id, header CRC, body, body CRC
static_assert(P::frameOverhead == 2 + 2 + 4 + 2 + 2);
static_assert(P::maxFrameSize == 4096);
static_assert(P::maxPackedSize<FaultReply> == 14);

template<typename T>
constexpr std::vector<std::byte> framed(T const&      v,
                                        std::uint32_t id) {
    std::vector<std::byte> out;
    if(!P::pack(out, v, FrameId{id})) { return {}; }
    return out;
}

template<typename T,
         std::size_t N>
constexpr bool framesAs(T const&             v,
                        std::uint32_t        id,
                        std::array<std::byte,
                                   N> const& want) {
    return std::ranges::equal(framed(v, id), want);
}

constexpr auto faultFrame
  = wire(0xAA, 0x55, 0x04, 0x00, 0x03, 0x00, 0x00, 0x00, 0xE6, 0x28, 0x02, 0x01, 0x4C, 0x6B);

static_assert(framesAs(Request{Empty{}},
                       1,
                       wire(0xAA,
                            0x55,
                            0x03,
                            0x00,
                            0x01,
                            0x00,
                            0x00,
                            0x00,
                            0xCF,
                            0x0D,
                            0x00,
                            0xF0,
                            0xE1)));
static_assert(framesAs(Response{std::uint32_t{0x01020304}},
                       1,
                       wire(0xAA,
                            0x55,
                            0x07,
                            0x00,
                            0x01,
                            0x00,
                            0x00,
                            0x00,
                            0x6E,
                            0x0B,
                            0x00,
                            0x04,
                            0x03,
                            0x02,
                            0x01,
                            0xEE,
                            0xF4)));
static_assert(framesAs(
  Request{
    Setting{.enable = true,
            .level  = 1.5F,
            .window = std::chrono::milliseconds{1000}}
},
  2,
  wire(0xAA,
       0x55,
       0x10,
       0x00,
       0x02,
       0x00,
       0x00,
       0x00,
       0x77,
       0x42,
       0x01,
       0x01,
       0x00,
       0x00,
       0xC0,
       0x3F,
       0xE8,
       0x03,
       0x00,
       0x00,
       0x00,
       0x00,
       0x00,
       0x00,
       0x71,
       0xDB)));
static_assert(framesAs(Response{std::in_place_index<1>,
                                std::unexpected{Fault::busy}},
                       2,
                       wire(0xAA,
                            0x55,
                            0x05,
                            0x00,
                            0x02,
                            0x00,
                            0x00,
                            0x00,
                            0xF2,
                            0x1B,
                            0x01,
                            0x00,
                            0x01,
                            0x8D,
                            0xEB)));
static_assert(framesAs(Response{Fault::busy},
                       3,
                       faultFrame));
// a tuple of an index and a value is that variant alternative: a reply can be written without the variant
static_assert(framesAs(FaultReply{std::uint8_t{2},
                                  Fault::busy},
                       3,
                       faultFrame));

// ---- what unpack reports: `consumed` on success, parseFailure and needMoreData

template<std::size_t N>
constexpr std::vector<std::byte> junkThenFault(std::array<std::byte,
                                                          N> const& junk,
                                               std::size_t frameBytes = faultFrame.size()) {
    std::vector<std::byte> in(junk.begin(), junk.end());
    in.insert(in.end(),
              faultFrame.begin(),
              std::next(faultFrame.begin(), static_cast<std::ptrdiff_t>(frameBytes)));
    return in;
}

// junk in front is skipped inside the success: consumed = junk + frame
constexpr bool junkSkippedInSuccess() {
    auto       in = junkThenFault(wire(0x00, 0x13, 0x37));
    Response   msg{};
    auto const r = P::unpack(in, msg);
    return r && r->consumed == 17 && r->headerData.value == 3 && msg.index() == 2
        && std::get<2>(msg) == Fault::busy;
}

static_assert(junkSkippedInSuccess());

// junk holding the start marker's bytes is junk too
constexpr bool markerBytesInJunk() {
    auto       in = junkThenFault(wire(0xAA, 0xAA, 0x55));
    Response   msg{};
    auto const r = P::unpack(in, msg);
    return r && r->consumed == 17;
}

static_assert(markerBytesInJunk());

// a frame not all there: needMoreData, consumed = the junk in front of its header (droppable)
constexpr bool cutFrameWaits() {
    auto       in = junkThenFault(wire(0x00, 0x13), 11);
    Response   msg{};
    auto const r = P::unpack(in, msg);
    return !r && r.error().kind == aglio::UnpackErrorKind::needMoreData && r.error().consumed == 2;
}

static_assert(cutFrameWaits());

// a damaged body under a sound header: parseFailure behind the frame, with its header data (answerable)
constexpr bool damagedBodyKeepsId() {
    std::vector<std::byte> in(faultFrame.begin(), faultFrame.end());
    in.at(10) ^= std::byte{0x40};
    Response   msg{};
    auto const r = P::unpack(in, msg);
    return !r && r.error().kind == aglio::UnpackErrorKind::parseFailure && r.error().consumed == 14
        && r.error().headerData.value == 3;
}

static_assert(damagedBodyKeepsId());

// a body that reads as T with bytes left over: parseFailure, consumed the whole frame, its header data kept
constexpr bool leftOverByteRefused() {
    auto       in = framed(std::tuple<std::uint8_t, Fault, std::uint8_t>{2, Fault::busy, 9}, 4);
    Response   msg{};
    auto const r = P::unpack(in, msg);
    return !in.empty() && !r && r.error().kind == aglio::UnpackErrorKind::parseFailure
        && r.error().consumed == in.size() && r.error().headerData.value == 4;
}

static_assert(leftOverByteRefused());

// an enum value no enumerator has, under a sound CRC, is read as its integer
constexpr bool unknownEnumeratorRead() {
    std::vector<std::byte> in(faultFrame.begin(), faultFrame.end());
    in.at(11) = std::byte{0x77};
    std::array const body{in.at(10), in.at(11)};
    auto const       crc = Crc16::calc(body);
    in.at(12)            = static_cast<std::byte>(crc & 0xFFU);
    in.at(13)            = static_cast<std::byte>(crc >> 8U);
    Response   msg{};
    auto const r = P::unpack(in, msg);
    return r && msg.index() == 2 && static_cast<std::uint8_t>(std::get<2>(msg)) == 0x77;
}

static_assert(unknownEnumeratorRead());

// ---- maxSize on the receive side: a sound header announcing a longer frame is refused at once (unpack and
// validate here; take, which needs a config without HeaderData, answers tooLong: framing.hpp)

/// A sound header (start, size = body + its CRC, id, header CRC) followed by `bodyBytes` zero bytes of its body.
constexpr std::vector<std::byte> headerAnnouncing(std::uint16_t size,
                                                  std::size_t   bodyBytes) {
    std::vector<std::byte> in{std::byte{0xAA},
                              std::byte{0x55},
                              static_cast<std::byte>(size & 0xFFU),
                              static_cast<std::byte>(size >> 8U),
                              std::byte{0x07},
                              std::byte{0x00},
                              std::byte{0x00},
                              std::byte{0x00}};
    auto const             crc = Crc16::calc(in);
    in.push_back(static_cast<std::byte>(crc & 0xFFU));
    in.push_back(static_cast<std::byte>(crc >> 8U));
    in.resize(in.size() + bodyBytes);
    return in;
}

// the header as pack writes it (faultFrame's, with its size and id)
constexpr bool headerLikePack() {
    auto in        = headerAnnouncing(4, 0);
    in.at(4)       = std::byte{0x03};
    auto const crc = Crc16::calc(std::span{in}.first(8));
    in.at(8)       = static_cast<std::byte>(crc & 0xFFU);
    in.at(9)       = static_cast<std::byte>(crc >> 8U);
    return std::ranges::equal(in, std::span{faultFrame}.first(P::frameHeaderSize));
}

static_assert(headerLikePack());

// 10 + 4086 = 4096: the longest frame, waited for (needMoreData, nothing droppable)
constexpr bool longestWaitedFor() {
    auto const             in = headerAnnouncing(4086, 100);
    std::vector<std::byte> msg;
    auto const             r = P::unpack(in, msg);
    auto const             v = P::validate(in);
    return !r && r.error().kind == aglio::UnpackErrorKind::needMoreData && r.error().consumed == 0
        && !v && v.error().kind == aglio::UnpackErrorKind::needMoreData && v.error().consumed == 0;
}

static_assert(longestWaitedFor());

// 10 + 4087 = 4097: skipped before its body is there - consumed lies past the header, nothing is waited for
constexpr bool longerRefusedAtOnce() {
    auto const             in = headerAnnouncing(4087, 100);
    std::vector<std::byte> msg;
    auto const             r = P::unpack(in, msg);
    auto const             v = P::validate(in);
    return !r && r.error().kind == aglio::UnpackErrorKind::needMoreData
        && r.error().consumed >= P::frameHeaderSize && !v
        && v.error().kind == aglio::UnpackErrorKind::needMoreData
        && v.error().consumed >= P::frameHeaderSize;
}

static_assert(longerRefusedAtOnce());

}   // namespace Test::WireRules

TEST_CASE("wire rules: maxSize caps the whole frame",
          "[wire]") {
    using namespace Test::WireRules;
    // a byte vector's body is its 2-byte count and its bytes: 12 + 2 + 4082 = 4096
    std::vector<std::byte>       out;
    std::vector<std::byte> const longest(4082, std::byte{0x11});
    REQUIRE(P::pack(out, longest, FrameId{5}));
    CHECK(out.size() == 4096);
    std::vector<std::byte> back;
    auto const             r = P::unpack(out, back);
    REQUIRE(r.has_value());
    CHECK(r->consumed == 4096);
    CHECK((back == longest));

    std::vector<std::byte>       tooLong;
    std::vector<std::byte> const oneMore(4083, std::byte{0x11});
    CHECK_FALSE(P::pack(tooLong, oneMore, FrameId{6}));
    CHECK(tooLong.empty());
}

TEST_CASE("wire rules: a map is a count, then key and value of each entry in its order",
          "[wire]") {
    using namespace Test::WireRules;
    std::map<std::uint8_t, std::uint8_t> const map{
      {2, 20},
      {1, 10}
    };
    CHECK(encodesAs(map, wire(0x02, 0x00, 1, 10, 2, 20)));
}
