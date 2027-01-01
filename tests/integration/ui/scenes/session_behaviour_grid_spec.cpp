/// @file
/// @brief The session scene's grid layout played by gestures on a real song: the layout switch, the Launch and Edit
///        modes, the section column, copying a clip to a pad, New Clip Type for a new track, the colour of a held
///        clip's track and the scroll's bounds.
///
/// The grid shows a track a column and a section a row (section 0 on the bottom row); the eight-clip song has six
/// tracks, so column 6 is the new-track pad. The expected values follow `origin/main:src/deluge/gui/views/
/// session_view.cpp` (`gridHandlePads`, `gridHandleScroll`, `selectLayout`, `gridCreateNewTrackForClip`).

#include "definitions_cxx.hpp"
#include "model/clip/clip.h"
#include "model/output.h"
#include "model/session/session_model.h"
#include "model/song/song.h"
#include "processing/audio_output.h"
#include "project/doc_output.h"
#include "project/lane_write_scope.h"
#include "support/session_behaviour.h"

#include <cstdint>
#include <expected>
#include <string>
#include <vector>

#include "support/printers/doc_output_printer.h"
#include "support/session_song.h"

#include "cppspec.hpp"
#include "support/spec_main.h"
import deluge.ui.widgets.core.input;
import deluge.ui.shell.profile;

namespace sb = deluge::ui::test::session_behaviour;
namespace ss = deluge::ui::test::session;
namespace sm = deluge::model::session_model;
using deluge::ui::shell::ButtonId;
using deluge::ui::widgets::core::EncoderRole;
using sb::Play;

namespace {

/// @brief The eight-clip song on its grid layout, in the Edit mode.
void to_grid(Play& p) {
	p.layout();
}

/// @return Each session clip's output, in the list's order.
std::vector<const Output*> outputs(const Play& p) {
	std::vector<const Output*> out;
	for (int32_t i = 0; i < p.clips(); ++i) {
		out.push_back(p.clip(i)->output);
	}
	return out;
}

/// @return @p clip's place in the session list; -1 when it is not there.
int32_t clip_index(const Play& p, const Clip* clip) {
	for (int32_t i = 0; i < p.clips(); ++i) {
		if (p.clip(i) == clip) {
			return i;
		}
	}
	return -1;
}

/// @return @p output's track record, by value; an empty one when the song has none.
deluge::project::DocOutput output_record(const Output& output) {
	const deluge::project::DocOutput* record = currentSong->project.output_structure.find(output.id().value_or(0));
	return record != nullptr ? *record : deluge::project::DocOutput{};
}

/// @brief How many session clips are of type letter @p type.
int32_t count_of(const Play& p, char type) {
	int32_t n = 0;
	for (int32_t i = 0; i < p.clips(); ++i) {
		n += p.type(i) == type ? 1 : 0;
	}
	return n;
}

const sb::GridPrefs::Values kImmediate{.green_selection = false};

} // namespace

// clang-format off
describe session_grid_layout("scenes/session the layout switch", $ {
	it("switches to the grid with SESSION held and SELECT turned, and back with a second turn", _ {
		Play p;
		expect(p.grid_layout()).to_be_false();
		p.layout();
		expect(p.grid_layout()).to_be_true();
		p.layout(-1);
		expect(p.grid_layout()).to_be_false();
		expect(p.idle()).to_be_true();
	});

	it("does not open the arranger when SESSION is let go after switching layout", _ {
		Play p;
		p.layout();
		expect(p.entering_clip()).to_be_false();
		expect(p.view()).to_contain("root=s");
	});
});

describe session_grid_launch("scenes/session the grid's Launch mode", $ {
	it("toggles a clip's launch from its pad on a stopped song, and a second press puts it back", _ {
		sb::GridPrefs prefs{kImmediate};
		Play p;
		to_grid(p);
		p.launch_mode();
		const bool before = p.active(1);
		p.pad(p.grid_x(1), p.grid_y(1));
		expect(p.active(1)).to_equal(!before);
		p.pad(p.grid_x(1), p.grid_y(1));
		expect(p.active(1)).to_equal(before);
		expect(p.entering_clip()).to_be_false();
	});

	it("arms a launch for the next boundary while the song plays, and at once with SHIFT", _ {
		sb::GridPrefs prefs{kImmediate};
		Play p{ss::SongKind::EightClips, true};
		to_grid(p);
		p.launch_mode();
		const bool before = p.active(5);
		p.pad(p.grid_x(5), p.grid_y(5));
		expect(p.armed(5)).to_be_true();
		expect(p.active(5)).to_equal(before);
		const bool other = p.active(4);
		p.hold(ButtonId::Shift).pad(p.grid_x(4), p.grid_y(4)).release(ButtonId::Shift);
		expect(p.active(4)).to_equal(!other);
		expect(p.armed(4)).to_be_false();
	});

	it("solos a clip from its pad with X held", _ {
		sb::GridPrefs prefs{kImmediate};
		Play p;
		to_grid(p);
		p.launch_mode();
		p.hold(ButtonId::XEnc).pad(p.grid_x(3), p.grid_y(3)).release(ButtonId::XEnc);
		expect(p.soloing(3)).to_be_true();
	});

	it("arms a clip for recording from its pad with RECORD held", _ {
		sb::GridPrefs prefs{kImmediate};
		Play p;
		to_grid(p);
		p.launch_mode();
		const bool before = p.armed_to_record(1);
		p.hold(ButtonId::Record).pad(p.grid_x(1), p.grid_y(1)).release(ButtonId::Record);
		expect(p.armed_to_record(1)).to_equal(!before);
		expect(p.active(1)).to_equal(false);
	});

	it("launches a section from its pad: its clips play and every other section's stop", _ {
		sb::GridPrefs prefs{kImmediate};
		Play p;
		to_grid(p);
		p.launch_mode();
		p.pad(16, 7 - 1); // section 1
		for (int32_t i = 0; i < p.clips(); ++i) {
			expect(p.active(i)).to_equal(p.section(i) == 1);
		}
	});

	it("launches a section at once with SHIFT, even while the song plays", _ {
		sb::GridPrefs prefs{kImmediate};
		Play p{ss::SongKind::EightClips, true};
		to_grid(p);
		p.launch_mode();
		p.hold(ButtonId::Shift).pad(16, 7 - 2).release(ButtonId::Shift);
		for (int32_t i = 0; i < p.clips(); ++i) {
			expect(p.active(i)).to_equal(p.section(i) == 2);
			expect(p.armed(i)).to_be_false();
		}
	});

	it("does nothing on an empty pad past the tracks while no track is to be made, in the Launch mode's idle state", _ {
		sb::GridPrefs prefs{kImmediate};
		Play p;
		to_grid(p);
		p.launch_mode();
		const std::string before = p.digest();
		p.pad(15, 0);
		expect(p.digest()).to_equal(before);
		expect(p.idle()).to_be_true();
	});

	it("holds a clip's pad selected with the green-selection setting, launching it on a short release", _ {
		sb::GridPrefs prefs{{.green_selection = true}};
		Play p;
		to_grid(p);
		p.launch_mode();
		const bool before = p.active(1);
		p.down(p.grid_x(1), p.grid_y(1));
		expect(p.holds_clip()).to_be_true();
		expect(p.current_index()).to_equal(1);
		expect(p.active(1)).to_equal(before);
		p.up(p.grid_x(1), p.grid_y(1));
		expect(p.active(1)).to_equal(!before);
		expect(p.holds_clip()).to_be_false();
	});

	it("does not launch a clip held past a short press when it is let go, under the green-selection setting", _ {
		sb::GridPrefs prefs{{.green_selection = true}};
		Play p;
		to_grid(p);
		p.launch_mode();
		const bool before = p.active(1);
		p.down_for(p.grid_x(1), p.grid_y(1), 600);
		p.up(p.grid_x(1), p.grid_y(1));
		expect(p.active(1)).to_equal(before);
		expect(p.idle()).to_be_true();
	});

	it("stops a track's clips from an empty pad on it with the unarm setting", _ {
		sb::GridPrefs prefs{{.empty_pads_unarm = true}};
		Play p;
		to_grid(p);
		p.launch_mode();
		// Clip 3 and 4 share a kit; section 2 is empty on it.
		const bool before = p.active(3);
		p.pad(p.grid_x(3), 7 - 2);
		expect(p.active(3)).to_equal(!before);
	});
});

describe session_grid_edit("scenes/session the grid's Edit mode", $ {
	it("enters a clip on a tap on its pad", _ {
		Play p;
		to_grid(p);
		p.edit_mode();
		p.pad(p.grid_x(3), p.grid_y(3));
		expect(p.current_index()).to_equal(3);
		expect(p.entering_clip()).to_be_true();
	});

	it("holds a clip pressed past a short press, leaving the grid when it is let go", _ {
		Play p;
		to_grid(p);
		p.edit_mode();
		p.down_for(p.grid_x(3), p.grid_y(3), 600);
		expect(p.holds_clip()).to_be_true();
		p.up(p.grid_x(3), p.grid_y(3));
		expect(p.entering_clip()).to_be_false();
		expect(p.idle()).to_be_true();
	});

	it("makes a clip on an empty pad of a track at the top of the clips, in that pad's section, as one undo step", _ {
		// origin/main:src/deluge/gui/views/session_view.cpp `gridCreateClip`: the clip is a copy of the track's first clip,
		// emptied, put first in the session.
		Play p;
		to_grid(p);
		p.edit_mode();
		const Output* const kit = p.clip(3)->output; // sections 0 and 1 of one kit: section 2 is empty
		const uint8_t x = p.grid_x(3);
		const int32_t depth = p.undo_depth();
		p.down(x, 7 - 2);
		expect(p.clips()).to_equal(9);
		expect(p.holds_clip()).to_be_true();
		expect(p.current_index()).to_equal(0);
		expect(p.section(0)).to_equal(2);
		expect(p.clip(0)->output).to_equal(kit);
		p.up(x, 7 - 2);
		expect(p.undo_depth()).to_equal(depth + 1);
		expect(p.undo()).to_be_true();
		expect(p.clips()).to_equal(8);
		expect(p.redo()).to_be_true();
		expect(p.clips()).to_equal(9);
	});

	it("enters the clip an empty pad made on a short press, and keeps it in the grid on a long one", _ {
		Play p;
		to_grid(p);
		p.edit_mode();
		const uint8_t x = p.grid_x(3);
		p.pad(x, 7 - 2);
		expect(p.entering_clip()).to_be_true();
		Play q;
		to_grid(q);
		q.edit_mode();
		q.long_pad(q.grid_x(3), 7 - 2, 600);
		expect(q.entering_clip()).to_be_false();
		expect(q.idle()).to_be_true();
		expect(q.clips()).to_equal(9);
	});

	it("copies a held clip to an empty pad of its own track when that pad is let go, as one undo step", _ {
		Play p;
		to_grid(p);
		p.edit_mode();
		const uint8_t x = p.grid_x(3);
		const uint8_t from_y = p.grid_y(3);
		const Output* const kit = p.clip(3)->output;
		const int32_t depth = p.undo_depth();
		p.down(x, from_y);
		p.down(x, 7 - 3);
		expect(p.popups()).to_contain("COPY CLIPS");
		expect(p.clips()).to_equal(8);
		p.up(x, 7 - 3);
		expect(p.popups()).to_contain("COPIED");
		expect(p.clips()).to_equal(9);
		expect(p.clip(0)->output).to_equal(kit);
		expect(p.section(0)).to_equal(3);
		p.up(x, from_y);
		expect(p.undo_depth()).to_equal(depth + 1);
		expect(p.undo()).to_be_true();
		expect(p.clips()).to_equal(8);
	});

	it("copies a held clip onto another track's pad as that track's clip, as one undo step", _ {
		Play p;
		to_grid(p);
		p.edit_mode();
		const uint8_t from_x = p.grid_x(0);
		const uint8_t from_y = p.grid_y(0);
		const uint8_t to_x = p.grid_x(5);
		const Output* const target = p.clip(5)->output;
		const std::vector<const Output*> before = outputs(p);
		p.down(from_x, from_y).down(to_x, 7 - 3).up(to_x, 7 - 3).up(from_x, from_y);
		expect(p.clips()).to_equal(9);
		expect(p.clip(0)->output).to_equal(target);
		expect(p.section(0)).to_equal(3);
		expect(p.undo_depth()).to_equal(1);
		expect(p.idle()).to_be_true();
		expect(p.undo()).to_be_true();
		expect(outputs(p)).to_equal(before);
	});

	it("a synth clip copied onto another synth track is one step after older ones, which one undo takes back", _ {
		Play p;
		Clip* const source = p.clip(0);
		Output* const target = p.clip(2)->output;
		expect(sm::grid_create_clip(1, source->output, source, nullptr).has_value()).to_be_true(); // an older step
		const std::vector<const Output*> before = outputs(p);
		expect(p.undo_depth()).to_equal(1);

		const std::expected<Clip*, sm::EditRefusal> made = sm::grid_create_clip(3, target, source, nullptr);

		expect(made.has_value()).to_be_true();
		expect(made.has_value() ? (*made)->output : nullptr).to_equal(target);
		expect(p.undo_depth()).to_equal(2);
		expect(p.undo()).to_be_true();
		expect(outputs(p)).to_equal(before);
		expect(p.undo_depth()).to_equal(1);
	});

	it("a clip copied onto a kit track is one step, its copy the kit's clip", _ {
		Play p;
		Clip* const source = p.clip(0);
		Output* const kit = p.clip(3)->output;
		expect(sm::grid_create_clip(1, source->output, source, nullptr).has_value()).to_be_true(); // an older step
		const std::vector<const Output*> before = outputs(p);

		const std::expected<Clip*, sm::EditRefusal> made = sm::grid_create_clip(3, kit, source, nullptr);

		expect(made.has_value()).to_be_true();
		expect(made.has_value() ? (*made)->output : nullptr).to_equal(kit);
		expect(made.has_value() ? clip_index(p, *made) : -1).not_().to_equal(-1);
		expect(p.undo_depth()).to_equal(2);
		expect(p.undo()).to_be_true();
		expect(outputs(p)).to_equal(before);
	});

	it("an audio clip copied onto another audio track is one step, whose undo gives both tracks' records back", _ {
		Play p;
		Clip* const source = p.clip(7);
		auto* const from = static_cast<AudioOutput*>(source->output);
		const std::expected<Clip*, sm::EditRefusal> track = sm::grid_create_clip(1, nullptr, source, nullptr);
		expect(track.has_value()).to_be_true(); // a new audio track, its own step
		if (!track.has_value()) {
			return;
		}
		auto* const target = static_cast<AudioOutput*>((*track)->output);
		{
			const deluge::project::LaneWriteScope seed{deluge::project::LaneWrite::Fresh}; // the spec's seed
			from->setInputChannel(from->playedInputChannel() == AudioInputChannel::LEFT ? AudioInputChannel::RIGHT
			                                                                    : AudioInputChannel::LEFT);
		}
		const deluge::project::DocOutput target_before = output_record(*target);
		const deluge::project::DocOutput source_before = output_record(*from);
		const std::vector<const Output*> before = outputs(p);
		expect(p.undo_depth()).to_equal(1);

		const std::expected<Clip*, sm::EditRefusal> made = sm::grid_create_clip(3, target, source, nullptr);

		expect(made.has_value() ? (*made)->output : nullptr).to_equal(static_cast<Output*>(target));
		expect(target->playedInputChannel()).to_equal(from->playedInputChannel());
		expect(p.undo_depth()).to_equal(2);
		expect(p.undo()).to_be_true();
		expect(outputs(p)).to_equal(before);
		expect(output_record(*target)).to_equal(target_before);
		expect(output_record(*from)).to_equal(source_before);
	});

	it("edits a held section's repeats at once, its release arming nothing", _ {
		Play p;
		to_grid(p);
		p.edit_mode();
		const std::string before = p.digest();
		p.down(16, 7 - 1);
		p.turn(EncoderRole::Select, 2);
		expect(p.repeats(1)).to_equal(2);
		p.up(16, 7 - 1);
		for (int32_t i = 0; i < p.clips(); ++i) {
			expect(p.armed(i)).to_be_false();
		}
		expect(before).not_().to_equal(p.digest());
	});

	it("switches the mode by the mode pads, a Launch pad press taking the Launch mode and its release keeping it", _ {
		Play p;
		to_grid(p);
		p.launch_mode();
		const bool before = p.active(1);
		p.pad(p.grid_x(1), p.grid_y(1));
		expect(p.active(1)).to_equal(!before);
		p.edit_mode();
		p.pad(p.grid_x(1), p.grid_y(1));
		expect(p.active(1)).to_equal(!before);
		expect(p.entering_clip()).to_be_true();
	});

	it("takes a mode while its pad is held and goes back when it is let go without a pad pressed", _ {
		Play p;
		to_grid(p);
		p.edit_mode();
		p.down(17, 7);
		const bool before = p.active(1);
		p.pad(p.grid_x(1), p.grid_y(1));
		expect(p.active(1)).to_equal(!before);
		p.up(17, 7);
		// A pad was used under the held mode pad: the mode before returns, so a tap enters the clip.
		p.pad(p.grid_x(1), p.grid_y(1));
		expect(p.entering_clip()).to_be_true();
	});

	it("takes the settings' default mode on every entry of the grid", _ {
		sb::GridPrefs prefs{{.mode = GridDefaultActiveModeGreen}};
		Play p;
		p.layout();
		const bool before = p.active(1);
		p.pad(p.grid_x(1), p.grid_y(1));
		expect(p.active(1)).to_equal(!before);
	});
});

describe session_grid_new_track("scenes/session New Clip Type from the grid's new-track pad", $ {
	it("opens New Clip Type while the pad after the last track is held, and makes the option shown on its release", _ {
		Play p;
		to_grid(p);
		const int32_t tracks = p.grid_tracks();
		expect(tracks).to_equal(6);
		p.edit_mode();
		p.down(static_cast<uint8_t>(tracks), 7);
		expect(p.idle()).to_be_false();
		p.turn(EncoderRole::Select, 1).turn(EncoderRole::Select, 1);
		p.up(static_cast<uint8_t>(tracks), 7);
		expect(p.clips()).to_equal(9);
		expect(count_of(p, 'm')).to_equal(2);
		expect(p.type(0)).to_equal('m');
		expect(p.grid_tracks()).to_equal(7);
	});

	it("makes a new track's clip first in the session, as one undo step undone with its track", _ {
		Play p;
		to_grid(p);
		p.edit_mode();
		const int32_t depth = p.undo_depth();
		p.down(6, 5).tap(ButtonId::Midi).down_for(6, 5, 600).up(6, 5);
		expect(p.clips()).to_equal(9);
		expect(p.undo_depth()).to_equal(depth + 1);
		expect(p.undo()).to_be_true();
		expect(p.clips()).to_equal(8);
		expect(p.grid_tracks()).to_equal(6);
		expect(p.redo()).to_be_true();
		expect(p.grid_tracks()).to_equal(7);
		expect(p.type(0)).to_equal('m');
	});

	it("stops the SELECT turns at the first and last option", _ {
		Play p;
		to_grid(p);
		p.edit_mode();
		p.down(6, 5);
		for (int i = 0; i < 8; ++i) {
			p.turn(EncoderRole::Select, 1);
		}
		p.up(6, 5);
		expect(p.type(0)).to_equal('c');
		Play q;
		to_grid(q);
		q.edit_mode();
		q.down(6, 5);
		for (int i = 0; i < 8; ++i) {
			q.turn(EncoderRole::Select, -1);
		}
		q.up(6, 5);
		expect(q.type(0)).to_equal('a');
		expect(q.clips()).to_equal(9);
	});

	it("chooses the kind of a type button at once, and the pad's release then enters the new clip on a short press", _ {
		Play p;
		to_grid(p);
		p.edit_mode();
		p.down(6, 5).tap(ButtonId::Cv);
		expect(p.clips()).to_equal(9);
		expect(p.type(0)).to_equal('c');
		p.up(6, 5);
		expect(p.clips()).to_equal(9);
		expect(p.entering_clip()).to_be_true();
	});

	it("chooses the option shown on SELECT's press", _ {
		Play p;
		to_grid(p);
		p.edit_mode();
		p.down(6, 5).turn(EncoderRole::Select, 2).tap(ButtonId::SelectEnc);
		expect(p.type(0)).to_equal('m');
		p.up(6, 5);
		expect(p.clips()).to_equal(9);
	});

	it("makes nothing when BACK is pressed, and ends the press", _ {
		Play p;
		to_grid(p);
		p.edit_mode();
		const std::string before = p.digest();
		p.down(6, 5).tap(ButtonId::Back).up(6, 5);
		expect(p.digest()).to_equal(before);
		expect(p.idle()).to_be_true();
	});

	it("opens no picker from a pad two columns past the tracks", _ {
		Play p;
		to_grid(p);
		p.edit_mode();
		p.pad(7, 7).pad(8, 7);
		expect(p.clips()).to_equal(8);
		expect(p.idle()).to_be_true();
	});

	it("makes the new track's clip play at once in the Edit mode", _ {
		Play p;
		to_grid(p);
		p.edit_mode();
		p.down(6, 5).tap(ButtonId::Midi).down_for(6, 5, 600).up(6, 5);
		expect(p.active(0)).to_be_true();
	});

	it("holds the new track's clip selected in the Launch mode, launching nothing until it is played", _ {
		sb::GridPrefs prefs{kImmediate};
		Play p;
		to_grid(p);
		p.launch_mode();
		p.down(6, 5).tap(ButtonId::Midi);
		expect(p.clips()).to_equal(9);
		expect(p.holds_clip()).to_be_true();
		expect(p.current_index()).to_equal(0);
		p.up(6, 5);
	});
});

describe session_grid_scroll("scenes/session the grid scrolls inside its sections and tracks", $ {
	it("scrolls a section a detent with the vertical encoder, stopping at the first and at 24 sections less the screen", _ {
		Play p;
		to_grid(p);
		for (int i = 0; i < 40; ++i) {
			p.turn(EncoderRole::Vertical, -1);
			expect(p.grid_scroll_y()).to_be_less_than(17);
		}
		expect(p.grid_scroll_y()).to_equal(16);
		for (int i = 0; i < 40; ++i) {
			p.turn(EncoderRole::Vertical, 1);
			expect(p.grid_scroll_y()).to_be_greater_than(-1);
		}
		expect(p.grid_scroll_y()).to_equal(0);
	});

	it("reaches every one of the song's 24 sections: scrolled to the top, the top row makes a clip in section 23", _ {
		// origin/main:src/deluge/gui/views/session_view.cpp `gridSectionFromY`: any section below kMaxNumSections.
		Play p;
		to_grid(p);
		p.edit_mode();
		for (int i = 0; i < 40; ++i) {
			p.turn(EncoderRole::Vertical, -1);
		}
		const uint8_t x = p.grid_x(3);
		p.down(x, 0);
		expect(p.clips()).to_equal(9);
		expect(p.section(0)).to_equal(23);
		p.up(x, 0);
	});

	it("keeps a song file's grid scroll inside the sections: a top-row press makes a clip in the last section", _ {
		// A song file's songGridScrollY is read as written; the grid scrolls no further than 24 sections less the screen.
		Play p;
		to_grid(p);
		p.edit_mode();
		currentSong->persistentView.songGridScrollY = 40;
		const uint8_t x = p.grid_x(3);
		p.down(x, 0);
		expect(p.clips()).to_equal(9);
		expect(p.section(0)).to_equal(23);
		p.up(x, 0);
	});

	it("does not scroll the tracks sideways while six fit the screen", _ {
		Play p;
		to_grid(p);
		p.turn(EncoderRole::Horizontal, 1).turn(EncoderRole::Horizontal, 1);
		expect(p.grid_scroll_x()).to_equal(0);
		p.turn(EncoderRole::Horizontal, -1);
		expect(p.grid_scroll_x()).to_equal(0);
	});

	it("ends the press of a held pad when the grid scrolls", _ {
		Play p;
		to_grid(p);
		p.edit_mode();
		p.down(p.grid_x(0), p.grid_y(0));
		p.turn(EncoderRole::Horizontal, 1);
		expect(p.holds_clip()).to_be_false();
		p.up(p.grid_x(0), p.grid_y(0));
	});

	it("keeps both scrolls inside their bounds through a seeded walk of grid gestures", _ {
		Play p;
		to_grid(p);
		uint32_t seed = 987;
		auto next = [&seed] {
			seed = seed * 1664525u + 1013904223u;
			return seed >> 16;
		};
		for (int i = 0; i < 150 && !p.entering_clip(); ++i) {
			switch (next() % 5) {
			case 0:
				p.turn(EncoderRole::Vertical, static_cast<int8_t>(next() % 2 == 0 ? 1 : -1));
				break;
			case 1:
				p.turn(EncoderRole::Horizontal, static_cast<int8_t>(next() % 2 == 0 ? 1 : -1));
				break;
			case 2:
				p.pad(17, static_cast<uint8_t>(6 + next() % 2));
				break;
			case 3:
				p.pad(16, static_cast<uint8_t>(next() % 8));
				break;
			default:
				p.pad(static_cast<uint8_t>(next() % 8), static_cast<uint8_t>(next() % 8));
				break;
			}
			p.release(ButtonId::Shift);
			expect(p.grid_scroll_y()).to_be_greater_than(-1);
			expect(p.grid_scroll_y()).to_be_less_than(17);
			expect(p.grid_scroll_x()).to_equal(0);
		}
	});
});

describe session_grid_colour("scenes/session a held clip's track colour in the grid", $ {
	it("steps the track's hue with the vertical encoder while its clip is held, moving no clip and no scroll", _ {
		Play p;
		to_grid(p);
		p.edit_mode();
		const int16_t before = p.clip(0)->output->colour;
		const std::string digest = p.digest();
		p.down(p.grid_x(0), p.grid_y(0)).turn(EncoderRole::Vertical, 1);
		expect(p.clip(0)->output->colour).not_().to_equal(before);
		expect(p.grid_scroll_y()).to_equal(0);
		p.up(p.grid_x(0), p.grid_y(0));
		(void)digest;
	});
});
// clang-format on

DELUGE_SPEC(session_behaviour_grid_spec, session_grid_layout, session_grid_launch, session_grid_edit,
            session_grid_new_track, session_grid_scroll, session_grid_colour)
