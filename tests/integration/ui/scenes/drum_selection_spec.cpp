/// @file
/// @brief A kit's MIDI row select: the kit posts the drum MIDI input played (`Kit::post_midi_selection`) and the UI
///        selects it at its notify drain (`shell_host::apply_midi_drum_selections`), through the one drum-selection
///        body the clip grid uses.

#include "support/clip_note_rig.h"
#include "support/instrument_clip_rig.h"
#include "support/midi_live_group.h"
#include "support/note_edit_rig.h"

#include "gui/ui/notify_drain.h"
#include "gui/ui/shell_host/drum_selection.h"
#include "io/midi/midi_device_manager.h"
#include "io/midi/midi_engine.h"
#include "model/clip/instrument_clip.h"
#include "model/instrument/kit.h"
#include "model/model_stack.h"
#include "model/note/note_row.h"
#include "model/song/song.h"
#include "processing/sound/sound_drum.h"

#include "cppspec.hpp"

#include "support/spec_main.h"

namespace diff = deluge::ui::test::differential;
namespace ne = deluge::ui::test::note_edit;
namespace cn = deluge::ui::test::clip_note;
namespace ic = deluge::ui::test::instrument_clip;

namespace {

/// @brief The kit of the current clip.
[[nodiscard]] Kit& current_kit() {
	return *static_cast<Kit*>(currentSong->getCurrentClip()->output);
}

/// @brief A drum of the current kit's clip other than the selected one.
[[nodiscard]] Drum* unselected_drum() {
	auto* clip = static_cast<InstrumentClip*>(currentSong->getCurrentClip());
	for (NoteRow& row : clip->noteRows) {
		if (row.drum != nullptr && row.drum != current_kit().selected_drum()) {
			return row.drum;
		}
	}
	return nullptr;
}

/// @brief A MIDI note-on for @p drum, as the kit's MIDI input receives it.
void midi_note_for(Drum& drum) {
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
	ModelStackWithTimelineCounter* stack =
	    setupModelStackWithTimelineCounter(memory, currentSong, currentSong->getCurrentClip());
	bool thru = false;
	current_kit().receivedNoteForDrum(stack, deluge::test::group_of(MIDIDeviceManager::dinMIDIPorts), true, 0, 0, 100,
	                                  false, &thru, &drum);
}

/// @brief The kit-row-select setting as the spec found it, put back when it ends.
struct SelectKitRowGuard {
	bool saved = midiEngine.midiSelectKitRow;
	~SelectKitRowGuard() { midiEngine.midiSelectKitRow = saved; }
};

/// @brief The kit song with the clip view open.
struct KitView {
	ne::Rig rig{ne::SongKind::KIT};
	cn::LiveSide live{rig};
	KitView() {
		ic::configure(rig, ic::SongKind::KIT, false);
		live.enter();
	}
};

} // namespace

// clang-format off
describe drum_selection("gui/ui/shell_host the kit's MIDI row select, posted and applied at the drain", $ {
	it("selects the drum a MIDI note played at the next drain, not before", _ {
		const SelectKitRowGuard guard;
		midiEngine.midiSelectKitRow = true;
		KitView kit_view;
		Drum* const drum = unselected_drum();
		expect(drum).not_().to_equal(static_cast<Drum*>(nullptr), "a drum not selected");
		Drum* const before = current_kit().selected_drum();
		midi_note_for(*drum);
		expect(current_kit().selected_drum()).to_equal(before, "posted, not yet applied");
		drain_notifications();
		expect(current_kit().selected_drum()).to_equal(drum, "applied at the drain");
	});

	it("leaves the selection alone with kit-row select off", _ {
		const SelectKitRowGuard guard;
		midiEngine.midiSelectKitRow = false;
		KitView kit_view;
		Drum* const drum = unselected_drum();
		Drum* const before = current_kit().selected_drum();
		midi_note_for(*drum);
		drain_notifications();
		expect(current_kit().selected_drum()).to_equal(before);
	});

	it("applies the latest of several posts", _ {
		KitView kit_view;
		Kit& kit = current_kit();
		Drum* const first = unselected_drum();
		Drum* const last = kit.selected_drum();
		kit.post_midi_selection(first);
		kit.post_midi_selection(last);
		deluge::gui::shell_host::apply_midi_drum_selections();
		expect(kit.selected_drum()).to_equal(last);
		expect(kit.take_midi_selection()).to_equal(static_cast<Drum*>(nullptr), "the post is taken");
	});

	it("applies no post naming a drum the kit no longer holds", _ {
		KitView kit_view;
		Kit& kit = current_kit();
		Drum* const before = kit.selected_drum();
		SoundDrum gone;
		kit.post_midi_selection(&gone);
		deluge::gui::shell_host::apply_midi_drum_selections();
		expect(kit.selected_drum()).to_equal(before);
	});
});
// clang-format on

DELUGE_SPEC(drum_selection_spec, drum_selection)
