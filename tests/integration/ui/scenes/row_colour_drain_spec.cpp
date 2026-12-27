/// @file
/// @brief Row colours as the model's fact: a scale change, its undo and a row's colour shift raise `Dirty::RowColours`,
///        and its drain fires the device hook that follows a colour change once, however many raised it. And after an
///        undo the clip view draws each row of an undone kit row drag in its own colour.

#include "definitions_cxx.hpp"
#include "gui/ui/root_ui.h"
#include "io/midi/learned_midi.h"
#include "libdeluge/midi_io.h"
#include "model/edits/scale_change_request.h"
#include "project/note_params.h"
#include "support/clip_note_rig.h"
#include "support/held_gestures.h"
#include "support/instrument_clip_rig.h"
#include "support/note_edit_rig.h"
#include "support/scene_steps.h"

#include "base/notify/dirty_set.h"
#include "gui/ui/legacy_ui_modes.h"
#include "gui/ui/notify_drain.h"
#include "gui/ui/ui.h"
#include "gui/views/instrument_clip_root.h"
#include "integration/scenarios/support/usb_midi_capture.h"
#include "io/midi/device_specific/specific_midi_device.h"
#include "io/midi/usb_endpoints.h"
#include "model/action/action_logger.h"
#include "model/clip/instrument_clip.h"
#include "model/clip/row_colours.h"
#include "model/edits/change_scale.h"
#include "model/instrument/melodic_instrument.h"
#include "model/model_stack.h"
#include "model/note/note_row.h"
#include "model/project_bridge/row_stack.h"
#include "model/song/song.h"
#include "ports/note_row_edits.h"

#include <cstdint>
#include <optional>

#include "ui/scenes/root_kinds.h"
#include "ui/shell/gesture.h"
#include "ui/shell/profile.h"
#include "ui/widgets/core/input.h"

#include "definitions_cxx.hpp"
#include "project/note_params.h"

#include "cppspec.hpp"
#include "support/spec_main.h"

namespace diff = deluge::ui::test::differential;
namespace ne = deluge::ui::test::note_edit;
namespace cn = deluge::ui::test::clip_note;
namespace ic = deluge::ui::test::instrument_clip;
namespace notify = deluge::base::notify;
using deluge::model::row_colour_hook_count;
using deluge::ui::shell::ButtonId;
using deluge::ui::widgets::core::EncoderRole;

namespace {

/// @brief The synth song on the clip view, nothing pending.
struct OnClipView {
	ne::Rig rig{ne::SongKind::SYNTH};
	cn::LiveSide live{rig};
	OnClipView() {
		ic::configure(rig, ic::SongKind::SYNTH, false);
		live.enter();
		(void)notify::dirty().drain();
	}
};

/// @brief Drain what is pending and apply it as the main loop does.
/// @return Whether the drain held `Dirty::RowColours`.
bool drain_row_colours() {
	const notify::DirtySet d = notify::dirty().drain();
	apply_drained_facts(d);
	return d.has(notify::Dirty::RowColours);
}

/// @brief The address of the note row the rig's notes are on.
deluge::project::RowAddress note_row() {
	auto& clip = *static_cast<InstrumentClip*>(currentSong->getCurrentClip());
	NoteRow* row = clip.getNoteRowOnScreen(ne::kNoteRows[0], currentSong);
	return *deluge::bridge::address_of(clip, *row);
}

/// @brief A Lumi Keys on the USB connection, learned to the current clip's instrument; what is sent it is kept.
struct LumiLearnedToClip {
	deluge::scenarios::usb_midi::SysexLoopback lumi{"Lumi", 5};
	MelodicInstrument* instrument = nullptr;
	LearnedMIDI saved;

	LumiLearnedToClip() {
		lumi.endpoint_.set_identity("Lumi", 0x2af4, 0xe00);
		deluge_host_usb_midi_attach(true);
		deluge::midi::usb_endpoints().poll(); // the computer's connection is seen, so a send can go
		lumi.attach();
		instrument =
		    static_cast<MelodicInstrument*>(static_cast<InstrumentClip*>(currentSong->getCurrentClip())->output);
		saved = instrument->midiInput;
		instrument->midiInput.channelOrZone = 0;
		instrument->midiInput.cable = &lumi.device;
	}
	LumiLearnedToClip(const LumiLearnedToClip&) = delete;
	LumiLearnedToClip& operator=(const LumiLearnedToClip&) = delete;
	~LumiLearnedToClip() { instrument->midiInput = saved; }

	/// @return The colour messages the recolour hook sends with @p follows.
	std::vector<std::string> recolour(bool follows) {
		lumi.collect();
		lumi.history.clear();
		callSpecificDeviceHook(lumi.device, SpecificDeviceHook::HOOK_ON_RECALCULATE_COLOUR, follows);
		lumi.collect();
		return lumi.history;
	}
};

} // namespace

// clang-format off
describe row_colour_drain("gui/ui row colours, the model's fact and the hook that follows it", $ {
	it("raises the fact for a root change and for its undo, the drain firing the hook once each", _ {
		OnClipView on;
		const uint32_t before = row_colour_hook_count();
		expect(deluge::edits::change_scale(*currentSong, deluge::edits::scale::ChangeRoot{.root = 2})).to_equal(Error::NONE);
		expect(row_colour_hook_count()).to_equal(before);
		expect(drain_row_colours()).to_be_true("the root change raised the fact");
		expect(row_colour_hook_count()).to_equal(before + 1);
		actionLogger.undo();
		expect(drain_row_colours()).to_be_true("the undo raised the fact");
		expect(row_colour_hook_count()).to_equal(before + 2);
	});

	it("sends a Lumi the learned clip's colours when they follow the clip, and black when they do not", _ {
		OnClipView on;
		LumiLearnedToClip learned;
		const std::vector<std::string> colours = learned.recolour(true);
		const std::vector<std::string> black = learned.recolour(false);
		expect(colours.size()).to_equal(size_t{2});
		expect(black.size()).to_equal(size_t{2});
		expect(colours).not_().to_equal(black);
		learned.instrument->midiInput.cable = nullptr;
		expect(learned.recolour(true)).to_equal(black);
	});

	it("takes the colours to follow the clip with no mode set, in learn, and with a clip pressed in the song view, and not in other modes", _ {
		OnClipView on;
		const deluge::ui::shell::Gestures saved = deluge::ui::scenes::spec::staged();
		deluge::ui::scenes::spec::stage({});
		expect(static_cast<int>(deluge::gui::ui::device_colours_follow_clip())).to_equal(1);
		deluge::ui::scenes::spec::stage({deluge::ui::shell::Gesture::MidiLearn});
		expect(static_cast<int>(deluge::gui::ui::device_colours_follow_clip())).to_equal(1);
		deluge::ui::scenes::spec::stage({});
		expect(static_cast<int>(deluge::gui::ui::device_colours_follow_clip())).to_equal(1);
		deluge::ui::scenes::spec::stage({deluge::ui::shell::Gesture::ClipTransition});
		expect(static_cast<int>(deluge::gui::ui::device_colours_follow_clip())).to_equal(0);
		expect(static_cast<int>(coloursFollowClipNow())).to_equal(0, "a hook fired outside the UI asks the same");
		deluge::ui::scenes::spec::stage(saved);
	});

	it("raises the fact for a row's colour shift, firing the hook only at the drain", _ {
		OnClipView on;
		const uint32_t before = row_colour_hook_count();
		expect(deluge::ports::shift_row_colour(note_row(), 1).has_value()).to_be_true("the row shifts");
		expect(row_colour_hook_count()).to_equal(before);
		expect(drain_row_colours()).to_be_true("the shift raised the fact");
		expect(row_colour_hook_count()).to_equal(before + 1);
	});

	it("fires the hook once for a drain however many changes raised the fact", _ {
		OnClipView on;
		const uint32_t before = row_colour_hook_count();
		expect(deluge::edits::change_scale(*currentSong, deluge::edits::scale::ChangeRoot{.root = 5})).to_equal(Error::NONE);
		(void)deluge::ports::shift_row_colour(note_row(), 3);
		expect(drain_row_colours()).to_be_true("the changes raised the fact");
		expect(row_colour_hook_count()).to_equal(before + 1);
	});

	it("draws an undone kit row drag in the colours its rows' pitches have, with no recalculation of its own", _ {
		ne::Rig rig{ne::SongKind::SYNTH};
		ic::configure(rig, ic::SongKind::KIT, false);
		cn::LiveSide live{rig};
		live.enter();
		uint32_t at = diff::kFirstFrameMs;
		const auto play = [&](const cn::Steps& steps) {
			for (const diff::Step& step : steps.s) {
				at += 1;
				live.feed(step, at);
				at += step.wait_ms;
			}
			return live.frame(at);
		};
		const cn::Rows k = cn::rows_of(cn::SongKind::KIT);
		const diff::Frame before = play(cn::Steps{}.idle(100));
		const diff::Frame dragged = play(cn::Steps{}
		                                     .down(17, k.r0)
		                                     .down(16, k.r0)
		                                     .turn(EncoderRole::Vertical, 1)
		                                     .up(16, k.r0)
		                                     .up(17, k.r0)
		                                     .idle(200));
		expect(diff::describe_pads(dragged)).not_().to_equal(diff::describe_pads(before), "the drag moves rows");
		const diff::Frame undone = play(cn::Steps{}.back().idle(500));
		// The same rows drawn again from colours worked out afresh.
		deluge::base::notify::raise(deluge::base::notify::Dirty::RowColours);
		uiNeedsRendering(root_view_if(deluge::ui::scenes::root_kind::kInstrumentClip));
		const diff::Frame fresh = play(cn::Steps{}.idle(100));
		expect(diff::describe_pads(undone)).to_equal(diff::describe_pads(fresh));
	});
});
// clang-format on

DELUGE_SPEC(row_colour_drain_spec, row_colour_drain)
