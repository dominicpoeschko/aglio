#pragma once

#include "codec.hpp"
#include "serialization_buffers.hpp"
#include "serializer.hpp"

#include <array>
#include <bit>
#include <concepts>
#include <cstddef>
#include <expected>
#include <functional>
#include <optional>
#include <ranges>
#include <span>
#include <type_traits>

namespace aglio {

enum class UnpackErrorKind : std::uint8_t {
    needMoreData,
    parseFailure,
};

/// Why Packager::take took no frame.
enum class TakeErrorKind : std::uint8_t {
    needMore,    ///< the frame is not all there yet: `wanted` says how many bytes it needs in all
    tooLong,     ///< its header announces a frame longer than maxSize
    malformed,   ///< the bytes at the front are no frame of this config, or its body is no T
};

struct TakeError {
    TakeErrorKind kind{TakeErrorKind::needMore};
    /// needMore and tooLong: the bytes the frame needs in all, as far as known (the header's size
    /// until the header is there); malformed: 0.
    std::size_t wanted{};

    constexpr bool operator==(TakeError const&) const = default;
};

namespace Detail {

    template<typename T>
    struct HeaderDataField {
        T headerData{};
    };

    struct NoHeaderDataField {};

    /// Instantiated by Packager::requireAlwaysFits: a failure names both sizes as template
    /// arguments, FrameHolds<maxPackedSize, maxFrameSize>.
    template<std::size_t MaxPackedSize, std::size_t MaxFrameSize>
    struct FrameHolds {
        static_assert(MaxPackedSize <= MaxFrameSize,
                      "a value of this type at its largest packs into a frame longer than the "
                      "Packager's maxSize (template arguments: maxPackedSize, maxFrameSize)");
        static constexpr bool value = true;
    };

    template<typename T>
    struct HasNoWorstCase {
        static_assert(false,
                      "this type has no worst-case wire size (aglio::HasMaxSerializedSize is "
                      "false): it holds a container without a static capacity, or a custom "
                      "TypeSerializer without a maxSerializedSize member");
        static constexpr bool value = false;
    };

    template<typename T>
    constexpr bool isTrivialV
      = std::is_trivially_default_constructible_v<T> && std::is_trivially_copyable_v<T>;

    /// A buffer whose max_size() equals its capacity, known at compile time (a static vector or
    /// an adapter around one). A std::vector never qualifies.
    template<typename B>
    constexpr bool fixedCapacityV = [] {
        using U = std::remove_cvref_t<B>;
        if constexpr(requires { U::fixedCapacity; }) {
            return bool{U::fixedCapacity};
        } else if constexpr(requires {
                                typename std::bool_constant<(U::max_size() == U::capacity())>;
                            })
        {
            return U::max_size() == U::capacity();
        } else {
            return false;
        }
    }();

    /// A buffer the serializer writes as one window from data(), setting its size afterwards.
    template<typename B>
    concept SizedOnce = fixedCapacityV<B> && requires(B& b) {
        { b.data() } -> std::convertible_to<std::byte*>;
        { b.size() } -> std::convertible_to<std::size_t>;
        b.resize(std::size_t{});
        b.max_size();
    };

    /// The free room of a fixed-capacity buffer.
    struct Window {
        std::byte*  first;
        std::size_t count;

        [[nodiscard]] constexpr std::byte* data() const noexcept { return first; }

        [[nodiscard]] constexpr std::size_t size() const noexcept { return count; }
    };

    /// resize_and_overwrite op that keeps every byte.
    struct KeepAll {
        constexpr std::size_t operator()(auto*,
                                         std::size_t n) const noexcept {
            return n;
        }
    };

    /// A fixed-capacity buffer with std::string's resize_and_overwrite(n, op), so growing it
    /// fills nothing. Without it the buffer is resized to max_size() and trimmed after.
    template<typename B>
    concept Overwritable
      = fixedCapacityV<B> && requires(B& b) { b.resize_and_overwrite(std::size_t{}, KeepAll{}); };

    template<typename Serializer, typename UserConfig>
    struct Packager {
    private:
        struct Config : UserConfig {
            struct NoCrc {
                using type = std::uint8_t;
            };

            static constexpr bool useCrc       = requires { typename UserConfig::Crc; };
            static constexpr bool useHeaderCrc = [] {
                if constexpr(requires { UserConfig::useHeaderCrc; }) {
                    return UserConfig::useHeaderCrc && useCrc;
                } else {
                    return useCrc;
                }
            }();
            static constexpr bool usePackageStart = requires { UserConfig::packageStart; };
            using Crc                             = decltype([] {
                if constexpr(useCrc) {
                    return typename UserConfig::Crc{};
                } else {
                    return NoCrc{};
                }
            }());
            static constexpr auto packageStart    = [] {
                if constexpr(requires { UserConfig::packageStart; }) {
                    return UserConfig::packageStart;
                } else {
                    return std::uint8_t{};
                }
            }();
            using Size_t                  = typename UserConfig::Size_t;
            static constexpr auto maxSize = [] {
                if constexpr(requires { UserConfig::maxSize; }) {
                    return UserConfig::maxSize;
                } else {
                    return std::numeric_limits<Size_t>::max();
                }
            }();
            static constexpr bool useHeaderData = requires { typename UserConfig::HeaderData; };
            using HeaderData                    = decltype([] {
                if constexpr(useHeaderData) {
                    return typename UserConfig::HeaderData{};
                } else {
                    return std::uint8_t{};
                }
            }());
        };

        static_assert(!Config::useHeaderData || Config::useHeaderCrc,
                      "HeaderData requires useHeaderCrc to be enabled");

        using PackageStart_t = std::remove_cvref_t<decltype(Config::packageStart)>;
        using Crc_t          = std::remove_cvref_t<typename Config::Crc::type>;
        using Size_t         = std::remove_cvref_t<typename Config::Size_t>;
        using HeaderData_t   = std::remove_cvref_t<typename Config::HeaderData>;

        static constexpr PackageStart_t packageStart{Config::packageStart};
        static constexpr std::byte      firstByte{packageStart & 0xFF};
        static constexpr Size_t         maxSize{Config::maxSize};

        static_assert(isTrivialV<PackageStart_t> || !Config::usePackageStart,
                      "packageStart must be trivial");
        static_assert(!Config::useCrc
                        || aglio::HasFixedSerializedSize<Crc_t,
                                                         Size_t>,
                      "Crc::type must have a fixed serialized size");
        static_assert(!Config::useCrc || std::equality_comparable<Crc_t>,
                      "Crc::type must be equality comparable");
        static_assert(isTrivialV<Size_t>,
                      "Size_t must be trivial");
        static_assert(!Config::useHeaderData
                        || aglio::HasFixedSerializedSize<HeaderData_t,
                                                         Size_t>,
                      "HeaderData must have a fixed serialized size");
        static_assert(std::numeric_limits<Size_t>::max() >= maxSize,
                      "max size needs to fit into Size_t");
        static_assert(std::endian::native == std::endian::little,
                      "needs little endian");

        static constexpr std::size_t packageStartSize{
          Config::usePackageStart ? sizeof(PackageStart_t) : 0};

        static constexpr std::size_t packageSizeSize{sizeof(Size_t)};

        static constexpr std::size_t crcSize{Config::useCrc ? aglio::serializedSizeV<Crc_t, Size_t>
                                                            : 0};

        static constexpr std::size_t headerDataSize{
          Config::useHeaderData ? aglio::serializedSizeV<HeaderData_t, Size_t> : 0};

        static constexpr std::size_t headerSize{packageStartSize + packageSizeSize + headerDataSize
                                                + (Config::useHeaderCrc ? crcSize : 0)};

        static_assert(static_cast<std::size_t>(maxSize) >= headerSize + crcSize,
                      "maxSize caps the whole frame: it has to hold at least the header and CRC");

        template<typename Buffer>
        struct BufferAdapter {
        private:
            Buffer&           buffer;
            std::size_t const startSize;
            std::size_t       finalizedEnd{0};
            bool              finalized{false};

        public:
            static constexpr bool fixedCapacity = fixedCapacityV<Buffer>;

            constexpr explicit BufferAdapter(Buffer& buffer_ AGLIO_LIFETIMEBOUND)
              : buffer{buffer_}
              , startSize{buffer.size()} {}

            BufferAdapter(BufferAdapter const&)            = delete;
            BufferAdapter(BufferAdapter&&)                 = delete;
            BufferAdapter& operator=(BufferAdapter const&) = delete;
            BufferAdapter& operator=(BufferAdapter&&)      = delete;

            [[nodiscard]] constexpr std::size_t size() const { return buffer.size() - startSize; }

            [[nodiscard]] constexpr std::size_t finalizedSize() const {
                return finalizedEnd - startSize;
            }

            constexpr void resize(std::size_t newSize) { buffer.resize(newSize + startSize); }

            template<typename Op>
                requires Overwritable<Buffer>
            constexpr void resize_and_overwrite(std::size_t newSize,
                                                Op&&        op) {
                buffer.resize_and_overwrite(newSize + startSize, [&](auto* first, std::size_t n) {
                    return op(std::next(first,
                                        static_cast<std::make_signed_t<std::size_t>>(startSize)),
                              n - startSize)
                         + startSize;
                });
            }

            /// Grows for bytes the caller will overwrite; unfilled where the buffer allows.
            constexpr void resizeForOverwrite(std::size_t newSize) {
                if constexpr(Overwritable<Buffer>) {
                    resize_and_overwrite(newSize, KeepAll{});
                } else {
                    resize(newSize);
                }
            }

            [[nodiscard]] constexpr std::size_t max_size() const {
                if constexpr(requires { buffer.max_size(); }) {
                    auto const bufferMaxSize = static_cast<std::size_t>(buffer.max_size());
                    auto const adjustedMax
                      = bufferMaxSize > startSize ? bufferMaxSize - startSize : std::size_t{0};
                    return std::min(adjustedMax, static_cast<std::size_t>(maxSize));
                } else {
                    return static_cast<std::size_t>(maxSize);
                }
            }

            constexpr auto& operator[](std::size_t pos) { return buffer[pos]; }

            constexpr void finalize() {
                finalizedEnd = buffer.size();
                finalized    = true;
            }

            constexpr auto data() {
                return std::next(buffer.data(),
                                 static_cast<std::make_signed_t<std::size_t>>(startSize));
            }

            constexpr auto asSpan() { return std::span{std::ranges::subrange(begin(), end())}; }

            constexpr auto begin() {
                return std::next(buffer.begin(),
                                 static_cast<std::make_signed_t<std::size_t>>(startSize));
            }

            constexpr auto end() {
                if(finalized) {
                    return std::next(buffer.begin(),
                                     static_cast<std::make_signed_t<std::size_t>>(finalizedEnd));
                }
                return std::next(begin(), static_cast<std::make_signed_t<std::size_t>>(size()));
            }

            constexpr bool empty() {
                if(finalized) { return finalizedEnd - startSize == 0; }
                return buffer.size() <= startSize;
            }
        };

        template<typename T,
                 std::size_t N>
        static constexpr bool headerWrite(std::span<std::byte> buf,
                                          T const&             v) {
            auto                            sub = buf.first<N>();
            aglio::DynamicSerializationView sebuf{sub};
            return aglio::TypeSerializer<T, Size_t>::serialize(v, sebuf);
        }

        template<typename T,
                 std::size_t N>
        static constexpr bool headerRead(T&                         v,
                                         std::span<std::byte const> buf) {
            auto                              sub = buf.first<N>();
            aglio::DynamicDeserializationView debuf{sub};
            return aglio::TypeSerializer<T, Size_t>::deserialize(v, debuf);
        }

        /// The start marker or the size into the frame at `to`: its bytes, as the serializer
        /// writes a number.
        template<typename T,
                 typename Byte>
        AGLIO_INLINE static constexpr void putHeaderField(Byte*    to,
                                                          T const& v) {
            auto const bytes = std::bit_cast<std::array<std::byte, sizeof(T)>>(v);
            copyFixed<sizeof(T)>(to, bytes.data());
        }

        /// The bytes between two positions of a buffer, for the CRC: as they are in a std::byte
        /// buffer - the only kind that works in constant evaluation -, read as bytes in any other.
        template<typename It>
        static constexpr std::span<std::byte const> bytesBetween(It first,
                                                                 It last) {
            std::span const all{std::ranges::subrange(first, last)};
            if constexpr(std::same_as<std::remove_cv_t<typename decltype(all)::element_type>,
                                      std::byte>)
            {
                return all;
            } else {
                return std::as_bytes(all);
            }
        }

        /// The start marker or the size as it lies in the frame, `offset` bytes in: through bytes
        /// and std::bit_cast, as the serializer reads a number.
        template<typename T,
                 typename Span>
        AGLIO_INLINE static constexpr T headerField(Span const& span,
                                                    std::size_t offset) {
            std::array<std::byte, sizeof(T)> bytes{};
            copyFixed<sizeof(T)>(
              bytes.data(),
              std::next(span.data(), static_cast<std::make_signed_t<std::size_t>>(offset)));
            return std::bit_cast<T>(bytes);
        }

        /// A failed pack leaves the buffer unchanged.
        template<typename T,
                 typename Buffer>
        static constexpr bool packImpl(Buffer&             buffer,
                                       T const&            v,
                                       HeaderData_t const& info) {
            auto const startSize = buffer.size();
            if(packInto(buffer, v, info)) { return true; }
            buffer.resize(startSize);
            return false;
        }

        template<typename T,
                 typename Buffer>
        static constexpr bool packInto(Buffer&             buffer,
                                       T const&            v,
                                       HeaderData_t const& info) {
            BufferAdapter<Buffer> headerBuffer{buffer};
            if(headerBuffer.max_size() < headerSize) { return false; }
            headerBuffer.resizeForOverwrite(headerSize);

            BufferAdapter<decltype(headerBuffer)> bodyBuffer{headerBuffer};
            if(!Serializer::serialize(bodyBuffer, v)) { return false; }
            bodyBuffer.finalize();

            if constexpr(Config::useCrc && Config::useHeaderCrc) {
                BufferAdapter<decltype(bodyBuffer)> crcBuffer{bodyBuffer};
                auto const                          bodyCrc
                  = Config::Crc::calc(bytesBetween(bodyBuffer.begin(), bodyBuffer.end()));

                if(crcBuffer.max_size() < crcSize) { return false; }
                crcBuffer.resizeForOverwrite(crcSize);
                if(!headerWrite<Crc_t, crcSize>(crcBuffer.asSpan(), bodyCrc)) { return false; }
                crcBuffer.finalize();
            }

            Size_t const bodySize
              = static_cast<Config::Size_t>(bodyBuffer.finalizedSize() + crcSize);

            if constexpr(Config::usePackageStart) {
                putHeaderField(headerBuffer.data(), packageStart);
            }

            putHeaderField(std::next(headerBuffer.data(), packageStartSize), bodySize);

            if constexpr(Config::useCrc && !Config::useHeaderCrc) {
                BufferAdapter<decltype(bodyBuffer)> crcBuffer{bodyBuffer};
                auto const                          bodyCrc
                  = Config::Crc::calc(bytesBetween(headerBuffer.begin(), bodyBuffer.end()));

                if(crcBuffer.max_size() < crcSize) { return false; }
                crcBuffer.resizeForOverwrite(crcSize);
                if(!headerWrite<Crc_t, crcSize>(crcBuffer.asSpan(), bodyCrc)) { return false; }
                crcBuffer.finalize();
            }

            if constexpr(Config::useHeaderCrc) {
                if constexpr(Config::useHeaderData) {
                    if(!headerWrite<HeaderData_t, headerDataSize>(
                         headerBuffer.asSpan().subspan(packageStartSize + packageSizeSize),
                         info))
                    {
                        return false;
                    }
                }

                auto const headerCrc = Config::Crc::calc(
                  bytesBetween(headerBuffer.begin(),
                               std::next(headerBuffer.begin(),
                                         packageStartSize + packageSizeSize + headerDataSize)));

                if(!headerWrite<Crc_t, crcSize>(headerBuffer.asSpan().subspan(packageStartSize
                                                                              + packageSizeSize
                                                                              + headerDataSize),
                                                headerCrc))
                {
                    return false;
                }
            }

            return true;
        }

        using HeaderDataBase = std::
          conditional_t<Config::useHeaderData, HeaderDataField<HeaderData_t>, NoHeaderDataField>;

        template<typename Span>
        struct FindResult : HeaderDataBase {
            Span body{};
            bool bodyCrcValid{true};
        };

        template<typename Span>
        static constexpr std::optional<FindResult<Span>> findValidPackage(Span& span) {
            while(true) {
                auto const skip = [&]() {
                    span = span.subspan(1);

                    if constexpr(Config::usePackageStart) {
                        auto const pos = std::find_if(span.begin(), span.end(), [](auto b) {
                            return std::byte{b} == firstByte;
                        });

                        span = span.subspan(
                          static_cast<std::size_t>(std::distance(span.begin(), pos)));
                    }
                };
                if(headerSize + crcSize > span.size()) { return std::nullopt; }

                if constexpr(Config::usePackageStart) {
                    if(headerField<PackageStart_t>(span, 0) != packageStart) {
                        skip();
                        continue;
                    }
                }

                HeaderData_t readData{};

                if constexpr(Config::useHeaderCrc) {
                    Crc_t readHeaderCrc{};
                    if(!headerRead<Crc_t, crcSize>(
                         readHeaderCrc,
                         span.subspan(packageStartSize + packageSizeSize + headerDataSize)))
                    {
                        skip();
                        continue;
                    }

                    auto const calcedHeaderCrc = Config::Crc::calc(
                      bytesBetween(span.begin(),
                                   std::next(span.begin(),
                                             packageStartSize + packageSizeSize + headerDataSize)));

                    if(calcedHeaderCrc != readHeaderCrc) {
                        skip();
                        continue;
                    }

                    if constexpr(Config::useHeaderData) {
                        if(!headerRead<HeaderData_t, headerDataSize>(
                             readData,
                             span.subspan(packageStartSize + packageSizeSize)))
                        {
                            skip();
                            continue;
                        }
                    }
                }

                Size_t const readBodySize = headerField<Size_t>(span, packageStartSize);

                // maxSize caps the whole frame, as pack() writes it
                if(readBodySize > maxSize - headerSize || readBodySize < crcSize) {
                    skip();
                    continue;
                }

                if(headerSize + readBodySize > span.size()) { return std::nullopt; }

                if constexpr(Config::useCrc) {
                    Crc_t readBodyCrc{};
                    if(!headerRead<Crc_t, crcSize>(
                         readBodyCrc,
                         span.subspan((headerSize + readBodySize) - crcSize)))
                    {
                        skip();
                        continue;
                    }

                    auto const calcedBodyCrc = Config::Crc::calc(
                      bytesBetween(std::next(span.begin(), Config::useHeaderCrc ? headerSize : 0),
                                   std::next(span.begin(),
                                             static_cast<std::make_signed_t<std::size_t>>(
                                               (headerSize + readBodySize) - crcSize))));
                    if(calcedBodyCrc != readBodyCrc) {
                        if constexpr(Config::useHeaderData) {
                            auto const body = span.subspan(headerSize, readBodySize - crcSize);
                            span            = span.subspan(headerSize + readBodySize);
                            FindResult<Span> fr;
                            fr.body         = body;
                            fr.bodyCrcValid = false;
                            if constexpr(Config::useHeaderData) { fr.headerData = readData; }
                            return fr;
                        } else {
                            skip();
                            continue;
                        }
                    }
                }

                auto const body = span.subspan(headerSize, readBodySize - crcSize);
                span            = span.subspan(headerSize + readBodySize);
                FindResult<Span> fr;
                fr.body         = body;
                fr.bodyCrcValid = true;
                if constexpr(Config::useHeaderData) { fr.headerData = readData; }
                return fr;
            }
        }

        /// The header at the front, judged without searching. kind needMore with wanted != 0: the
        /// header is not all there; kind needMore with wanted == 0: the header is good and the
        /// frame is `frame` bytes long; malformed or tooLong: refused (wanted: the announced frame
        /// for tooLong, 0 for malformed).
        struct StrictHeader {
            TakeErrorKind kind{TakeErrorKind::needMore};
            std::size_t   wanted{};
            std::size_t   frame{};
        };

        static constexpr StrictHeader strictHeader(std::span<std::byte const> in) {
            if(in.size() < headerSize) { return {TakeErrorKind::needMore, headerSize, 0}; }
            if constexpr(Config::usePackageStart) {
                if(headerField<PackageStart_t>(in, 0) != packageStart) {
                    return {TakeErrorKind::malformed, 0, 0};
                }
            }
            if constexpr(Config::useHeaderCrc) {
                Crc_t readHeaderCrc{};
                if(!headerRead<Crc_t, crcSize>(
                     readHeaderCrc,
                     in.subspan(packageStartSize + packageSizeSize + headerDataSize)))
                {
                    return {TakeErrorKind::malformed, 0, 0};
                }
                if(Config::Crc::calc(in.first(packageStartSize + packageSizeSize + headerDataSize))
                   != readHeaderCrc)
                {
                    return {TakeErrorKind::malformed, 0, 0};
                }
            }
            Size_t const readBodySize = headerField<Size_t>(in, packageStartSize);
            if(readBodySize < crcSize) { return {TakeErrorKind::malformed, 0, 0}; }
            if(readBodySize > maxSize - headerSize) {
                constexpr std::size_t most = std::numeric_limits<std::size_t>::max();
                auto const            body = static_cast<std::size_t>(readBodySize);
                return {TakeErrorKind::tooLong,
                        body > most - headerSize ? most : headerSize + body,
                        0};
            }
            return {TakeErrorKind::needMore,
                    0,
                    headerSize + static_cast<std::size_t>(readBodySize)};
        }

    public:
        struct UnpackSuccess : HeaderDataBase {
            std::size_t consumed;
        };

        /// parseFailure: `consumed` ends behind the frame that failed. needMoreData: `consumed` bytes
        /// lie before the first place a frame can still start - a header waiting for its body, or a
        /// tail too short to judge - and none of them can begin one; a caller may drop them, and one
        /// that keeps them has them searched again on every call.
        struct UnpackError : HeaderDataBase {
            UnpackErrorKind kind{UnpackErrorKind::needMoreData};
            std::size_t     consumed{0};
        };

        using UnpackReturn_t = std::expected<UnpackSuccess, UnpackError>;

        /// The bytes a frame adds around its body: start, size, header data, header CRC and the
        /// body's CRC, as configured.
        static constexpr std::size_t frameOverhead{headerSize + crcSize};

        /// The longest frame: maxSize caps the whole frame - header, body and CRCs - both where
        /// pack() writes and where unpack(), validate() and take() read.
        static constexpr std::size_t maxFrameSize{maxSize};

        /// The bytes before the body: start, size, header data and header CRC, as configured.
        static constexpr std::size_t frameHeaderSize{headerSize};

        /// The frame pack() writes for v: frameOverhead and v's serialized size. 0 where pack()
        /// refuses v whatever the buffer: no serialized form, or a frame longer than maxFrameSize.
        template<typename T>
        static constexpr std::size_t packedSize(T const& v) {
            std::optional<std::size_t> const body = aglio::Detail::countBytes<Size_t>(v);
            if(!body || *body > maxFrameSize - frameOverhead) { return 0; }
            return frameOverhead + *body;
        }

        /// The longest frame pack() writes for any T: its body at maxSerializedSizeV.
        template<typename T>
            requires aglio::HasMaxSerializedSize<T, Size_t>
        static constexpr std::size_t maxPackedSize
          = Detail::saturatingAdd(frameOverhead, aglio::maxSerializedSizeV<T, Size_t>);

        /// Whether every value of T packs into one frame; false for a T without a worst case.
        template<typename T>
        static constexpr bool alwaysFits = [] {
            if constexpr(aglio::HasMaxSerializedSize<T, Size_t>) {
                return maxPackedSize<T> <= maxFrameSize;
            } else {
                return false;
            }
        }();

        /// alwaysFits<T> as a check that says why not: `static_assert(P::template
        /// requireAlwaysFits<T>());` fails naming T and both sizes.
        template<typename T>
        static consteval bool requireAlwaysFits() {
            if constexpr(aglio::HasMaxSerializedSize<T, Size_t>) {
                return Detail::FrameHolds<maxPackedSize<T>, maxFrameSize>::value;
            } else {
                return Detail::HasNoWorstCase<T>::value;
            }
        }

        template<typename T,
                 typename Buffer>
            requires(!Config::useHeaderData)
        static constexpr bool pack(Buffer&  buffer,
                                   T const& v) {
            return packImpl(buffer, v, HeaderData_t{});
        }

        template<typename T,
                 typename Buffer>
            requires(Config::useHeaderData)
        static constexpr bool pack(Buffer&             buffer,
                                   T const&            v,
                                   HeaderData_t const& info) {
            return packImpl(buffer, v, info);
        }

        template<typename T,
                 typename Buffer>
        static constexpr UnpackReturn_t unpack(Buffer& buffer,
                                               T&      v) {
            std::span span{buffer};

            while(true) {
                auto result = findValidPackage(span);
                if(!result) {
                    // the search stopped where a frame can still start
                    UnpackError err;
                    err.consumed = buffer.size() - span.size();
                    return std::unexpected(err);
                }

                auto const consumed = buffer.size() - span.size();

                // find_valid_package only reports a bad body CRC for HeaderData configs; the others
                // resynchronize inside it.
                if constexpr(Config::useHeaderData) {
                    if(!result->bodyCrcValid) {
                        UnpackError err;
                        err.kind       = UnpackErrorKind::parseFailure;
                        err.consumed   = consumed;
                        err.headerData = result->headerData;
                        return std::unexpected(err);
                    }
                }

                auto       body = result->body;
                auto const ec   = Serializer::deserialize(body, v);

                if(ec || ec.location != result->body.size()) {
                    if constexpr(Config::useHeaderData) {
                        UnpackError err;
                        err.kind       = UnpackErrorKind::parseFailure;
                        err.consumed   = consumed;
                        err.headerData = result->headerData;
                        return std::unexpected(err);
                    } else {
                        continue;
                    }
                }

                UnpackSuccess success;
                success.consumed = consumed;
                if constexpr(Config::useHeaderData) { success.headerData = result->headerData; }
                return success;
            }
        }

        /// How many bytes the frame at the front of `in` needs in all: the header's size until the
        /// header is there, then the whole frame. When `in` holds that many, take() decides; a header
        /// take() refuses (malformed, tooLong) gives the header's size, which `in` already holds.
        static constexpr std::size_t wanted(std::span<std::byte const> bytes) {
            auto const header = strictHeader(bytes);
            if(header.kind == TakeErrorKind::needMore && header.wanted != 0) {
                return header.wanted;
            }
            if(header.kind != TakeErrorKind::needMore) { return headerSize; }
            return header.frame;
        }

        /// The frame at the very front of `in`, read into v: the bytes it took (header and body).
        /// Strict, for a reliable byte stream: nothing is searched or skipped. A start marker or
        /// header CRC that does not match, a body CRC that does not, a body that is no T or one with
        /// bytes left over are `malformed`; a header announcing more than maxSize is `tooLong`
        /// before its body arrives; a frame not all there is `needMore`. A BytesView in v points
        /// into `in`.
        template<typename T>
            requires(!Config::useHeaderData)
        static constexpr std::expected<std::size_t,
                                       TakeError>
        take(std::span<std::byte const> bytes,
             T&                         v) {
            auto const header = strictHeader(bytes);
            if(header.kind != TakeErrorKind::needMore) {
                return std::unexpected(TakeError{header.kind, header.wanted});
            }
            if(header.wanted != 0) {
                return std::unexpected(TakeError{header.kind, header.wanted});
            }
            if(bytes.size() < header.frame) {
                return std::unexpected(TakeError{TakeErrorKind::needMore, header.frame});
            }
            std::size_t const body = header.frame - headerSize - crcSize;
            if constexpr(Config::useCrc) {
                Crc_t readBodyCrc{};
                if(!headerRead<Crc_t, crcSize>(readBodyCrc, bytes.subspan(headerSize + body))) {
                    return std::unexpected(TakeError{TakeErrorKind::malformed, 0});
                }
                auto const calced = Config::Crc::calc(
                  bytes.subspan(Config::useHeaderCrc ? headerSize : 0,
                                (Config::useHeaderCrc ? 0 : headerSize) + body));
                if(calced != readBodyCrc) {
                    return std::unexpected(TakeError{TakeErrorKind::malformed, 0});
                }
            }
            auto       bodyBytes = bytes.subspan(headerSize, body);
            auto const ec        = Serializer::deserialize(bodyBytes, v);
            if(ec || ec.location != body) {
                return std::unexpected(TakeError{TakeErrorKind::malformed, 0});
            }
            return header.frame;
        }

        struct ValidateSuccess : HeaderDataBase {
            std::size_t                consumed;
            std::span<std::byte const> body;
        };

        /// `consumed` as in UnpackError.
        struct ValidateError : HeaderDataBase {
            UnpackErrorKind kind{UnpackErrorKind::needMoreData};
            std::size_t     consumed{0};
        };

        using ValidateReturn_t = std::expected<ValidateSuccess, ValidateError>;

        template<typename Buffer>
            requires(Config::useHeaderData)
        static constexpr ValidateReturn_t validate(Buffer& buffer) {
            std::span span{buffer};
            auto      result = findValidPackage(span);
            if(!result) {
                ValidateError err;
                err.consumed = buffer.size() - span.size();
                return std::unexpected(err);
            }

            auto const consumed = buffer.size() - span.size();

            if(!result->bodyCrcValid) {
                ValidateError err;
                err.kind     = UnpackErrorKind::parseFailure;
                err.consumed = consumed;
                if constexpr(Config::useHeaderData) { err.headerData = result->headerData; }
                return std::unexpected(err);
            }

            ValidateSuccess success;
            success.consumed = consumed;
            success.body     = result->body;
            if constexpr(Config::useHeaderData) { success.headerData = result->headerData; }
            return success;
        }
    };

    template<typename SizeT>
    struct Serializer {
        template<typename T,
                 typename Buffer>
        static constexpr bool serialize(Buffer&  buffer,
                                        T const& v) {
            // A fixed-capacity buffer is written as one window over its free room and resized
            // once, instead of growing per field. On failure its size is restored.
            if constexpr(SizedOnce<Buffer>) {
                auto const start = static_cast<std::size_t>(buffer.size());
                auto const room  = static_cast<std::size_t>(buffer.max_size());
                if(room < start) { return false; }
                bool       ok{};
                auto const write = [&](std::byte* first, std::size_t) {
                    Window const window{
                      std::next(first, static_cast<std::make_signed_t<std::size_t>>(start)),
                      room - start};
                    aglio::DynamicSerializationView sebuff{window};
                    ok = aglio::Serializer<SizeT>::serialize(sebuff, v);
                    return start + (ok ? sebuff.size() : std::size_t{});
                };
                if constexpr(Overwritable<Buffer>) {
                    buffer.resize_and_overwrite(room, write);
                } else {
                    buffer.resize(room);
                    buffer.resize(write(buffer.data(), room));
                }
                return ok;
            } else {
                aglio::DynamicSerializationView sebuff{buffer};
                return aglio::Serializer<SizeT>::serialize(sebuff, v);
            }
        }

        struct ParseError final {
            bool        ec{};
            std::size_t location{};

            constexpr operator bool() const { return ec; }
        };

        template<typename T,
                 typename Buffer>
        static constexpr ParseError deserialize(Buffer& buffer,
                                                T&      v) {
            aglio::DynamicDeserializationView debuff{buffer};

            if(!aglio::Serializer<SizeT>::deserialize(debuff, v)) {
                return ParseError{.ec = true, .location = 0};
            }
            return ParseError{.ec = false, .location = debuff.size() - debuff.available()};
        }
    };

}   // namespace Detail

/// A buffer whose room is known from its type (max_size() == capacity(), both static, or a static
/// `fixedCapacity`): a static vector, a SpanBuffer. pack() writes such a buffer in one window.
template<typename B>
concept FixedCapacityBuffer = Detail::fixedCapacityV<B>;

template<typename CrcType>
struct CrcConfig {
    using Crc                                   = CrcType;
    using Size_t                                = std::uint16_t;
    static constexpr std::uint16_t packageStart = 0x55AA;
    static constexpr Size_t        maxSize      = 2048;
};

struct IPConfig {
    using Size_t = std::uint32_t;
};

template<typename Config>
using Packager = Detail::Packager<Detail::Serializer<typename Config::Size_t>, Config>;

}   // namespace aglio
