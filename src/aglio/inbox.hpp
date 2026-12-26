#pragma once

#include "packager.hpp"

#include <algorithm>
#include <cstddef>
#include <expected>
#include <limits>
#include <span>
#include <type_traits>

// The receive side of a byte stream, written once: bytes come in at the back (append, or straight
// into writable() and commit()), frames go out at the front (take or unpack), and what a frame used
// is dropped when the caller asks for the next one - so a BytesView the last frame handed out stays
// valid until then. No I/O, no heap of its own: Storage is the caller's contiguous byte container
// (a std::vector grows as needed; a static vector holds what fits and says so).
namespace aglio {

template<typename Packager, typename Storage>
class Inbox {
public:
    constexpr Inbox() = default;

    /// Bytes for the next frames, as many as fit: the count taken (all of them where Storage grows).
    constexpr std::size_t append(std::span<std::byte const> bytes) {
        dropUncommitted();
        prepareRoom(bytes.size());
        std::size_t const at   = end_;
        std::size_t const room = roomAfter(at);
        std::size_t const n    = std::min(room, bytes.size());
        storage_.resize(at + n);
        end_ = at + n;
        std::ranges::copy(bytes.first(n),
                          std::next(storage_.begin(), static_cast<std::ptrdiff_t>(at)));
        return n;
    }

    /// Room for up to `most` bytes at the back, to read into directly; commit() says how many came.
    /// Until then none of it is there: pending(), take() and unpack() do not see it and leave it as
    /// it is, and the next writable(), append() or clear() takes it back - a read that failed needs
    /// no commit(0). Empty when Storage is full.
    constexpr std::span<std::byte> writable(std::size_t most) {
        dropUncommitted();
        prepareRoom(most);
        std::size_t const n = std::min(roomAfter(end_), most);
        storage_.resize(end_ + n);
        return std::span<std::byte>{storage_}.subspan(end_, n);
    }

    /// `n` of the bytes writable() handed out arrived; the rest are not there.
    constexpr void commit(std::size_t n) {
        end_ += std::min(n, storage_.size() - end_);
        dropUncommitted();
    }

    /// The bytes no frame used yet (the last frame taken among them until the next take or unpack).
    [[nodiscard]] constexpr std::span<std::byte const> pending() const {
        return std::span<std::byte const>{storage_}.subspan(begin_, end_ - begin_);
    }

    /// The frame at the front, strictly (Packager::take): the bytes it took. First drops the frame
    /// the call before took. needMore with nothing to come - Storage full - is tooLong: the frame
    /// cannot fit. Nothing else is dropped on an error: the caller decides (a reliable stream closes).
    template<typename T>
    constexpr std::expected<std::size_t,
                            TakeError>
    take(T& v) {
        dropUsed();
        auto const bytes = pending();
        auto const r     = Packager::take(bytes, v);
        if(r) {
            used_ = *r;
        } else if(r.error().kind == TakeErrorKind::needMore && r.error().wanted > capacity()) {
            return std::unexpected(TakeError{TakeErrorKind::tooLong, r.error().wanted});
        }
        return r;
    }

    /// The next frame, searching past what is no frame (Packager::unpack): the bytes ruled out are
    /// dropped at once, the frame itself on the next call. Storage must hold maxFrameSize: unpack
    /// has no tooLong, so a smaller one would wait forever for a frame it cannot hold (take, which
    /// says tooLong, works with any). Checked at compile time where max_size() is a constant - a
    /// static one, or a constexpr member of a Storage that constant evaluation can make (a static
    /// vector); a Storage whose max_size() is known only at run time is not checked.
    template<typename T>
    constexpr typename Packager::UnpackReturn_t unpack(T& v) {
        if constexpr(requires {
                         typename std::integral_constant<std::size_t, Storage::max_size()>;
                     })
        {
            static_assert(
              Storage::max_size() >= Packager::maxFrameSize,
              "aglio::Inbox::unpack: Storage holds fewer bytes than Packager::maxFrameSize - "
              "a frame announced longer than it would be waited for forever");
        } else if constexpr(requires {
                                typename std::integral_constant<std::size_t, Storage{}.max_size()>;
                            })
        {
            static_assert(
              Storage{}.max_size() >= Packager::maxFrameSize,
              "aglio::Inbox::unpack: Storage holds fewer bytes than Packager::maxFrameSize - "
              "a frame announced longer than it would be waited for forever");
        }
        dropUsed();
        auto const bytes = pending();
        auto       r     = Packager::unpack(bytes, v);
        if(r) {
            used_ = r->consumed;
        } else {
            begin_ += r.error().consumed;
        }
        return r;
    }

    /// Drops `n` bytes at the front (behind the last frame, which goes first): what a caller that
    /// looked at the start of the stream itself (a preamble, a magic) has read.
    constexpr void consume(std::size_t n) {
        dropUsed();
        begin_ += std::min(n, end_ - begin_);
    }

    /// Drops the frame the last take or unpack handed out now, not on the next call: room for
    /// append once its views are no longer needed (consume(0)).
    constexpr void release() { consume(0); }

    /// Gives up on what sits at the front: drops the last frame, then one byte, so that the next
    /// unpack searches on behind it - for a header that waits for a body that does not come (an
    /// age limit; consume(1)).
    constexpr void abandonFront() { consume(1); }

    /// Storage holds as much as it can: no byte more comes in before a frame goes out.
    [[nodiscard]] constexpr bool full() const { return end_ - begin_ >= capacity(); }

    /// Empties it.
    constexpr void clear() {
        storage_.resize(0);
        begin_ = 0;
        used_  = 0;
        end_   = 0;
    }

private:
    Storage     storage_{};
    std::size_t begin_{};   ///< first byte not yet dropped
    std::size_t used_{};    ///< the last frame's bytes, dropped on the next call
    std::size_t end_{};     ///< behind the last byte that came; writable()'s room starts here

    [[nodiscard]] constexpr std::size_t capacity() const {
        if constexpr(requires { storage_.max_size(); }) {
            return static_cast<std::size_t>(storage_.max_size());
        } else {
            return std::numeric_limits<std::size_t>::max();
        }
    }

    [[nodiscard]] constexpr std::size_t roomAfter(std::size_t at) const {
        std::size_t const most = capacity();
        return most > at ? most - at : 0;
    }

    /// Takes back the room writable() handed out: only what came stays.
    constexpr void dropUncommitted() { storage_.resize(end_); }

    /// Starts over at the front when nothing is left - not while room is handed out, which would
    /// lose what is being read into it (prepareRoom does it then, on the next write).
    constexpr void dropUsed() {
        begin_ += used_;
        used_ = 0;
        if(begin_ == end_ && storage_.size() == end_) {
            storage_.resize(0);
            begin_ = 0;
            end_   = 0;
        }
    }

    /// Moves the pending bytes to the front, once the bytes there are dropped - never while the last
    /// frame is still the caller's - when the room behind them is short of `wanted` or the dropped
    /// part is at least as long as what is left (each byte moves a bounded number of times). Called
    /// with no room handed out (dropUncommitted).
    constexpr void prepareRoom(std::size_t wanted) {
        if(used_ != 0 || begin_ == 0) { return; }
        std::size_t const left = end_ - begin_;
        if(roomAfter(end_) >= wanted && begin_ < left) { return; }
        auto const first = std::next(storage_.begin(), static_cast<std::ptrdiff_t>(begin_));
        std::ranges::copy(first, storage_.end(), storage_.begin());
        storage_.resize(left);
        begin_ = 0;
        end_   = left;
    }
};

}   // namespace aglio
