// Inbox::unpack over a storage whose max_size() is a constexpr member, not a static one (as a static vector may have
// it), and holds less than the longest frame: refused at compile time too, as the static form is
// (compile_fail_inbox_unpack_small).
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

    [[nodiscard]] constexpr std::size_t max_size() const { return bytes.size(); }

    [[nodiscard]] constexpr std::size_t size() const { return count; }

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
