/// @file
/// @brief The session scene's MIDI learn and macros played by gestures on a real song: what a pad held under LEARN
///        offers the learn, what the learn then binds in the song's mapping table, the song menu's learn mode in each
///        layout, what holds the view still under it, and the macros' configuring.
///
/// The expected bindings follow `origin/main:src/deluge/gui/views/view.cpp` (`clipStatusMidiLearnPadPressed`,
/// `sectionMidiLearnPadPressed`, `instrumentMidiLearnPadPressed`, `noteOnReceivedForMidiLearn`) and
/// `origin/main:src/deluge/gui/views/session_view.cpp` (`gridHandlePadsMacros`).

#include "io/midi/device_registry.h"
#include "model/clip/clip.h"
#include "model/output.h"
#include "model/song/song.h"
#include "project/arrangement.h"
#include "project/mapping_table.h"
#include "support/learn_cable.h"
#include "support/session_behaviour.h"

#include <cstdint>
#include <string>

#include "support/session_song.h"

#include "cppspec.hpp"
#include "support/spec_main.h"
import deluge.ui.widgets.core.input;
import deluge.ui.shell.profile;

namespace sb = deluge::ui::test::session_behaviour;
namespace ss = deluge::ui::test::session;
namespace proj = deluge::project;
using deluge::ui::shell::ButtonId;
using deluge::ui::widgets::core::EncoderRole;
using sb::Play;

namespace {

/// @brief A note-on from the learn cable, as the device's input delivers it.
void note(Play& p, int32_t channel, int32_t number) {
	p.learn().note_on_received(deluge::midi::id_of(deluge::ui::test::learn_cable()), channel, number, 100);
}

/// @brief The song's mapping for @p target, or none.
const proj::Mapping* bound(const proj::MappingTarget& target) {
	return currentSong->project.mappings.find(target);
}

proj::MappingTarget mute_of(const Play& p, int32_t clip) {
	return proj::ClipMuteTarget{p.clip(clip)->id()};
}

proj::MappingTarget input_of(const Play& p, int32_t clip) {
	return proj::TrackInputTarget{p.clip(clip)->output->id().value_or(0)};
}

} // namespace

// clang-format off
describe session_learn_held("scenes/session held LEARN offers what is under a pad to the learn", $ {
	it("binds a note to a clip's launch from its status pad, keeping it after the pad and LEARN are let go", _ {
		Play p;
		expect(bound(mute_of(p, 2))).to_be_null();
		p.hold(ButtonId::Learn).down(16, 2);
		note(p, 3, 60);
		const proj::Mapping* learned = bound(mute_of(p, 2));
		expect(learned).not_().to_be_null();
		if (learned != nullptr) {
			expect(static_cast<int>(learned->source.channel_or_zone)).to_equal(3);
			expect(static_cast<int>(learned->source.note_or_cc)).to_equal(60);
		}
		p.up(16, 2).release(ButtonId::Learn);
		expect(bound(mute_of(p, 2))).not_().to_be_null();
		expect(p.learning()).to_be_false();
		expect(bound(mute_of(p, 1))).to_be_null();
	});

	it("unlearns a clip's launch by a bare press and release of its status pad", _ {
		Play p;
		p.hold(ButtonId::Learn).down(16, 2);
		note(p, 3, 60);
		p.up(16, 2);
		expect(bound(mute_of(p, 2))).not_().to_be_null();
		p.pad(16, 2);
		expect(bound(mute_of(p, 2))).to_be_null();
		p.release(ButtonId::Learn);
	});

	it("launches nothing from the status pad it learns", _ {
		Play p;
		const std::string before = ss::launch_log();
		p.hold(ButtonId::Learn).down(16, 4);
		note(p, 1, 61);
		p.up(16, 4).release(ButtonId::Learn);
		expect(ss::launch_log()).to_equal(before);
	});

	it("binds a note to a section's launch from its section pad", _ {
		Play p;
		p.hold(ButtonId::Learn).down(17, 6);
		note(p, 2, 62);
		p.up(17, 6).release(ButtonId::Learn);
		const proj::Mapping* learned = bound(proj::SectionLaunchTarget{static_cast<uint8_t>(p.section(6))});
		expect(learned).not_().to_be_null();
		if (learned != nullptr) {
			expect(static_cast<int>(learned->source.note_or_cc)).to_equal(62);
		}
	});

	it("binds a note to a track's input from a main pad on its clip, the other clip of that track sharing it", _ {
		Play p;
		p.hold(ButtonId::Learn).down(3, 1);
		note(p, 4, 64);
		p.up(3, 1).release(ButtonId::Learn);
		const proj::Mapping* learned = bound(input_of(p, 1));
		expect(learned).not_().to_be_null();
		if (learned != nullptr) {
			expect(static_cast<int>(learned->source.channel_or_zone)).to_equal(4);
		}
		expect(bound(input_of(p, 0))).not_().to_be_null();
		expect(bound(input_of(p, 2))).to_be_null();
		expect(p.entering_clip()).to_be_false();
	});

	it("opens the audio input selector from a main pad on an audio clip, and ends the learn", _ {
		Play p;
		p.hold(ButtonId::Learn).pad(3, 7);
		expect(p.ui_over_session()).to_be_true();
		expect(p.learning()).to_be_false();
	});

	it("offers nothing from an empty row, and binds no note a press of one carries", _ {
		Play p{ss::SongKind::Boot};
		p.hold(ButtonId::Learn).down(16, 0);
		note(p, 1, 60);
		p.up(16, 0).release(ButtonId::Learn);
		expect(bound(mute_of(p, 0))).to_be_null();
	});

	it("neither holds, enters nor makes a clip from a main pad pressed under LEARN", _ {
		Play p{ss::SongKind::Boot};
		p.hold(ButtonId::Learn).down(3, 7);
		expect(p.holds_clip()).to_be_false();
		p.up(3, 7);
		p.down(3, 6).up(3, 6);
		expect(p.clips()).to_equal(1);
		expect(p.entering_clip()).to_be_false();
		p.release(ButtonId::Learn);
	});

	it("holds the view still: the vertical encoder does not scroll and SELECT does not step a section", _ {
		Play p;
		const int32_t scroll = p.rows_scroll();
		const std::string before = p.digest();
		p.hold(ButtonId::Learn).turn(EncoderRole::Vertical, -1).turn(EncoderRole::Select, 1);
		expect(p.rows_scroll()).to_equal(scroll);
		p.release(ButtonId::Learn);
		expect(p.digest()).to_equal(before);
	});

	it("leaves no hold up after LEARN is let go with a pad still down", _ {
		Play p;
		p.hold(ButtonId::Learn).down(16, 2).release(ButtonId::Learn);
		p.up(16, 2);
		expect(p.learning()).to_be_false();
		expect(p.idle()).to_be_true();
	});

	it("binds a track's input from a grid clip's pad in the Edit mode and in the Launch mode", _ {
		Play p;
		p.layout();
		p.edit_mode();
		p.hold(ButtonId::Learn).down(p.grid_x(1), p.grid_y(1));
		note(p, 5, 65);
		p.up(p.grid_x(1), p.grid_y(1));
		expect(bound(input_of(p, 1))).not_().to_be_null();
		p.launch_mode();
		p.down(p.grid_x(2), p.grid_y(2));
		note(p, 6, 66);
		p.up(p.grid_x(2), p.grid_y(2)).release(ButtonId::Learn);
		expect(bound(input_of(p, 2))).not_().to_be_null();
		expect(bound(mute_of(p, 2))).to_be_null();
	});

	it("binds a section's launch from the grid's section pad in the Launch mode", _ {
		Play p;
		p.layout();
		p.launch_mode();
		p.hold(ButtonId::Learn).down(16, 7 - 1);
		note(p, 1, 70);
		p.up(16, 7 - 1).release(ButtonId::Learn);
		expect(bound(proj::SectionLaunchTarget{1})).not_().to_be_null();
	});

	it("edits a section's repeats from the grid's section pad in the Edit mode under LEARN, as without it", _ {
		Play p;
		p.layout();
		p.edit_mode();
		p.hold(ButtonId::Learn).down(16, 7 - 1);
		p.turn(EncoderRole::Select, 2);
		p.up(16, 7 - 1).release(ButtonId::Learn);
		expect(bound(proj::SectionLaunchTarget{1})).to_be_null();
	});

	it("opens the audio input selector from a grid audio clip's pad under LEARN", _ {
		Play p;
		p.layout();
		p.launch_mode();
		p.hold(ButtonId::Learn).pad(p.grid_x(7), p.grid_y(7));
		expect(p.ui_over_session()).to_be_true();
	});
});

describe session_learn_menu("scenes/session the song menu's MIDI learn", $ {
	it("enters from an idle session, learning in the Launch mode, and leaves it as the grid's mode was", _ {
		Play p;
		p.layout();
		p.edit_mode();
		expect(p.enter_menu_learn()).to_be_true();
		expect(p.learning()).to_be_true();
		const bool before = p.active(1);
		p.down(p.grid_x(1), p.grid_y(1));
		note(p, 2, 40);
		p.up(p.grid_x(1), p.grid_y(1));
		expect(p.active(1)).to_equal(before);
		expect(bound(mute_of(p, 1))).not_().to_be_null();
		p.scene().exit_midi_learn();
		expect(p.learning()).to_be_false();
		p.pad(p.grid_x(1), p.grid_y(1));
		expect(p.entering_clip()).to_be_true();
	});

	it("refuses to enter while a clip is held", _ {
		Play p;
		p.down(3, 2);
		expect(p.enter_menu_learn()).to_be_false();
		expect(p.learning()).to_be_false();
		p.up(3, 2);
	});

	it("learns a clip's launch from a status pad in the rows, and a section's from a section pad", _ {
		Play p;
		expect(p.enter_menu_learn()).to_be_true();
		p.down(16, 3);
		note(p, 1, 50);
		p.up(16, 3);
		p.down(17, 0);
		note(p, 1, 51);
		p.up(17, 0);
		expect(bound(mute_of(p, 3))).not_().to_be_null();
		expect(bound(proj::SectionLaunchTarget{static_cast<uint8_t>(p.section(0))})).not_().to_be_null();
		p.scene().exit_midi_learn();
	});

	it("learns a clip's launch, not its track's input, from a grid clip's pad", _ {
		Play p;
		p.layout();
		expect(p.enter_menu_learn()).to_be_true();
		p.down(p.grid_x(0), p.grid_y(0));
		note(p, 1, 52);
		p.up(p.grid_x(0), p.grid_y(0));
		expect(bound(mute_of(p, 0))).not_().to_be_null();
		expect(bound(input_of(p, 0))).to_be_null();
		p.scene().exit_midi_learn();
	});

	it("keeps the layout through SESSION and SELECT while learning", _ {
		Play p;
		expect(p.enter_menu_learn()).to_be_true();
		p.layout();
		expect(p.grid_layout()).to_be_false();
		p.scene().exit_midi_learn();
	});

	it("still scrolls the grid and the rows while the menu's learn is up", _ {
		Play p;
		p.layout();
		expect(p.enter_menu_learn()).to_be_true();
		p.turn(EncoderRole::Vertical, -1);
		expect(p.grid_scroll_y()).to_equal(1);
		p.scene().exit_midi_learn();
		p.layout(-1);
		expect(p.enter_menu_learn()).to_be_true();
		const int32_t scroll = p.rows_scroll();
		p.turn(EncoderRole::Vertical, -1);
		expect(p.rows_scroll()).to_equal(scroll - 1);
		p.scene().exit_midi_learn();
	});

	it("opens the audio input selector from an audio clip's main pad, the menu's learn staying up", _ {
		Play p;
		expect(p.enter_menu_learn()).to_be_true();
		p.pad(3, 7);
		expect(p.ui_over_session()).to_be_true();
		expect(p.learning()).to_be_true();
		p.scene().exit_midi_learn();
	});

	it("leaves the mode again at exit: a second exit changes nothing", _ {
		Play p;
		expect(p.enter_menu_learn()).to_be_true();
		p.scene().exit_midi_learn();
		const std::string before = p.digest();
		p.scene().exit_midi_learn();
		expect(p.digest()).to_equal(before);
		expect(p.idle()).to_be_true();
	});
});

describe session_macros("scenes/session the song menu's macros", $ {
	it("selects a slot from the sidebar, a second press on it clearing the selection", _ {
		Play p;
		p.scene().enter_macros_config();
		expect(p.grid_layout()).to_be_true();
		expect(p.scene().selected_macro().has_value()).to_be_false();
		p.pad(16, 2);
		expect(p.scene().selected_macro().value_or(255)).to_equal(static_cast<uint8_t>(2));
		p.pad(16, 4);
		expect(p.scene().selected_macro().value_or(255)).to_equal(static_cast<uint8_t>(4));
		p.pad(16, 4);
		expect(p.scene().selected_macro().has_value()).to_be_false();
		p.scene().exit_macros_config();
	});

	it("assigns the selected slot to the clip of the first pad pressed, and a second press of that pad steps its kind", _ {
		Play p;
		p.scene().enter_macros_config();
		p.pad(16, 2);
		p.pad(p.grid_x(1), p.grid_y(1));
		const auto slot_now = [] { return currentSong->project.session_macros.get()->slots[2]; };
		expect(static_cast<int>(slot_now().kind)).to_equal(static_cast<int>(proj::SessionMacroKind::CLIP_LAUNCH));
		expect(slot_now().clip_id.value_or(0)).to_equal(p.clip(1)->id());
		expect(static_cast<int>(slot_now().section)).to_equal(p.section(1));
		p.pad(p.grid_x(1), p.grid_y(1));
		expect(static_cast<int>(slot_now().kind)).to_equal(static_cast<int>(proj::SessionMacroKind::OUTPUT_CYCLE));
		p.pad(p.grid_x(1), p.grid_y(1));
		expect(static_cast<int>(slot_now().kind)).to_equal(static_cast<int>(proj::SessionMacroKind::SECTION));
		p.pad(p.grid_x(1), p.grid_y(1));
		expect(static_cast<int>(slot_now().kind)).to_equal(static_cast<int>(proj::SessionMacroKind::NO_MACRO));
		p.pad(p.grid_x(1), p.grid_y(1));
		expect(static_cast<int>(slot_now().kind)).to_equal(static_cast<int>(proj::SessionMacroKind::CLIP_LAUNCH));
		p.scene().exit_macros_config();
	});

	it("assigns another clip to the slot when a different pad is pressed, as a new first press", _ {
		Play p;
		p.scene().enter_macros_config();
		p.pad(16, 0);
		p.pad(p.grid_x(1), p.grid_y(1));
		p.pad(p.grid_x(3), p.grid_y(3));
		const auto& slot = currentSong->project.session_macros.get()->slots[0];
		expect(slot.clip_id.value_or(0)).to_equal(p.clip(3)->id());
		expect(static_cast<int>(slot.kind)).to_equal(static_cast<int>(proj::SessionMacroKind::CLIP_LAUNCH));
		p.scene().exit_macros_config();
	});

	it("assigns nothing from a pad with no clip, nor with no slot selected", _ {
		Play p;
		p.scene().enter_macros_config();
		p.pad(p.grid_x(1), p.grid_y(1));
		for (const auto& m : currentSong->project.session_macros.get()->slots) {
			expect(static_cast<int>(m.kind)).to_equal(static_cast<int>(proj::SessionMacroKind::NO_MACRO));
		}
		p.pad(16, 1);
		p.pad(15, 0);
		for (const auto& m : currentSong->project.session_macros.get()->slots) {
			expect(static_cast<int>(m.kind)).to_equal(static_cast<int>(proj::SessionMacroKind::NO_MACRO));
		}
		p.scene().exit_macros_config();
	});

	it("goes back to the layout it was in, the Launch and Edit modes as they were", _ {
		Play p;
		p.scene().enter_macros_config();
		expect(p.grid_layout()).to_be_true();
		p.scene().exit_macros_config();
		expect(p.grid_layout()).to_be_false();
		expect(p.idle()).to_be_true();
		Play q;
		q.layout();
		q.scene().enter_macros_config();
		q.scene().exit_macros_config();
		expect(q.grid_layout()).to_be_true();
	});
});
// clang-format on

DELUGE_SPEC(session_behaviour_learn_spec, session_learn_held, session_learn_menu, session_macros)
