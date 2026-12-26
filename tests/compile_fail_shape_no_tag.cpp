// A TypeSerializer of one's own says how shapeHash sees it: shapeTag for a wire form of its own, genericShape where
// it writes what aglio's rules give the type's shape. One that says neither would be hashed by a shape its bytes may
// not have - refused.
#include <aglio/shape.hpp>
#include <cstdint>

namespace Test::ShapeNoTag {
struct Packed {
    std::uint8_t value{};
};
}   // namespace Test::ShapeNoTag

template<typename SizeT>
struct aglio::TypeSerializer<Test::ShapeNoTag::Packed, SizeT> {
    static constexpr bool serialize(Test::ShapeNoTag::Packed const& v,
                                    auto&                           buffer) {
        return aglio::TypeSerializer<std::uint8_t, SizeT>::serialize(v.value, buffer);
    }

    static constexpr bool deserialize(Test::ShapeNoTag::Packed& v,
                                      auto&                     buffer) {
        return aglio::TypeSerializer<std::uint8_t, SizeT>::deserialize(v.value, buffer);
    }
};

static_assert(aglio::shapeHashV<std::uint32_t,
                                Test::ShapeNoTag::Packed>
              != 0);

int main() {}
