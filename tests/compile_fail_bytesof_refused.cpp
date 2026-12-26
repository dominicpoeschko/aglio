#include <aglio/codec.hpp>
#include <chrono>
#include <cstdint>
#include <ratio>

// 64 bits of hours in memory, 32 on the wire: this count is refused, so it has no bytes.
using Hours64 = std::chrono::duration<std::int64_t, std::ratio<3600>>;

constexpr auto bytes = aglio::bytesOf<std::uint16_t>(Hours64{std::int64_t{1} << 40});

int main() { return static_cast<int>(bytes.size()); }
