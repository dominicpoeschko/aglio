// genericShape = true says "hash me as aglio hashes my type" - for a type aglio has no shape for (not a number, enum,
// range, tuple or described struct) there is nothing to hash it as: refused, with "state shapeTag" as the way out
// (the message of compile_fail_shape_no_tag would send the user back to the genericShape they already wrote).
#include <aglio/shape.hpp>
#include <cstdint>

namespace Test::ShapeGenericUnknown {
class Opaque {
public:
    static constexpr bool glaze_reflect = false;

    std::uint8_t value{};
};
}   // namespace Test::ShapeGenericUnknown

template<typename SizeT>
struct aglio::TypeSerializer<Test::ShapeGenericUnknown::Opaque, SizeT> {
    static constexpr bool genericShape = true;

    static constexpr bool serialize(Test::ShapeGenericUnknown::Opaque const& v,
                                    auto&                                    buffer) {
        return aglio::TypeSerializer<std::uint8_t, SizeT>::serialize(v.value, buffer);
    }

    static constexpr bool deserialize(Test::ShapeGenericUnknown::Opaque& v,
                                      auto&                              buffer) {
        return aglio::TypeSerializer<std::uint8_t, SizeT>::deserialize(v.value, buffer);
    }
};

static_assert(aglio::shapeHashV<std::uint32_t,
                                Test::ShapeGenericUnknown::Opaque>
              != 0);

int main() {}
