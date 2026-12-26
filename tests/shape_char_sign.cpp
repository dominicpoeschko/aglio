// shapeHash does not depend on plain char's signedness: this file is compiled twice, with -fsigned-char (as on
// x86-64) and with -funsigned-char (as on ARM), and both must give the pinned values - a firmware and a host
// that exchange strings agree on the shape. The pins are what the default build printed; a change of one is a
// change of shapeHash: look at which before changing it.
#include <aglio/shape.hpp>
#include <array>
#include <cstdint>
#include <string>

namespace Test::ShapeCharSign {
struct Named {
    std::string         text{};
    std::array<char, 4> tag{};
    std::uint8_t        small{};
};
}   // namespace Test::ShapeCharSign

static_assert(aglio::shapeHashV<std::uint32_t,
                                char>
                == 0x6dd067f69ba6ac91ULL,
              "plain char");
static_assert(aglio::shapeHashV<std::uint32_t,
                                Test::ShapeCharSign::Named>
                == 0xc3fad9a601bcdc9fULL,
              "a struct of strings");
// a char is neither of the explicitly signed one-byte integers
static_assert(aglio::shapeHashV<std::uint32_t,
                                char>
                != aglio::shapeHashV<std::uint32_t,
                                     signed char>
              && aglio::shapeHashV<std::uint32_t,
                                   char>
                   != aglio::shapeHashV<std::uint32_t,
                                        unsigned char>);

int main() { return 0; }
