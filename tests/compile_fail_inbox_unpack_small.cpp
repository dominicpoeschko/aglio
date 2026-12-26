// Inbox::unpack over a storage whose capacity is in its type and holds less than the longest frame: unpack has no
// tooLong, so a frame announced longer than the storage would be waited for forever - refused at compile time.
// (take over the same storage compiles: it answers tooLong.)
#include <aglio/inbox.hpp>
#include <aglio/packager.hpp>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

namespace {
struct Config {
    using Size_t                           = std::uint16_t;
    static constexpr std::uint16_t maxSize = 64;
};

struct Small {
    std::array<std::byte, 16> bytes{};
    std::size_t               count{};

    static constexpr std::size_t max_size() { return 16; }

    static constexpr std::size_t capacity() { return 16; }

    [[nodiscard]] std::size_t size() const { return count; }

    void resize(std::size_t n) { count = n; }

    auto begin() { return std::span{bytes}.first(count).begin(); }

    auto end() { return std::span{bytes}.first(count).end(); }

    [[nodiscard]] auto begin() const { return std::span{bytes}.first(count).begin(); }

    [[nodiscard]] auto end() const { return std::span{bytes}.first(count).end(); }

    std::byte* data() { return bytes.data(); }

    [[nodiscard]] std::byte const* data() const { return bytes.data(); }
};
}   // namespace

int main() {
    aglio::Inbox<aglio::Packager<Config>, Small> inbox;
    std::uint32_t                                v{};
    return inbox.unpack(v).has_value() ? 0 : 1;
}
