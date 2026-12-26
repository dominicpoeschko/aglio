#pragma once

#include "inline.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstring>
#include <limits>
#include <span>
#include <type_traits>
#include <utility>

namespace aglio {
template<typename Buffer>
struct DynamicSerializationView {
private:
    Buffer&     buffer_;
    std::size_t position_{};

public:
    constexpr explicit DynamicSerializationView(Buffer& buffer AGLIO_LIFETIMEBOUND)
      : buffer_{buffer} {}

    [[nodiscard]] constexpr std::size_t size() const { return position_; }

    [[nodiscard]] constexpr std::byte const* data() const { return buffer_.data(); }

    /// A fixed-size field copies with a constant length. Only into a buffer that does not grow;
    /// the others take the insert below.
    template<std::size_t N>
        requires(N != std::dynamic_extent)
    AGLIO_INLINE constexpr bool insert(std::span<std::byte const,
                                                 N> data) {
        if constexpr(N == 0) {
            return true;
        } else if constexpr(!requires { buffer_.resize(1); }) {
            if(N > static_cast<std::size_t>(buffer_.size()) - position_) { return false; }
            Detail::copyFixed<N>(
              std::next(buffer_.data(), static_cast<std::make_signed_t<std::size_t>>(position_)),
              data.data());
            position_ += N;
            return true;
        } else {
            return insert(std::span<std::byte const>{data});
        }
    }

    /// The next n bytes (n > 0) for the caller to write, or nullptr when there is no room - and
    /// only then: bytes that are there have an address, which spares the caller's test of it.
    /// For a std::byte buffer only: the caller writes std::byte, and a buffer of another kind of
    /// byte takes its bytes through insert(), which converts them.
    AGLIO_INLINE constexpr std::byte* claim(std::size_t n)
        requires std::same_as<std::remove_cvref_t<decltype(*std::declval<Buffer&>().data())>,
                              std::byte>
    {
        auto const available = static_cast<std::size_t>(buffer_.size()) - position_;
        if(n > available) {
            if constexpr(requires { buffer_.resize(1); }) {
                auto const newSize = static_cast<std::size_t>(buffer_.size()) + (n - available);
                if constexpr(requires { buffer_.max_size(); }) {
                    if(newSize > static_cast<std::size_t>(buffer_.max_size())) { return nullptr; }
                }
                buffer_.resize(static_cast<decltype(buffer_.size())>(newSize));
            } else {
                return nullptr;
            }
        }
        auto* const at
          = std::next(buffer_.data(), static_cast<std::make_signed_t<std::size_t>>(position_));
        AGLIO_ASSUME(at != nullptr);
        position_ += n;
        return at;
    }

    constexpr bool insert(std::span<std::byte const> data) {
        if(data.size_bytes() == 0) { return true; }
        auto const available
          = [&]() { return static_cast<std::size_t>(buffer_.size()) - position_; };
        if(data.size_bytes() > available()) {
            if constexpr(requires { buffer_.resize(1); }) {
                auto const newSize
                  = static_cast<std::size_t>(buffer_.size()) + (data.size_bytes() - available());
                if constexpr(requires { buffer_.max_size(); }) {
                    if(newSize > static_cast<std::size_t>(buffer_.max_size())) { return false; }
                }
                buffer_.resize(static_cast<decltype(buffer_.size())>(newSize));
            } else {
                return false;
            }
        }
        Detail::copyBytes(
          std::next(buffer_.data(), static_cast<std::make_signed_t<std::size_t>>(position_)),
          data.data(),
          data.size_bytes());
        position_ += data.size_bytes();
        return true;
    }
};

template<typename Buffer>
DynamicSerializationView(Buffer&) -> DynamicSerializationView<Buffer>;

template<typename Buffer>
struct DynamicDeserializationView {
private:
    Buffer&     buffer_;
    std::size_t position_{};

public:
    constexpr explicit DynamicDeserializationView(Buffer& buffer AGLIO_LIFETIMEBOUND)
      : buffer_{buffer} {}

    [[nodiscard]] constexpr std::size_t size() const { return buffer_.size(); }

    constexpr auto data() { return buffer_.data(); }

    constexpr void skip(std::size_t length) { position_ += length; }

    constexpr void unskip(std::size_t length) { position_ -= length; }

    [[nodiscard]] constexpr std::size_t available() const {
        return static_cast<std::size_t>(buffer_.size()) - position_;
    }

    constexpr std::span<std::byte const> span() {
        return std::as_bytes(std::span{
          std::next(buffer_.data(), static_cast<std::make_signed_t<std::size_t>>(position_)),
          available()});
    }

    /// The next n bytes (n > 0) for the caller to read, or nullptr when there are fewer - and only
    /// then.
    AGLIO_INLINE constexpr std::byte const* claim(std::size_t n) {
        if(n > available()) { return nullptr; }
        auto const* const at
          = std::next(buffer_.data(), static_cast<std::make_signed_t<std::size_t>>(position_));
        AGLIO_ASSUME(at != nullptr);
        position_ += n;
        return Detail::bytePointer(at);
    }

    /// The counterpart of the serialization view's fixed-size insert.
    template<std::size_t N>
        requires(N != std::dynamic_extent)
    AGLIO_INLINE constexpr bool extract(std::span<std::byte,
                                                  N> data) {
        if constexpr(N == 0) {
            return true;
        } else {
            if(N > available()) { return false; }
            Detail::copyFixed<N>(
              data.data(),
              std::next(buffer_.data(), static_cast<std::make_signed_t<std::size_t>>(position_)));
            position_ += N;
            return true;
        }
    }

    constexpr bool extract(std::span<std::byte> data) {
        if(data.size_bytes() == 0) { return true; }
        if(data.size_bytes() > available()) { return false; }
        Detail::copyBytes(
          data.data(),
          std::next(buffer_.data(), static_cast<std::make_signed_t<std::size_t>>(position_)),
          data.size_bytes());
        position_ += data.size_bytes();
        return true;
    }
};

template<typename Buffer>
DynamicDeserializationView(Buffer&) -> DynamicDeserializationView<Buffer>;

/// Memory the caller owns as a buffer to pack or encode into: a ring's contiguous reserve, a DMA
/// block. Grows up to the span's end and never past it; size() is what was written.
struct SpanBuffer {
    static constexpr bool fixedCapacity = true;

    std::span<std::byte> room;
    std::size_t          used{};

    constexpr explicit SpanBuffer(std::span<std::byte> memory AGLIO_LIFETIMEBOUND) : room{memory} {}

    [[nodiscard]] constexpr std::byte* data() const { return room.data(); }

    [[nodiscard]] constexpr std::size_t size() const { return used; }

    [[nodiscard]] constexpr std::size_t max_size() const { return room.size(); }

    [[nodiscard]] constexpr bool empty() const { return used == 0; }

    /// Nothing written: the whole span is room again, for the next frame.
    constexpr void clear() { used = 0; }

    /// Refuses to grow past the span (the views check max_size() before): it stays as it was.
    constexpr void resize(std::size_t n) {
        if(n <= room.size()) { used = n; }
    }

    constexpr std::byte& operator[](std::size_t i) const { return room[i]; }

    [[nodiscard]] constexpr auto begin() const { return room.begin(); }

    [[nodiscard]] constexpr auto end() const {
        return std::next(room.begin(), static_cast<std::ptrdiff_t>(used));
    }

    /// What was written.
    [[nodiscard]] constexpr std::span<std::byte> written() const { return room.first(used); }
};

template<typename Stream>
struct StreamSerializationView {
private:
    Stream& stream_;

public:
    constexpr explicit StreamSerializationView(Stream& stream AGLIO_LIFETIMEBOUND)
      : stream_{stream} {}

    /// The bytes read as chars, which any object's bytes may be.
    bool insert(std::span<std::byte const> data) {
        if(data.size_bytes() == 0) { return true; }
        stream_.write(reinterpret_cast<char const*>(data.data()),
                      static_cast<std::make_signed_t<std::size_t>>(data.size_bytes()));
        return !stream_.fail();
    }
};

template<typename Stream>
StreamSerializationView(Stream&) -> StreamSerializationView<Stream>;

template<typename Stream>
struct StreamDeserializationView {
private:
    Stream& stream_;

public:
    constexpr explicit StreamDeserializationView(Stream& stream AGLIO_LIFETIMEBOUND)
      : stream_{stream} {}

    [[nodiscard]] constexpr std::size_t size() const {
        return std::numeric_limits<std::size_t>::max();
    }

    /// Into chars of its own and copied out of them: read() stores chars, and a char stored
    /// straight into what `data` spans would be a write into an object through a view of its
    /// bytes, which leaves undefined what the object then holds.
    bool extract(std::span<std::byte> data) {
        std::array<char, 256> chunk{};
        while(!data.empty()) {
            std::size_t const n = std::min(data.size(), chunk.size());
            stream_.read(chunk.data(), static_cast<std::make_signed_t<std::size_t>>(n));
            if(stream_.fail()) { return false; }
            Detail::copyBytes(data.data(), chunk.data(), n);
            data = data.subspan(n);
        }
        return true;
    }
};

template<typename Stream>
StreamDeserializationView(Stream&) -> StreamDeserializationView<Stream>;

}   // namespace aglio
