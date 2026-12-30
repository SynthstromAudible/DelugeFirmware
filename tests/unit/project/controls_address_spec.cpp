#include "project/controller_mapping.h"
#include "project/song.h"
#include "project/unrecorded.h"

#include <cppspec.hpp>

using namespace deluge::project;

// clang-format off
describe controls_address("an owner's controller mappings named by the owner", ${
	it("resolves an output's and a kit row's controls, and none for the song", _ {
		Song song;
		(void)song.output_structure.write(4, deluge::project::kUnrecorded);
		(void)song.drum_structure.write(9, deluge::project::kUnrecorded);
		expect(song.write_controls({ControlsAddress::Kind::OUTPUT, 4}, deluge::project::kUnrecorded)).to_equal(&song.output_structure.find(4)->controls.value());
		expect(song.write_controls({ControlsAddress::Kind::DRUM, 9}, deluge::project::kUnrecorded)).to_equal(&song.drum_structure.find(9)->controls.value());
		expect(song.write_controls({ControlsAddress::Kind::SONG, 0}, deluge::project::kUnrecorded)).to_be_null();
	});

	it("resolves nothing for an unknown output or drum", _ {
		Song song;
		expect(song.write_controls({ControlsAddress::Kind::OUTPUT, 6}, deluge::project::kUnrecorded)).to_be_null();
		expect(song.write_controls({ControlsAddress::Kind::DRUM, 6}, deluge::project::kUnrecorded)).to_be_null();
	});
});

CPPSPEC_SPEC(controls_address)
