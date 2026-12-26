// libFuzzer entry point for Packager::unpack, ::validate and ::take and for Inbox, which consume
// bytes straight off the wire: no input may crash, hang, read out of bounds or over-allocate, and an
// Inbox fed in pieces finds the frames one whole buffer gives.
//
// Layout: byte 0 picks the case from fuzz_cases.hpp, byte 1 the BoundedBuffer capacity, rest is wire.
#include "fuzz_cases.hpp"

#include <aglio/inbox.hpp>
#include <aglio/packager.hpp>
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <span>
#include <utility>
#include <vector>

namespace {

// pack() destination whose max_size() comes from the input, making the "no room" returns reachable at
// every offset. Fixed array on purpose: a write past max_size() is then an ASan report, not a pass.
struct BoundedBuffer {
    static constexpr std::size_t capacity{4096};

    std::array<std::byte, capacity> storage{};
    std::size_t                     limit{};
    std::size_t                     sz{};

    std::byte* data() AGLIO_LIFETIMEBOUND { return storage.data(); }

    [[nodiscard]] std::size_t size() const { return sz; }

    [[nodiscard]] std::size_t max_size() const { return limit; }

    auto begin() AGLIO_LIFETIMEBOUND { return storage.begin(); }

    void resize(std::size_t n) { sz = n; }
};

// pack() destination with a compile-time capacity (max_size() == capacity(), both static).
template<std::size_t N>
struct FixedBuffer {
    std::array<std::byte, N> storage{};
    std::size_t              sz{};

    static constexpr std::size_t capacity() { return N; }

    static constexpr std::size_t max_size() { return N; }

    [[nodiscard]] std::size_t size() const { return sz; }

    std::byte* data() AGLIO_LIFETIMEBOUND { return storage.data(); }

    auto begin() { return std::span{storage}.first(sz).begin(); }

    auto end() { return std::span{storage}.first(sz).end(); }

    std::byte& operator[](std::size_t i) AGLIO_LIFETIMEBOUND { return storage[i]; }

    void resize(std::size_t n) {
        if(n > N) { std::abort(); }
        for(std::size_t i = sz; i < n; ++i) {
            storage[i] = std::byte{0x5A};
        }   // not zero: a gap shows
        sz = n;
    }
};

// The same with resize_and_overwrite, which the packager then writes through instead of resize().
template<std::size_t N>
struct RawFixedBuffer : FixedBuffer<N> {
    template<typename Op>
    void resize_and_overwrite(std::size_t n,
                              Op&&        op) {
        if(n > N) { std::abort(); }
        std::size_t const kept = op(this->storage.data(), n);
        if(kept > n) { std::abort(); }
        this->sz = kept;
    }
};

static_assert(aglio::Detail::fixedCapacityV<FixedBuffer<8>>);
static_assert(aglio::Detail::Overwritable<RawFixedBuffer<8>>);

template<typename Case,
         typename T>
void packBounded(T const&    value,
                 std::size_t limit) {
    BoundedBuffer buffer{};
    buffer.limit = limit;
    static_cast<void>(Test::fuzz::packCase<Case>(buffer, value));
}

// Packs as it arrived: with the observed header data for HeaderData configs, without for the rest.
template<typename Case,
         typename Buffer,
         typename Result>
bool packLike(Buffer&                    buffer,
              typename Case::Type const& value,
              Result const&              result) {
    using Packager = aglio::Packager<typename Case::Config>;
    if constexpr(requires { Packager::pack(buffer, value, result.headerData); }) {
        return Packager::pack(buffer, value, result.headerData);
    } else {
        return Packager::pack(buffer, value);
    }
}

// Anything accepted must survive a repack/reunpack unchanged, which catches silent truncation and
// aliasing that a crash-only fuzzer sails past.
//
// The oracle is the encoding, not the value: re-encoding a decoded value must give the same bytes.
// That works for floats too, where a fuzzed pattern can be a NaN (never equal to itself) or a signed
// zero (equal to +0.0 while the bytes differ). Value equality is asserted on top where meaningful.
template<typename Case,
         typename Fixed,
         typename Result>
void checkFixed(typename Case::Type const&    value,
                Result const&                 result,
                std::vector<std::byte> const& want,
                std::size_t                   prefix) {
    constexpr std::size_t n = Fixed::capacity();
    Fixed                 fixed{};
    fixed.FixedBuffer<n>::resize(prefix);
    for(std::size_t i = 0; i < prefix; ++i) { fixed.storage[i] = std::byte(0xC0 + i); }
    bool const ok = packLike<Case>(fixed, value, result);
    if(ok != (prefix + want.size() <= n)) { std::abort(); }
    if(!ok && fixed.size() != prefix) { std::abort(); }
    if(ok) {
        if(fixed.size() != prefix + want.size()) { std::abort(); }
        if(!std::equal(want.begin(), want.end(), std::span{fixed.storage}.subspan(prefix).begin()))
        {
            std::abort();
        }
    }
    for(std::size_t i = 0; i < prefix; ++i) {
        if(fixed.storage[i] != std::byte(0xC0 + i)) { std::abort(); }
    }
}

template<typename Case,
         typename Result>
void checkRoundTrip(typename Case::Type const& value,
                    Result const&              result) {
    using Packager = aglio::Packager<typename Case::Config>;

    std::vector<std::byte> first{};
    // Repacking can legitimately fail, e.g. when the body no longer fits Config::maxSize.
    if(!packLike<Case>(first, value, result)) { return; }

    typename Case::Type again{};
    auto const          againResult = Packager::unpack(first, again);
    if(!againResult) { std::abort(); }
    if(againResult->consumed != first.size()) { std::abort(); }
    if constexpr(requires { result.headerData; }) {
        if(!(againResult->headerData == result.headerData)) { std::abort(); }
    }
    if constexpr(Case::valueEq) {
        if(!(again == value)) { std::abort(); }
    }

    // Same value, same package.
    std::vector<std::byte> second{};
    if(!packLike<Case>(second, again, *againResult)) { std::abort(); }
    if(first != second) { std::abort(); }

    // A fixed-capacity buffer gives the same package behind what it already holds, and fits it
    // exactly when the vector's package fits in the room left; a failure leaves it as it was.
    checkFixed<Case, FixedBuffer<4096>>(again, *againResult, first, 3);
    checkFixed<Case, RawFixedBuffer<64>>(again, *againResult, first, 5);
    checkFixed<Case, FixedBuffer<64>>(again, *againResult, first, 5);
    checkFixed<Case, RawFixedBuffer<4096>>(again, *againResult, first, 3);
}

template<typename Case>
void run(std::span<std::byte const> wire,
         std::size_t                packLimit) {
    using Packager = aglio::Packager<typename Case::Config>;
    using Type     = typename Case::Type;

    // A range longer than Size_t can express must be refused, not truncated; with a one byte Size_t
    // any wire over 255 bytes gets there.
    std::vector<std::uint8_t> wireAsRange{};
    wireAsRange.reserve(wire.size());
    for(auto b : wire) { wireAsRange.push_back(static_cast<std::uint8_t>(b)); }
    packBounded<Case>(wireAsRange, packLimit);

    auto span = wire;
    while(!span.empty()) {
        Type       value{};
        auto const result = Packager::unpack(span, value);

        std::size_t const consumed = result ? result->consumed : result.error().consumed;

        // Never more bytes than were offered.
        if(consumed > span.size()) { std::abort(); }

        // needMoreData with nothing to drop: re-running the same bytes would loop. With bytes to drop
        // (no frame can start in them) the rest is searched again, as a caller that drops them does.
        if(consumed == 0) { break; }

        if(result) {
            checkRoundTrip<Case>(value, *result);
            packBounded<Case>(value, packLimit);
        }

        span = span.subspan(consumed);
    }

    // HeaderData configs only: shares find_valid_package with unpack but hands out the raw body.
    if constexpr(requires { Packager::validate(span); }) {
        auto rest = wire;
        while(!rest.empty()) {
            auto const        result   = Packager::validate(rest);
            std::size_t const consumed = result ? result->consumed : result.error().consumed;
            if(consumed > rest.size()) { std::abort(); }
            if(consumed == 0) { break; }
            if(result) {
                // The body must point inside the buffer handed in.
                auto const offset = result->body.data() - rest.data();
                if(offset < 0
                   || static_cast<std::size_t>(offset) + result->body.size() > rest.size())
                {
                    std::abort();
                }
            }
            rest = rest.subspan(consumed);
        }
    }
}

// The frames a searching unpack finds in `wire`, as one buffer, packed again (what a frame's
// "consumed" spans also holds the bytes skipped before it, which differ with the pieces).
template<typename Case>
std::vector<std::vector<std::byte>> framesWhole(std::span<std::byte const> wire) {
    using Packager = aglio::Packager<typename Case::Config>;
    std::vector<std::vector<std::byte>> frames;
    while(!wire.empty()) {
        typename Case::Type v{};
        auto const          r = Packager::unpack(wire, v);
        std::size_t const   n = r ? r->consumed : r.error().consumed;
        if(n == 0) { break; }
        if(r) {
            std::vector<std::byte> again;
            static_cast<void>(packLike<Case>(again, v, *r));
            frames.push_back(std::move(again));
        }
        wire = wire.subspan(n);
    }
    return frames;
}

// Strict take at the front, frame after frame: never more than offered, wanted() agrees, and a
// frame take accepts is one unpack accepts with the same length. Then the same bytes through an
// Inbox in pieces of `piece` bytes, which has to find the frames the whole buffer gives - for take
// and for the searching unpack.
template<typename Case>
void runStrict(std::span<std::byte const> wire,
               std::size_t                piece) {
    using Packager = aglio::Packager<typename Case::Config>;
    using Type     = typename Case::Type;
    if constexpr(requires(Type v) { Packager::take(wire, v); }) {
        std::size_t takes{};
        {
            auto span = wire;
            while(true) {
                Type       v{};
                auto const r = Packager::take(span, v);
                if(!r) {
                    auto const e = r.error();
                    if(e.kind == aglio::TakeErrorKind::needMore
                       && (e.wanted <= span.size() || Packager::wanted(span) != e.wanted))
                    {
                        std::abort();
                    }
                    if(e.kind == aglio::TakeErrorKind::tooLong
                       && e.wanted <= Packager::maxFrameSize)
                    {
                        std::abort();
                    }
                    break;
                }
                if(*r > span.size() || *r < Packager::frameHeaderSize || *r > Packager::maxFrameSize
                   || Packager::wanted(span) != *r)
                {
                    std::abort();
                }
                Type       u{};
                auto const frame = span.first(*r);
                auto const ur    = Packager::unpack(frame, u);
                if(!ur || ur->consumed != *r) { std::abort(); }
                ++takes;
                span = span.subspan(*r);
            }
        }
        aglio::Inbox<Packager, std::vector<std::byte>> inbox;
        std::size_t                                    inboxTakes{};
        bool                                           stopped{};
        for(std::size_t at = 0; at < wire.size() && !stopped; at += piece) {
            auto const chunk = wire.subspan(at, std::min(piece, wire.size() - at));
            if(inbox.append(chunk) != chunk.size()) { std::abort(); }
            while(true) {
                Type       v{};
                auto const r = inbox.take(v);
                if(r) {
                    ++inboxTakes;
                    continue;
                }
                stopped = r.error().kind != aglio::TakeErrorKind::needMore;
                break;
            }
        }
        if(inboxTakes != takes) { std::abort(); }
    }

    auto const                                     whole = framesWhole<Case>(wire);
    aglio::Inbox<Packager, std::vector<std::byte>> inbox;
    std::vector<std::vector<std::byte>>            got;
    for(std::size_t at = 0; at < wire.size(); at += piece) {
        auto const chunk = wire.subspan(at, std::min(piece, wire.size() - at));
        if(inbox.append(chunk) != chunk.size()) { std::abort(); }
        while(true) {
            Type       v{};
            auto const before = inbox.pending();
            auto const r      = inbox.unpack(v);
            if(!r) {
                if(r.error().consumed > before.size()) { std::abort(); }
                if(r.error().consumed == 0) { break; }
                continue;
            }
            std::vector<std::byte> again;
            static_cast<void>(packLike<Case>(again, v, *r));
            got.push_back(std::move(again));
        }
    }
    if(got != whole) { std::abort(); }
}

// Frames `material` as one to three packages via the real pack(), so size field and CRCs are correct
// by construction. False if the config refuses, e.g. body over Config::maxSize.
template<typename Case>
bool reframe(std::span<std::byte const> material,
             unsigned int               seed,
             std::vector<std::byte>&    out) {
    std::size_t const parts = 1 + ((seed >> 1) % 3);
    std::size_t       offset{};
    for(std::size_t part = 0; part < parts; ++part) {
        auto const remaining = material.size() - offset;
        auto const take      = part + 1 == parts ? remaining : remaining / (parts - part);
        if(!Test::fuzz::packCase<Case>(out,
                                       Test::fuzz::RawBody{material.subspan(offset, take)},
                                       seed >> 3))
        {
            return false;
        }
        offset += take;
    }
    return true;
}

}   // namespace

extern "C" std::size_t LLVMFuzzerMutate(std::uint8_t* data,
                                        std::size_t   size,
                                        std::size_t   maxSize);

extern "C" std::size_t LLVMFuzzerCustomMutator(std::uint8_t* data,
                                               std::size_t   size,
                                               std::size_t   maxSize,
                                               unsigned int  seed);

// A mutated byte invalidates its package's CRC, so plain mutation almost never yields an input the
// packager accepts. This repacks the mutated bytes as bodies behind a valid header.
extern "C" std::size_t LLVMFuzzerCustomMutator(std::uint8_t* data,
                                               std::size_t   size,
                                               std::size_t   maxSize,
                                               unsigned int  seed) {
    std::size_t const mutated = LLVMFuzzerMutate(data, size, maxSize);
    if(mutated < 3) { return mutated; }

    // Half go back untouched: inputs that do not frame cleanly cover resynchronisation, header
    // rejection and truncation.
    if((seed & 1U) != 0U) { return mutated; }

#ifdef __clang__
    #pragma clang diagnostic push
    #pragma clang diagnostic ignored "-Wunsafe-buffer-usage-in-container"
#endif
    std::span<std::uint8_t const> buffer{data, mutated};
#ifdef __clang__
    #pragma clang diagnostic pop
#endif

    auto const selector = static_cast<std::size_t>(buffer[0]) % Test::fuzz::caseCount;

    // Keep the selector and capacity bytes, reframe the wire behind them.
    std::vector<std::byte> out{};
    out.push_back(static_cast<std::byte>(buffer[0]));
    out.push_back(static_cast<std::byte>(buffer[1]));

    bool framed{};
    Test::fuzz::withCase(selector, [&](auto testCase) {
        framed = reframe<decltype(testCase)>(std::as_bytes(buffer.subspan(2)), seed, out);
    });

    // Fall back to the plain mutation if the reframed one does not fit.
    if(!framed || out.size() > maxSize) { return mutated; }

    std::memcpy(data, out.data(), out.size());
    return out.size();
}

extern "C" int LLVMFuzzerTestOneInput(std::uint8_t const* data,
                                      std::size_t         size);

extern "C" int LLVMFuzzerTestOneInput(std::uint8_t const* data,
                                      std::size_t         size) {
    if(size < 3) { return 0; }

#ifdef __clang__
    #pragma clang diagnostic push
    #pragma clang diagnostic ignored "-Wunsafe-buffer-usage-in-container"
#endif
    // A raw pointer and size; the two-parameter span construction is the only way to adopt it.
    std::span<std::byte const> const input{reinterpret_cast<std::byte const*>(data), size};
#ifdef __clang__
    #pragma clang diagnostic pop
#endif

    auto const selector = static_cast<std::size_t>(input[0]) % Test::fuzz::caseCount;
    // Unscaled: the sweep has to run out of room at every byte offset, and scaling skips half of
    // them. Larger bodies are covered by the unbounded round-trip check.
    auto const packLimit = static_cast<std::size_t>(input[1]);
    auto const wire      = input.subspan(2);

    Test::fuzz::withCase(selector, [wire, packLimit](auto testCase) {
        run<decltype(testCase)>(wire, packLimit);
        runStrict<decltype(testCase)>(wire, 1 + packLimit);
    });
    return 0;
}
