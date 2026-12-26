#pragma once

#include "type_descriptor.hpp"

#include <format>
#include <glaze/util/for_each.hpp>
#include <string>
#include <type_traits>

// Supplies the enum formatter std::format lacks. Macro-gated, not __has_include: a missing header
// has to fail loudly rather than silently drop enum support.
#ifdef AGLIO_USE_ENCHANTUM
    #include <enchantum/std_format.hpp>
#endif

#ifdef AGLIO_FORMAT_DEFINE_STD
    #include <array>
    #include <expected>
    #include <map>
    #include <optional>
    #include <ranges>
    #include <set>
    #include <tuple>
    #include <utility>
    #include <variant>
    #include <vector>

// A test-only opt-in: the std::optional, std::expected and std::variant formatters below name no
// program-defined type ([namespace.std]); accepted for tests that print those.
// NOLINTBEGIN(bugprone-std-namespace-modification) // test-only opt-in, see above
template<aglio::FormatsAsStruct T>
struct std::formatter<T>;

namespace aglio::format::Detail {
template<typename T>
concept IsStdString = std::is_same_v<std::decay_t<T>, std::string>;

template<typename T>
concept IsStdStringView = std::is_same_v<std::decay_t<T>, std::string_view>;

template<typename T>
concept IsCharPtr
  = std::is_same_v<std::decay_t<T>, char const*> || std::is_same_v<std::decay_t<T>, char*>;

template<typename T>
concept StringLike = IsStdString<T> || IsStdStringView<T> || IsCharPtr<T>;

template<typename OutputIt,
         typename T>
auto printValue(OutputIt out,
                T const& value) {
    if constexpr(StringLike<T>) {
        return std::format_to(out, "\"{}\"", value);
    } else {
        return std::format_to(out, "{}", value);
    }
}
}   // namespace aglio::format::Detail

// std::optional
template<typename T>
struct std::formatter<std::optional<T>> {
    template<typename ParseContext>
    constexpr auto parse(ParseContext& ctx) const {
        return ctx.begin();
    }

    template<typename FormatContext>
    auto format(std::optional<T> const& opt,
                FormatContext&          ctx) const {
        if(opt.has_value()) {
            auto out = std::format_to(ctx.out(), "optional(");
            out      = aglio::format::Detail::printValue(out, *opt);
            return std::format_to(out, ")");
        }
        return std::format_to(ctx.out(), "none");
    }
};

// std::expected
template<typename T, typename E>
struct std::formatter<std::expected<T, E>> {
    template<typename ParseContext>
    constexpr auto parse(ParseContext& ctx) const {
        return ctx.begin();
    }

    template<typename FormatContext>
    auto format(std::expected<T,
                              E> const& v,
                FormatContext&          ctx) const {
        if(v.has_value()) {
            auto out = std::format_to(ctx.out(), "expected(");
            if constexpr(!std::is_void_v<T>) { out = aglio::format::Detail::printValue(out, *v); }
            return std::format_to(out, ")");
        }
        auto out = std::format_to(ctx.out(), "unexpected(");
        out      = aglio::format::Detail::printValue(out, v.error());
        return std::format_to(out, ")");
    }
};

// std::variant
template<typename... Ts>
struct std::formatter<std::variant<Ts...>> {
    template<typename ParseContext>
    constexpr auto parse(ParseContext& ctx) {
        return ctx.begin();
    }

    template<typename FormatContext>
    auto format(std::variant<Ts...> const& v,
                FormatContext&             ctx) const {
        auto out = std::format_to(ctx.out(), "variant(");
        std::visit(
          [&out](auto const& value) { out = aglio::format::Detail::printValue(out, value); },
          v);
        return std::format_to(out, ")");
    }
};

// NOLINTEND(bugprone-std-namespace-modification)

#endif

template<aglio::FormatsAsStruct T>
// NOLINTNEXTLINE(bugprone-std-namespace-modification) // a Described type is program-defined ([namespace.std])
struct std::formatter<T> {
    template<typename ParseContext>
    constexpr auto parse(ParseContext& ctx) const {
        return ctx.begin();
    }

    template<typename FormatContext>
    auto format(T const&       v,
                FormatContext& ctx) const {
        auto out   = ctx.out();
        out        = std::format_to(out, "{{");
        bool first = true;

        constexpr auto n = glz::reflect<T>::size;
        glz::for_each<n>([&]<auto I>() {
            if(!first) { out = std::format_to(out, ", "); }
            first = false;
            out   = std::format_to(out,
                                   "{}: {}",
                                   glz::reflect<T>::keys[I],
                                   glz::get<I>(glz::to_tie(v)));
        });

        return std::format_to(out, "}}");
    }
};
