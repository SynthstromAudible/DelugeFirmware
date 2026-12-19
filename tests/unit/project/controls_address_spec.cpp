#include "project/controller_mapping.h"
#include "project/song.h"

#include <cppspec.hpp>

using namespace deluge::project;

// clang-format off
describe controls_address("an owner's controller mappings named by the owner", ${
	it("resolves an output's and a kit row's controls, and none for the song", _ {
		Song song;
		(*song.output_structure.write(4));
		(*song.drum_structure.write(9));
		expect(song.resolveControls({ControlsAddress::Kind::OUTPUT, 4})).to_equal(&song.output_structure.find(4)->controls.value());
		expect(song.resolveControls({ControlsAddress::Kind::DRUM, 9})).to_equal(&song.drum_structure.find(9)->controls.value());
		expect(song.resolveControls({ControlsAddress::Kind::SONG, 0})).to_be_null();
	});

	it("resolves nothing for an unknown output or drum", _ {
		Song song;
		expect(song.resolveControls({ControlsAddress::Kind::OUTPUT, 6})).to_be_null();
		expect(song.resolveControls({ControlsAddress::Kind::DRUM, 6})).to_be_null();
	});
});

CPPSPEC_SPEC(controls_address)
