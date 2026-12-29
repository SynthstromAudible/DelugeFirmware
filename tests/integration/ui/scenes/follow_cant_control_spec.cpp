/// @file
/// @brief What the screen says when MIDI follow reaches a param it cannot move: "Can't control:" and the param's name,
///        on two lines, or nothing but an empty popup for a param with no name.

#include "io/midi/ui_receivers.h"
#include "modulation/params/param.h"
#include "support/popup_capture.h"
#include "support/session_rig.h"

#include <string>

#include "support/session_song.h"

#include "cppspec.hpp"
#include "support/spec_main.h"

namespace ss = deluge::ui::test::session;
namespace params = deluge::modulation::params;
using deluge::ui::scenes::spec::PopupCapture;

namespace {

/// @return What the user sees when follow reaches param @p index of @p kind and the screen cannot move it.
std::string said_for(params::Kind kind, int32_t index) {
	PopupCapture popups;
	deluge::host::midi::control::ui_receivers()->follow_view().cant_control({kind, index});
	return popups.seen_text();
}

} // namespace

// clang-format off
describe follow_cant_control("MIDI follow's can't-control popup", $ {
	it("names a sound param on a second line", _ {
		ss::Rig rig{ss::SongKind::Boot};
		expect(said_for(params::Kind::UnpatchedSound, params::UNPATCHED_PORTAMENTO))
		    .to_equal(std::string{"popup: Can't control: \nPortamento\n"});
	});
	it("names a global param on a second line", _ {
		ss::Rig rig{ss::SongKind::Boot};
		expect(said_for(params::Kind::UnpatchedGlobal, params::UNPATCHED_MOD_FX_RATE))
		    .to_equal(std::string{"popup: Can't control: \nMOD FX rate\n"});
	});
	it("shows an empty popup for a param that has no name", _ {
		ss::Rig rig{ss::SongKind::Boot};
		expect(said_for(params::Kind::UnpatchedSound, 255)).to_equal(std::string{"popup: \n"});
	});
});
// clang-format on

DELUGE_SPEC(follow_cant_control_spec, follow_cant_control)
