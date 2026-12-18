// deluge::initial_colour_seed: the colour seed a new or loaded song starts from -- the pin when one is set, the fixed
// host seed on a host build otherwise.
#include "util/colour_seed.h"

#include <cstdint>
#include <optional>

#include "cppspec.hpp"
#include "support/spec_main.h"

using deluge::initial_colour_seed;
using deluge::pin_colour_seed;

// clang-format off
describe colour_seed_spec_body("the song's colour seed", ${
	it("is the fixed host seed with no pin", _ {
		pin_colour_seed(std::nullopt);
		expect(initial_colour_seed()).to_equal(uint32_t{380116160});
	});

	it("is the pin once pinned, and stays pinned", _ {
		pin_colour_seed(42U);
		const uint32_t first = initial_colour_seed();
		const uint32_t second = initial_colour_seed();
		pin_colour_seed(std::nullopt);
		expect(first).to_equal(uint32_t{42});
		expect(second).to_equal(uint32_t{42});
	});

	it("returns to the host seed when the pin clears", _ {
		pin_colour_seed(42U);
		pin_colour_seed(std::nullopt);
		expect(initial_colour_seed()).to_equal(uint32_t{380116160});
	});
});
// clang-format on

DELUGE_SPEC(colour_seed_spec, colour_seed_spec_body)
