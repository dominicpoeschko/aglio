// A BytesView points into the buffer it was read from; a stream has nothing to point into.
#include <aglio/serialization_buffers.hpp>
#include <aglio/serializer.hpp>
#include <cstdint>
#include <sstream>

int main() {
    std::stringstream                text;
    aglio::StreamDeserializationView view{text};
    aglio::BytesView<8>              v{};
    static_cast<void>(
      aglio::TypeSerializer<aglio::BytesView<8>, std::uint32_t>::deserialize(v, view));
}
