// A launch, solo, record-arm or disarm from outside the engine: a command naming its clip by id, which the session
// applies to the clip it finds; a clip the song does not hold makes it do nothing.

#include "definitions_cxx.hpp"
#include "model/clip/clip.h"
#include "model/song/song.h"
#include "playback/mode/launch_command.h"
#include "playback/mode/session.h"

#include "project/topology/ids.h"
#include "support/song_fixture.h"

#include "cppspec.hpp"

#include "support/spec_main.h"

using namespace deluge::ui::scenes;
using deluge::playback::LaunchCommand;
using Kind = deluge::playback::LaunchCommand::Kind;

namespace {

deluge::project::ClipId id_of(const Clip& clip) {
	return deluge::project::ClipId{clip.id()};
}

} // namespace

// clang-format off
describe launch_command("a launch command by clip id", ${
	it("toggles a clip: a stopped one starts, a playing one stops", _ {
		spec::SongFixture f = spec::make_synth_song();
		f.clip->activeIfNoSolo = false;
		session.apply({.kind = Kind::TOGGLE, .clip = id_of(*f.clip), .immediate = true});
		expect(f.clip->activeIfNoSolo).to_equal(true);
		session.apply({.kind = Kind::TOGGLE, .clip = id_of(*f.clip), .immediate = true});
		expect(f.clip->activeIfNoSolo).to_equal(false);
	});

	it("solos a clip, and unsolos it", _ {
		spec::SongFixture f = spec::make_synth_song();
		session.apply({.kind = Kind::SOLO, .clip = id_of(*f.clip), .immediate = true});
		expect(f.clip->soloingInSessionMode).to_equal(true);
		session.apply({.kind = Kind::SOLO, .clip = id_of(*f.clip), .immediate = true});
		expect(f.clip->soloingInSessionMode).to_equal(false);
	});

	it("arms a clip for recording and disarms it", _ {
		spec::SongFixture f = spec::make_synth_song();
		session.apply({.kind = Kind::SET_RECORD_ARM, .clip = id_of(*f.clip), .armed = true});
		expect(f.clip->armedForRecording).to_equal(true);
		session.apply({.kind = Kind::SET_RECORD_ARM, .clip = id_of(*f.clip), .armed = false});
		expect(f.clip->armedForRecording).to_equal(false);
	});

	it("cancels a clip's pending launch", _ {
		spec::SongFixture f = spec::make_synth_song();
		f.clip->armState = ArmState::ON_NORMAL;
		session.apply({.kind = Kind::DISARM, .clip = id_of(*f.clip)});
		expect(static_cast<int>(f.clip->armState)).to_equal(static_cast<int>(ArmState::OFF));
	});

	it("does nothing for a clip the song does not hold", _ {
		spec::SongFixture f = spec::make_synth_song();
		f.clip->armedForRecording = false;
		session.apply({.kind = Kind::SET_RECORD_ARM, .clip = deluge::project::ClipId{9999}, .armed = true});
		expect(f.clip->armedForRecording).to_equal(false);
	});
});
// clang-format on

DELUGE_SPEC(launch_command_spec, launch_command)
