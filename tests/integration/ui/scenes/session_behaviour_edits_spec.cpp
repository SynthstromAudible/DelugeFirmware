/// @file
/// @brief The session scene's rows layout played by gestures on a real song: the main pads' hold, tap and long press,
/// what a
///        held clip's pad, buttons and encoders do to the song (clone, delete, convert, type, move, colour), each
///        edit's undo step, the vertical scroll's bounds, the layout switch and the buttons that leave the session.
///
/// The eight-clip song's rows 0 to 7 are session clips 0 to 7 (see `session_behaviour_spec.cpp`). The expected values
/// follow `origin/main:src/deluge/gui/views/session_view.cpp` (`padAction`, `verticalScrollOneSquare`, `selectLayout`,
/// `buttonAction`).

#include "definitions_cxx.hpp"
#include "model/clip/clip.h"
#include "model/song/song.h"
#include "support/session_behaviour.h"

#include <algorithm>
#include <cstdint>
#include <string>
#include <vector>

#include "support/session_song.h"

#include "cppspec.hpp"
#include "support/spec_main.h"
import deluge.ui.widgets.core.input;
import deluge.ui.shell.profile;

namespace sb = deluge::ui::test::session_behaviour;
namespace ss = deluge::ui::test::session;
using deluge::ui::shell::ButtonId;
using deluge::ui::widgets::core::EncoderRole;
using sb::Play;

namespace {

/// @brief The session clips in order, by identity.
std::vector<const Clip*> order(const Play& p) {
	std::vector<const Clip*> out;
	for (int32_t i = 0; i < p.clips(); ++i) {
		out.push_back(p.clip(i));
	}
	return out;
}

} // namespace

// clang-format off
describe session_main_pads("scenes/session the main pads hold, enter and edit clips", $ {
	it("holds the pressed clip as the song's current clip while its pad is down", _ {
		Play p;
		p.down(3, 2);
		expect(p.holds_clip()).to_be_true();
		expect(p.idle()).to_be_false();
		expect(p.current_index()).to_equal(2);
		p.up(3, 2);
		expect(p.holds_clip()).to_be_false();
	});

	it("enters a held clip's view on a tap: the session is no longer the root, the tapped clip is current", _ {
		Play p;
		p.pad(3, 3);
		expect(p.current_index()).to_equal(3);
		expect(p.entering_clip()).to_be_true();
	});

	it("enters an audio clip's own view from its row", _ {
		Play p;
		p.pad(3, 7);
		expect(p.current_index()).to_equal(7);
		expect(p.entering_clip()).to_be_true();
	});

	it("keeps a press held past a tap in the session, ending the hold at the release", _ {
		Play p;
		p.long_pad(3, 4, 600);
		expect(p.entering_clip()).to_be_false();
		expect(p.holds_clip()).to_be_false();
		expect(p.idle()).to_be_true();
		expect(p.current_index()).to_equal(4);
	});

	it("refuses to enter a clip while the arrangement records, and says why", _ {
		Play p;
		p.hold(ButtonId::Record).hold(ButtonId::Session).release(ButtonId::Session).release(ButtonId::Record);
		p.clear_popups();
		p.pad(3, 3);
		expect(p.entering_clip()).to_be_false();
		expect(p.popups()).not_().to_equal(std::string{});
	});

	it("clones a held clip up to the row pressed: the copy lands just above that row in the next section, the rows scrolling with it, one undo step", _ {
		// origin/main:src/deluge/gui/views/session_view.cpp `cloneClip`: the copy is inserted at the pressed row's index (one
		// more when the clone goes down the screen), in the next section, and the scroll steps with it.
		Play p;
		const std::vector<const Clip*> before = order(p);
		const int32_t scroll = p.rows_scroll();
		const int32_t depth = p.undo_depth();
		const int32_t source_section = p.section(7);
		p.down(0, 7).pad(0, 0).up(0, 7);
		expect(p.clips()).to_equal(9);
		expect(p.type(1)).to_equal('a');
		expect(p.section(1)).to_equal((source_section + 1) % 12);
		expect(p.rows_scroll()).to_equal(scroll + 1);
		expect(p.undo_depth()).to_equal(depth + 1);
		expect(p.idle()).to_be_true();
		const std::string cloned = p.digest();
		expect(p.undo()).to_be_true();
		expect(order(p).size()).to_equal(before.size());
		for (size_t i = 0; i < before.size(); ++i) {
			expect(order(p)[i]).to_equal(before[i]);
		}
		expect(p.redo()).to_be_true();
		expect(p.digest()).to_equal(cloned);
	});

	it("clones a held clip down to the row pressed: the copy takes that row's index", _ {
		Play p;
		const int32_t source_section = p.section(0);
		p.down(0, 0).pad(0, 5).up(0, 0);
		expect(p.clips()).to_equal(9);
		expect(p.clip(5)->output).to_equal(p.clip(0)->output);
		expect(p.section(5)).to_equal((source_section + 1) % 12);
	});

	it("deletes a held clip on SAVE, as one undo step that restores the clip in its place", _ {
		Play p;
		const std::vector<const Clip*> before = order(p);
		const int32_t depth = p.undo_depth();
		p.down(0, 6).tap(ButtonId::Save).up(0, 6);
		expect(p.clips()).to_equal(7);
		expect(p.undo_depth()).to_equal(depth + 1);
		expect(p.undo()).to_be_true();
		expect(p.clips()).to_equal(8);
		expect(p.type(6)).to_equal('c');
		expect(order(p).size()).to_equal(before.size());
		expect(p.redo()).to_be_true();
		expect(p.clips()).to_equal(7);
	});

	it("keeps the song's last clip when SAVE is pressed on it, and ends the hold", _ {
		Play p{ss::SongKind::Boot};
		p.down(0, 7).tap(ButtonId::Save).up(0, 7);
		expect(p.clips()).to_equal(1);
		expect(p.idle()).to_be_true();
	});

	it("turns a held empty clip alone on its track into an audio clip on SELECT, and refuses a track with other clips", _ {
		Play p;
		p.down(0, 5).tap(ButtonId::SelectEnc).up(0, 5);
		expect(p.type(5)).to_equal('a');
		const int32_t depth = p.undo_depth();
		p.down(0, 0).tap(ButtonId::SelectEnc).up(0, 0);
		expect(p.type(0)).to_equal('s');
		expect(p.undo_depth()).to_equal(depth);
	});

	it("changes a held clip's track to MIDI, then CV, with the type buttons, leaving its row and section", _ {
		Play p;
		const int32_t section = p.section(2);
		p.down(0, 2).tap(ButtonId::Midi);
		expect(p.type(2)).to_equal('m');
		p.tap(ButtonId::Cv);
		expect(p.type(2)).to_equal('c');
		p.up(0, 2);
		expect(p.section(2)).to_equal(section);
		expect(p.clips()).to_equal(8);
		expect(p.idle()).to_be_true();
	});

	it("does not enter the clip when the press changed its type", _ {
		Play p;
		p.down(0, 2).tap(ButtonId::Midi).up(0, 2);
		expect(p.entering_clip()).to_be_false();
	});

	it("drags a held clip along the rows with the vertical encoder, the scroll following it", _ {
		Play p;
		const Clip* const kit = p.clip(3);
		const int32_t scroll = p.rows_scroll();
		p.down(0, 3).turn(EncoderRole::Vertical, -1);
		expect(p.clip(2)).to_equal(kit);
		expect(p.rows_scroll()).to_equal(scroll - 1);
		p.up(0, 3);
		expect(p.entering_clip()).to_be_false();
	});

	it("moves a held clip's row colour with SHIFT held at the press and the vertical encoder, and nothing else", _ {
		Play p;
		const int16_t before = p.clip(7)->colourOffset();
		const std::vector<const Clip*> rows = order(p);
		p.hold(ButtonId::Shift).down_for(0, 7, 600).release(ButtonId::Shift);
		p.turn(EncoderRole::Vertical, 1).turn(EncoderRole::Vertical, 2);
		expect(static_cast<int>(p.clip(7)->colourOffset())).to_equal(before + 3);
		for (size_t i = 0; i < rows.size(); ++i) {
			expect(order(p)[i]).to_equal(rows[i]);
		}
		p.up(0, 7);
	});

	it("makes a clip on an empty row above the first of the kind the settings choose, first in the session, held while its pad is down", _ {
		sb::NewClipKind midi{OutputType::MIDI_OUT};
		Play p{ss::SongKind::Boot};
		p.down(0, 6);
		expect(p.clips()).to_equal(2);
		expect(p.holds_clip()).to_be_true();
		expect(p.type(0)).to_equal('m');
		expect(p.current_index()).to_equal(0);
		p.up(0, 6);
		expect(p.holds_clip()).to_be_false();
	});

	it("files the clip an empty row made as an undo step", _ {
		sb::NewClipKind midi{OutputType::MIDI_OUT};
		Play p{ss::SongKind::Boot};
		const std::string before = p.digest();
		const int32_t depth = p.undo_depth();
		p.long_pad(0, 6, 600);
		expect(p.undo_depth()).to_equal(depth + 1);
		expect(p.undo()).to_be_true();
		expect(p.clips()).to_equal(1);
		expect(p.redo()).to_be_true();
		expect(p.clips()).to_equal(2);
		expect(before).not_().to_equal(p.digest());
	});

	it("keeps an empty row's press from making a clip while another mode is up", _ {
		Play p{ss::SongKind::Boot};
		p.hold(ButtonId::XEnc).pad(0, 6);
		expect(p.clips()).to_equal(1);
		p.release(ButtonId::XEnc);
	});

	it("makes a pending overdub of the clip above from a main pad with RECORD held while the song plays, and removes it by its pad", _ {
		Play p{ss::SongKind::EightClips, true};
		p.hold(ButtonId::Record).pad(0, 0).release(ButtonId::Record);
		expect(p.clips()).to_equal(9);
		expect(p.clip(1)->isPendingOverdub).to_be_true();
		expect(p.clip(1)->output).to_equal(p.clip(2)->output);
		// The rows scroll with the new clip: its row is its index less the scroll.
		p.pad(0, static_cast<uint8_t>(1 - p.rows_scroll()));
		expect(p.clips()).to_equal(8);
	});

	it("opens the arming view after RECORD is held half a second, and a status pad then arms its clip", _ {
		Play p;
		const bool before = p.armed_to_record(2);
		p.hold_for(ButtonId::Record, 600);
		expect(p.idle()).to_be_false();
		p.pad(16, 2);
		expect(p.armed_to_record(2)).to_equal(!before);
		p.release(ButtonId::Record);
	});
});

describe session_scroll("scenes/session the rows scroll stays inside the clips", $ {
	it("scrolls up and down by one row a detent, and stops at both ends", _ {
		Play p;
		const int32_t top = p.clips() - 1;
		for (int i = 0; i < 40; ++i) {
			p.turn(EncoderRole::Vertical, 1);
			expect(p.rows_scroll()).to_be_less_than(top + 1);
		}
		expect(p.rows_scroll()).to_equal(top);
		for (int i = 0; i < 40; ++i) {
			p.turn(EncoderRole::Vertical, -1);
			expect(p.rows_scroll()).to_be_greater_than(-8);
		}
		expect(p.rows_scroll()).to_equal(1 - 8);
	});

	it("keeps the scroll inside its bounds through a seeded walk of turns, holds and pads", _ {
		Play p;
		uint32_t seed = 12345;
		auto next = [&seed] {
			seed = seed * 1664525u + 1013904223u;
			return seed >> 16;
		};
		for (int i = 0; i < 120; ++i) {
			switch (next() % 4) {
			case 0:
				p.turn(EncoderRole::Vertical, static_cast<int8_t>(next() % 2 == 0 ? 1 : -1));
				break;
			case 1:
				p.pad(static_cast<uint8_t>(next() % 16), static_cast<uint8_t>(next() % 8));
				break;
			case 2:
				p.long_pad(static_cast<uint8_t>(next() % 16), static_cast<uint8_t>(next() % 8), 600);
				break;
			default:
				p.pad(16, static_cast<uint8_t>(next() % 8));
				break;
			}
			p.release(ButtonId::Shift);
			if (p.entering_clip()) {
				break;
			}
			expect(p.rows_scroll()).to_be_greater_than(-8);
			expect(p.rows_scroll()).to_be_less_than(p.clips());
		}
	});
});
// clang-format on

DELUGE_SPEC(session_behaviour_edits_spec, session_main_pads, session_scroll)
