#pragma once

#include "serializer.hpp"
#include "type_descriptor.hpp"

#include <array>
#include <chrono>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <ranges>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <utility>
#include <variant>

// A hash of what a set of types looks like on the wire. Two ends that agree on it read each other's
// bytes; two that differ - another field, another width, another aglio encoding rule - do not, and
// can say so before the first message instead of misreading it.
//
// What it covers: aglio's encoding rules (wireFormat), the count type, and per type its shape -
// integer width and signedness, a character type's width (not its signedness: plain char's is the
// target's), floating point width, bool, an enum's underlying type, a duration's
// wire count and period, an mp-units quantity's number type, optional, expected, variant (each
// alternative, in order), tuples, ranges (their element; a map its key and value; a range whose type
// fixes its count - a std::array, a C array, a static-extent std::span - that count too, which its
// reader insists on; a subrange's count is the object's), described
// structs (member count, each member's name and shape), a Constant's bytes, a BytesView as the range
// of std::byte it is on the wire, and a custom serializer's shapeTag.
//
// What it leaves out on purpose: type names (the compilers spell them differently, and a firmware's
// static vector and a host's std::vector are the same on the wire) and capacities (the same reason:
// a BytesView<32> and a std::vector<std::byte> hash equal, as their bytes are the same).
// And what the wire does not show: enumerator names and values, units, the meaning of a field. A
// protocol that cares mixes a hash of its definition text in beside it.
namespace aglio {

/// Bumped by every change of an encoding rule anywhere in aglio (a count type, the variant index, a
/// duration's wire count, ...), so that two ends built against different rules differ in shapeHash.
inline constexpr std::uint32_t wireFormat{1};

namespace Detail {

    /// FNV-1a, 64 bit, fed in little-endian order: the same on every compiler and host.
    struct ShapeHasher {
        std::uint64_t h{0xcbf29ce484222325ULL};

        constexpr void byte(std::uint8_t b) {
            h ^= b;
            h *= 0x100000001b3ULL;
        }

        constexpr void number(std::uint64_t v) {
            for(int i = 0; i < 8; ++i) {
                byte(static_cast<std::uint8_t>(v & 0xFFU));
                v >>= 8U;
            }
        }

        constexpr void text(std::string_view s) {
            number(s.size());
            for(char const c : s) { byte(static_cast<std::uint8_t>(c)); }
        }
    };

    /// What starts each node, so that two kinds of node never feed the same bytes.
    enum class ShapeTag : std::uint8_t {
        boolean     = 1,
        integer     = 2,
        floating    = 3,
        enumeration = 4,
        optional    = 5,
        expected    = 6,
        variant     = 7,
        duration    = 8,
        quantity    = 9,
        tuple       = 10,
        range       = 11,
        map         = 12,
        described   = 13,
        constant    = 14,
        // 15: free (a BytesView is a range of std::byte)
        custom    = 16,
        character = 17,
        fixedRange = 18,   ///< a range whose type fixes its count (Detail::fixedCount): the count is part of it
    };

    /// The character types: plain char's (and wchar_t's) signedness is the target's choice - signed on x86-64,
    /// unsigned on ARM - and a character's bytes are the same either way, so it is no part of the shape.
    template<typename T>
    inline constexpr bool isCharacterV
      = std::same_as<T, char> || std::same_as<T, wchar_t> || std::same_as<T, char8_t>
     || std::same_as<T, char16_t> || std::same_as<T, char32_t>;

    template<typename T>
    inline constexpr bool isConstantV = false;
    template<FixedString S>
    inline constexpr bool isConstantV<Constant<S>> = true;

    template<typename T>
    inline constexpr bool isBytesViewV = false;
    template<std::size_t M>
    inline constexpr bool isBytesViewV<BytesView<M>> = true;

    template<typename T>
    struct ShapeUnknown {
        static_assert(
          false,
          "aglio::shapeHash: no shape for this type - a TypeSerializer of your own states shapeTag "
          "(`static constexpr std::uint64_t shapeTag`) for a wire form of its own, or "
          "`static constexpr bool genericShape = true` where it writes the bytes aglio's rules "
          "give "
          "the type's shape");
        static constexpr bool value = false;
    };

    template<typename T>
    struct ShapeNotGeneric {
        static_assert(false,
                      "aglio::shapeHash: genericShape = true, but aglio has no shape of its own "
                      "for this type (no "
                      "number, enum, range, tuple, optional, expected, variant, duration or "
                      "described struct) - "
                      "state shapeTag (`static constexpr std::uint64_t shapeTag`) in its "
                      "TypeSerializer instead");
        static constexpr bool value = false;
    };

    template<typename T, typename SizeT>
    concept HasShapeTag = requires {
        { TypeSerializer<T, SizeT>::shapeTag } -> std::convertible_to<std::uint64_t>;
    };

    template<typename T,
             typename SizeT>
    constexpr void shapeOf(ShapeHasher& hs);

    template<typename T,
             typename SizeT>
    constexpr void describedShape(ShapeHasher& hs) {
        using TieType           = decltype(glz::to_tie(std::declval<T&>()));
        constexpr std::size_t n = glz::reflect<T>::size;
        hs.byte(static_cast<std::uint8_t>(ShapeTag::described));
        hs.number(n);
        [&]<std::size_t... Is>(std::index_sequence<Is...>) {
            using std::get;
            ((hs.text(glz::reflect<T>::keys[Is]),
              shapeOf<std::remove_cvref_t<decltype(get<Is>(std::declval<TieType>()))>, SizeT>(hs)),
             ...);
        }(std::make_index_sequence<n>{});
    }

    template<typename T,
             typename SizeT>
    constexpr void shapeOf(ShapeHasher& hs) {
        if constexpr(HasShapeTag<T, SizeT>) {
            hs.byte(static_cast<std::uint8_t>(ShapeTag::custom));
            hs.number(TypeSerializer<T, SizeT>::shapeTag);
        } else if constexpr(!HasGenericShape<T, SizeT>) {
            // a serializer of one's own that says nothing, or no serializer at all
            static_cast<void>(ShapeUnknown<T>::value);
        } else if constexpr(std::same_as<T, bool>) {
            hs.byte(static_cast<std::uint8_t>(ShapeTag::boolean));
        } else if constexpr(isCharacterV<T>) {
            hs.byte(static_cast<std::uint8_t>(ShapeTag::character));
            hs.number(sizeof(T));
        } else if constexpr(std::is_integral_v<T>) {
            hs.byte(static_cast<std::uint8_t>(ShapeTag::integer));
            hs.number(sizeof(T));
            hs.byte(std::is_signed_v<T> ? 1 : 0);
        } else if constexpr(std::is_floating_point_v<T>) {
            hs.byte(static_cast<std::uint8_t>(ShapeTag::floating));
            hs.number(sizeof(T));
        } else if constexpr(std::is_enum_v<T>) {
            hs.byte(static_cast<std::uint8_t>(ShapeTag::enumeration));
            shapeOf<std::underlying_type_t<T>, SizeT>(hs);
        } else if constexpr(isConstantV<T>) {
            hs.byte(static_cast<std::uint8_t>(ShapeTag::constant));
            hs.number(T::size);
            for(auto const b : T::bytes) { hs.byte(static_cast<std::uint8_t>(b)); }
        } else if constexpr(isBytesViewV<T>) {
            // a count and bytes, as any range of std::byte: its most is a capacity
            hs.byte(static_cast<std::uint8_t>(ShapeTag::range));
            shapeOf<std::byte, SizeT>(hs);
        } else if constexpr(isOptionalV<T>) {
            hs.byte(static_cast<std::uint8_t>(ShapeTag::optional));
            shapeOf<typename T::value_type, SizeT>(hs);
        } else if constexpr(isExpectedV<T>) {
            hs.byte(static_cast<std::uint8_t>(ShapeTag::expected));
            if constexpr(std::is_void_v<typename T::value_type>) {
                hs.byte(0);
            } else {
                hs.byte(1);
                shapeOf<typename T::value_type, SizeT>(hs);
            }
            shapeOf<typename T::error_type, SizeT>(hs);
        } else if constexpr(isVariantV<T>) {
            hs.byte(static_cast<std::uint8_t>(ShapeTag::variant));
            hs.number(std::variant_size_v<T>);
            [&]<std::size_t... Is>(std::index_sequence<Is...>) {
                (shapeOf<std::variant_alternative_t<Is, T>, SizeT>(hs), ...);
            }(std::make_index_sequence<std::variant_size_v<T>>{});
        } else if constexpr(isDurationV<T>) {
            hs.byte(static_cast<std::uint8_t>(ShapeTag::duration));
            shapeOf<DurationWireRep<typename T::rep, typename T::period>, SizeT>(hs);
            hs.number(static_cast<std::uint64_t>(T::period::num));
            hs.number(static_cast<std::uint64_t>(T::period::den));
        } else if constexpr(isQuantityV<T>) {
            hs.byte(static_cast<std::uint8_t>(ShapeTag::quantity));
            shapeOf<typename T::rep, SizeT>(hs);
        } else if constexpr(IsTupleLikeButNotRange<T>) {
            hs.byte(static_cast<std::uint8_t>(ShapeTag::tuple));
            hs.number(std::tuple_size_v<T>);
            [&]<std::size_t... Is>(std::index_sequence<Is...>) {
                (shapeOf<std::remove_cvref_t<std::tuple_element_t<Is, T>>, SizeT>(hs), ...);
            }(std::make_index_sequence<std::tuple_size_v<T>>{});
        } else if constexpr(IsMap<T>) {
            hs.byte(static_cast<std::uint8_t>(ShapeTag::map));
            using Pair = typename AssociativeContainerValueType<T>::type;
            shapeOf<typename Pair::first_type, SizeT>(hs);
            shapeOf<typename Pair::second_type, SizeT>(hs);
        } else if constexpr(FixedCountRange<T>) {
            // a std::array, a C array, a static-extent span: a count and elements, and its reader
            // takes only the count its type fixes
            hs.byte(static_cast<std::uint8_t>(ShapeTag::fixedRange));
            hs.number(fixedCount<T>());
            shapeOf<typename RangeElement<T>::type, SizeT>(hs);
        } else if constexpr(std::ranges::range<T>) {
            // a set, a vector, a string: a count and elements, whatever holds them
            hs.byte(static_cast<std::uint8_t>(ShapeTag::range));
            shapeOf<typename RangeElement<T>::type, SizeT>(hs);
        } else if constexpr(Described<T>) {
            describedShape<T, SizeT>(hs);
        } else {
            // genericShape = true on a type aglio itself has no shape for
            static_cast<void>(ShapeNotGeneric<T>::value);
        }
    }

    template<typename SizeT,
             typename... Ts>
    consteval std::uint64_t shapeHash() {
        ShapeHasher hs{};
        hs.number(wireFormat);
        hs.number(sizeof(SizeT));
        hs.number(sizeof...(Ts));
        (shapeOf<std::remove_cvref_t<Ts>, SizeT>(hs), ...);
        return hs.h;
    }

}   // namespace Detail

/// The wire shape of Ts, serialized with count type SizeT: equal where two ends read each other.
template<typename SizeT, typename... Ts>
inline constexpr std::uint64_t shapeHashV = Detail::shapeHash<SizeT, Ts...>();

}   // namespace aglio
