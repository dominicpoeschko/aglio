#pragma once

#include "serialization_buffers.hpp"
#include "serializer.hpp"

#include <array>
#include <cstddef>
#include <cstdlib>
#include <optional>
#include <span>
#include <type_traits>

// One value as the whole of a buffer: what a datagram, a golden test or a fixed header holds. No
// frame around it - the buffer's end is the value's end.
namespace aglio {

namespace Detail {
    /// A serialization view that only counts.
    struct CountingView {
        std::size_t count{};

        template<std::size_t N>
        constexpr bool insert(std::span<std::byte const,
                                        N> data) {
            count += data.size();
            return true;
        }

        constexpr bool insert(std::span<std::byte const> data) {
            count += data.size();
            return true;
        }
    };

    /// The bytes TypeSerializer<T, SizeT> writes for v, counted by running it; nullopt for a value
    /// it refuses. A type of fixed serialized size takes the same way: it can be refused too (a
    /// duration past its 32-bit count, a std::array longer than SizeT counts).
    template<typename SizeT,
             typename T>
    constexpr std::optional<std::size_t> countBytes(T const& v) {
        CountingView view{};
        if(!TypeSerializer<T, SizeT>::serialize(v, view)) { return std::nullopt; }
        return view.count;
    }

    /// What bytesOf does with a value that has no bytes. Not constexpr on purpose: in constant
    /// evaluation the call is the compile error, and its name the reason.
    [[noreturn]] inline void bytesOfRefusedValue() {
#if defined(__GNUC__) || defined(__clang__)
        __builtin_trap();
#else
        std::abort();
#endif
    }
}   // namespace Detail

/// The bytes TypeSerializer<T, SizeT> writes for v. 0 for a value it refuses (a range longer than
/// SizeT counts, a duration past its 32-bit count); a refused value has no size, and nothing
/// serializes to 0 bytes but an empty struct.
template<typename SizeT,
         typename T>
constexpr std::size_t serializedSize(T const& v) {
    return Detail::countBytes<SizeT>(v).value_or(0);
}

/// `out` (a std::vector, a static vector, a SpanBuffer) holding v and nothing else. False, and
/// `out` empty, when v does not fit or is refused.
template<typename SizeT,
         typename T,
         typename Buffer>
constexpr bool encode(Buffer&  out,
                      T const& v) {
    out.resize(0);
    aglio::DynamicSerializationView view{out};
    if(TypeSerializer<T, SizeT>::serialize(v, view)) {
        out.resize(view.size());
        return true;
    }
    out.resize(0);
    return false;
}

/// v read from all of `in`: false when it does not parse or bytes are left over. A BytesView in v
/// points into `in`.
template<typename SizeT,
         typename T>
constexpr bool decode(std::span<std::byte const> in,
                      T&                         v) {
    aglio::DynamicDeserializationView view{in};
    return TypeSerializer<T, SizeT>::deserialize(v, view) && view.available() == 0;
}

/// The bytes of a value of fixed serialized size, as an array: a magic, a header, a golden test.
/// The value has to be one its serializer writes: a refused one (serializedSize 0) does not compile
/// in constant evaluation and traps at run time - there are no bytes to return for it. encode()
/// says false instead.
template<typename SizeT,
         typename T>
    requires HasFixedSerializedSize<T,
                                    SizeT>
constexpr std::array<std::byte,
                     serializedSizeV<T,
                                     SizeT>>
bytesOf(T const& v) {
    std::array<std::byte, serializedSizeV<T, SizeT>> out{};
    aglio::DynamicSerializationView                  view{out};
    // a SerializedSize that is not what the serializer writes has no bytes to return either
    if(!TypeSerializer<T, SizeT>::serialize(v, view) || view.size() != out.size()) {
        Detail::bytesOfRefusedValue();
    }
    return out;
}

}   // namespace aglio
