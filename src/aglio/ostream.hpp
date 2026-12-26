#pragma once
#include "inline.hpp"
#include "type_descriptor.hpp"

#include <iostream>
#include <ranges>
#include <string_view>

// Supplies the enum operator<< iostreams lacks. Macro-gated, not __has_include: a missing header has
// to fail loudly. enchantum keeps the operator in a namespace, and the using-declaration has to
// precede the templates below so their unqualified `os << value` finds it.
#ifdef AGLIO_USE_ENCHANTUM
    #include <enchantum/iostream.hpp>

// the global operator<< templates below find it unqualified
using enchantum::iostream_operators::operator<<;
#endif

#ifdef AGLIO_OSTREAM_DEFINE_STD
    #include <array>
    #include <expected>
    #include <map>
    #include <optional>
    #include <set>
    #include <tuple>
    #include <utility>
    #include <variant>
    #include <vector>

// Forward declarations for std library types
template<typename Stream,
         typename T1,
         typename T2>
Stream& operator<<(Stream& os           AGLIO_LIFETIMEBOUND,
                   std::pair<T1,
                             T2> const& p);

template<typename Stream,
         typename... Ts>
Stream& operator<<(Stream& os               AGLIO_LIFETIMEBOUND,
                   std::tuple<Ts...> const& t);

template<typename Stream,
         typename T>
Stream& operator<<(Stream& os              AGLIO_LIFETIMEBOUND,
                   std::optional<T> const& opt);

template<typename Stream,
         typename T,
         typename E>
Stream& operator<<(Stream& os              AGLIO_LIFETIMEBOUND,
                   std::expected<T,
                                 E> const& v);

template<typename Stream,
         typename... Ts>
Stream& operator<<(Stream& os                 AGLIO_LIFETIMEBOUND,
                   std::variant<Ts...> const& v);

template<typename Stream,
         typename T,
         typename... Args>
Stream& operator<<(Stream& os                  AGLIO_LIFETIMEBOUND,
                   std::vector<T,
                               Args...> const& v);

template<typename Stream,
         typename T,
         std::size_t N>
Stream& operator<<(Stream& os           AGLIO_LIFETIMEBOUND,
                   std::array<T,
                              N> const& a);

template<typename Stream,
         typename T,
         typename... Args>
Stream& operator<<(Stream& os               AGLIO_LIFETIMEBOUND,
                   std::set<T,
                            Args...> const& s);

template<typename Stream,
         typename K,
         typename V,
         typename... Args>
Stream& operator<<(Stream& os               AGLIO_LIFETIMEBOUND,
                   std::map<K,
                            V,
                            Args...> const& m);

#endif

namespace aglio::Detail {

// Helper to print a single key-value pair.
template<typename Stream,
         typename T>
void printMember(Stream&          os,
                 std::string_view name,
                 T const&         value);

// Helper to iterate over the members of a Described type.
template<typename Stream,
         aglio::FormatsAsStruct T,
         std::size_t... Is>
void printMembers(Stream&  os,
                  T const& v,
                  std::index_sequence<Is...>);
}   // namespace aglio::Detail

template<typename Stream,
         aglio::FormatsAsStruct T>
Stream& operator<<(Stream& os AGLIO_LIFETIMEBOUND,
                   T const&   v) {
    os << '{';
    aglio::Detail::printMembers(os, v, std::make_index_sequence<glz::reflect<T>::size>{});
    os << '}';
    return os;
}

namespace aglio::Detail {

// Helper to print a single key-value pair.
template<typename Stream,
         typename T>
void printMember(Stream&          os,
                 std::string_view name,
                 T const&         value) {
    os << name;
    os << ": ";
    if constexpr(requires { os << value; }) {
        os << value;
    } else if constexpr(std::ranges::range<T>) {
        os << '{';
        bool first = true;
        for(auto const& elem : value) {
            if(!first) { os << ", "; }
            first = false;
            if constexpr(requires { os << elem; }) {
                os << elem;
            } else {
                operator<<(os, elem);
            }
        }
        os << '}';
    } else {
        operator<<(os, value);
    }
}

// Helper to iterate over the members of a Described type.
template<typename Stream,
         aglio::FormatsAsStruct T,
         std::size_t... Is>
void printMembers(Stream&  os,
                  T const& v,
                  std::index_sequence<Is...>) {
    auto                        tie           = glz::to_tie(v);
    bool                        first         = true;
    [[maybe_unused]] auto const processMember = [&](auto i) {
        constexpr std::size_t idx = decltype(i)::value;
        if(!first) { os << ", "; }
        first = false;
        printMember(os, glz::reflect<T>::keys[idx], glz::get<idx>(tie));
    };
    (processMember(std::integral_constant<std::size_t, Is>{}), ...);
}
}   // namespace aglio::Detail

#ifdef AGLIO_OSTREAM_DEFINE_STD
namespace aglio::ostream::Detail {
template<typename T>
concept IsStdString = std::is_same_v<std::decay_t<T>, std::string>;

template<typename T>
concept IsStdStringView = std::is_same_v<std::decay_t<T>, std::string_view>;

template<typename T>
concept IsCharPtr
  = std::is_same_v<std::decay_t<T>, char const*> || std::is_same_v<std::decay_t<T>, char*>;

template<typename T>
concept StringLike = IsStdString<T> || IsStdStringView<T> || IsCharPtr<T>;

template<typename Stream,
         typename T>
Stream& printValue(Stream& os AGLIO_LIFETIMEBOUND,
                   T const&   value) {
    if constexpr(StringLike<T>) {
        os << "\"";
        os << value;
        os << "\"";
        return os;
    } else {
        os << value;
        return os;
    }
}
}   // namespace aglio::ostream::Detail

namespace aglio::ostream::Detail {
template<typename Stream,
         typename Tuple,
         std::size_t... Is>
Stream& printTuple(Stream& os   AGLIO_LIFETIMEBOUND,
                   Tuple const& t,
                   std::index_sequence<Is...>) {
    os << '(';
    bool       first        = true;
    auto const printElement = [&](auto i) {
        if(!first) { os << ", "; }
        first = false;
        aglio::ostream::Detail::printValue(os, std::get<decltype(i)::value>(t));
    };
    (printElement(std::integral_constant<std::size_t, Is>{}), ...);
    os << ')';
    return os;
}

// Helper for range-based containers
template<typename Stream,
         typename Range>
Stream& printRange(Stream& os   AGLIO_LIFETIMEBOUND,
                   Range const& r) {
    os << '[';
    bool first = true;
    for(auto const& elem : r) {
        if(!first) { os << ", "; }
        first = false;
        aglio::ostream::Detail::printValue(os, elem);
    }
    os << ']';
    return os;
}
}   // namespace aglio::ostream::Detail
#endif

#ifdef AGLIO_OSTREAM_DEFINE_STD

// std::pair
template<typename Stream,
         typename T1,
         typename T2>
Stream& operator<<(Stream& os           AGLIO_LIFETIMEBOUND,
                   std::pair<T1,
                             T2> const& p) {
    aglio::ostream::Detail::printTuple(os, p, std::make_index_sequence<2>{});
    return os;
}

// std::tuple
template<typename Stream,
         typename... Ts>
Stream& operator<<(Stream& os               AGLIO_LIFETIMEBOUND,
                   std::tuple<Ts...> const& t) {
    aglio::ostream::Detail::printTuple(os, t, std::make_index_sequence<sizeof...(Ts)>{});
    return os;
}

// std::optional
template<typename Stream,
         typename T>
Stream& operator<<(Stream& os              AGLIO_LIFETIMEBOUND,
                   std::optional<T> const& opt) {
    if(opt.has_value()) {
        os << "optional(";
        aglio::ostream::Detail::printValue(os, *opt);
        os << ")";
    } else {
        os << "none";
    }
    return os;
}

// std::expected
template<typename Stream,
         typename T,
         typename E>
Stream& operator<<(Stream& os              AGLIO_LIFETIMEBOUND,
                   std::expected<T,
                                 E> const& v) {
    if(v.has_value()) {
        os << "expected(";
        if constexpr(!std::is_void_v<T>) { aglio::ostream::Detail::printValue(os, *v); }
        os << ")";
    } else {
        os << "unexpected(";
        aglio::ostream::Detail::printValue(os, v.error());
        os << ")";
    }
    return os;
}

// std::variant
template<typename Stream,
         typename... Ts>
Stream& operator<<(Stream& os                 AGLIO_LIFETIMEBOUND,
                   std::variant<Ts...> const& v) {
    os << "variant(";
    std::visit([&](auto const& value) { aglio::ostream::Detail::printValue(os, value); }, v);
    os << ")";
    return os;
}

// std::vector
template<typename Stream,
         typename T,
         typename... Args>
Stream& operator<<(Stream& os                  AGLIO_LIFETIMEBOUND,
                   std::vector<T,
                               Args...> const& v) {
    aglio::ostream::Detail::printRange(os, v);
    return os;
}

// std::array
template<typename Stream,
         typename T,
         std::size_t N>
Stream& operator<<(Stream& os           AGLIO_LIFETIMEBOUND,
                   std::array<T,
                              N> const& a) {
    aglio::ostream::Detail::printRange(os, a);
    return os;
}

// std::set
template<typename Stream,
         typename T,
         typename... Args>
Stream& operator<<(Stream& os               AGLIO_LIFETIMEBOUND,
                   std::set<T,
                            Args...> const& s) {
    os << '{';
    bool first = true;
    for(auto const& value : s) {
        if(!first) { os << ", "; }
        first = false;
        aglio::ostream::Detail::printValue(os, value);
    }
    os << '}';
    return os;
}

// std::map
template<typename Stream,
         typename K,
         typename V,
         typename... Args>
Stream& operator<<(Stream& os               AGLIO_LIFETIMEBOUND,
                   std::map<K,
                            V,
                            Args...> const& m) {
    os << '{';
    bool first = true;
    for(auto const& [key, value] : m) {
        if(!first) { os << ", "; }
        first = false;
        aglio::ostream::Detail::printValue(os, key);
        os << ": ";
        aglio::ostream::Detail::printValue(os, value);
    }
    os << '}';
    return os;
}

#endif   // AGLIO_OSTREAM_DEFINE_STD
