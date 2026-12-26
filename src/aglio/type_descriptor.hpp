#pragma once

#include <glaze/core/reflect.hpp>
#include <glaze/reflection/get_name.hpp>
#include <glaze/reflection/to_tuple.hpp>

namespace aglio {

// A type aglio describes field by field: one glaze reflects, and not a number, an enum or a range
template<typename T>
concept Described = glz::has_reflect<T> && !std::is_integral_v<T> && !std::is_floating_point_v<T>
                 && !std::is_enum_v<T> && !std::ranges::range<T>;

/// Whether aglio's formatters (fmt, std::format, ostream, remote_fmt) print T as a struct, field by
/// field: every Described type unless its owner says otherwise -
/// `template<> inline constexpr bool aglio::formatAsStruct<Flags> = false;` - for a type with a
/// formatter of its own. The serializer is not affected.
template<typename T>
inline constexpr bool formatAsStruct = Described<T>;

/// The same as a concept, for the formatters' constraints.
template<typename T>
concept FormatsAsStruct = Described<T> && formatAsStruct<T>;

}   // namespace aglio
