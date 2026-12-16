#include "project/colour_key.h"

#include <cstdint>
#include <utility>
#include <variant>

namespace deluge::project {
namespace {

/// @brief splitmix64's finalizer: every input bit moves about half the output bits.
constexpr uint64_t mix(uint64_t x) {
	x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9ULL;
	x = (x ^ (x >> 27)) * 0x94d049bb133111ebULL;
	return x ^ (x >> 31);
}

/// @brief A key's domain tag and its two fields.
struct Fields {
	uint64_t tag;
	uint64_t a;
	uint64_t b;
};

constexpr Fields fields_of(const ClipColourKey& key) {
	return {.tag = 1, .a = std::to_underlying(key.clip), .b = 0};
}

constexpr Fields fields_of(const PitchRowColourKey& key) {
	return {.tag = 2, .a = std::to_underlying(key.clip), .b = static_cast<uint32_t>(key.y)};
}

constexpr Fields fields_of(const KitRowColourKey& key) {
	return {.tag = 3, .a = std::to_underlying(key.row), .b = 0};
}

} // namespace

int16_t colour_offset_for(uint32_t seed, const ColourKey& key, int32_t max) {
	const Fields f = std::visit([](const auto& k) { return fields_of(k); }, key);
	uint64_t h = mix(uint64_t{seed} ^ (f.tag << 32));
	h = mix(h ^ f.a);
	h = mix(h ^ f.b);
	return static_cast<int16_t>(h % static_cast<uint64_t>(max + 1));
}

} // namespace deluge::project
