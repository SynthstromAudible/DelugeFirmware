/// @file
/// @brief The host's keyboard ports (`ClipNotes`, `ClipEdits`, `KeyboardFacts`) on the app's own song: what each call
///        does to the song, its instrument and the undo log.

#include "definitions_cxx.hpp"
#include "gui/ui/shell_guest_services.h"
#include "gui/ui/shell_host/clip_edits.h"
#include "gui/ui/shell_host/clip_notes.h"
#include "gui/ui/shell_host/keyboard_facts.h"
#include "io/midi/midi_device_manager.h"
#include "model/action/action.h"
#include "model/action/action_logger.h"
#include "model/clip/instrument_clip.h"
#include "model/drum/drum.h"
#include "model/instrument/kit.h"
#include "model/instrument/melodic_instrument.h"
#include "model/instrument/midi_instrument.h"
#include "model/model_stack.h"
#include "model/settings/runtime_feature_settings.h"
#include "model/song/song.h"
#include "processing/sound/sound_drum.h"
#include "project/clip_address.h"
#include "project/keyboard_state.h"
#include "project/lane_write_scope.h"
#include "project/track_kind.h"
#include "support/feature_setting.h"
#include "support/midi_live_group.h"
#include "support/row_playing.h"
#include "support/song_fixture.h"
#include "ui/scenes/bind/ports/clip_edits.h"
#include "ui/scenes/bind/ports/clip_notes.h"

#include <cstdint>
#include <optional>

#include "definitions_cxx.hpp"
#include "project/clip_address.h"
#include "project/keyboard_state.h"
#include "project/track_kind.h"
#include "ui/scenes/bind/ports/clip_edits.h"
#include "ui/scenes/bind/ports/clip_notes.h"
#include "ui/scenes/bind/ports/keyboard_facts.h"

#include <cstdint>
#include <optional>
#include <span>

#include "support/spec_main.h"

import deluge.music.core;

#include "cppspec.hpp"

namespace spec = deluge::ui::scenes::spec;
namespace host = deluge::gui::shell_host;
using deluge::ui::scenes::bind::NoteOnCause;
using deluge::ui::scenes::bind::PadNote;

namespace {

/// @brief A fresh synth (or kit) song, current, its clip active on its instrument and current, the undo log empty.
spec::SongFixture fresh(bool kit = false) {
	actionLogger.deleteAllLogs();
	spec::SongFixture f = kit ? spec::make_kit_song() : spec::make_synth_song();
	if (kit) {
		(void)spec::add_drum<SoundDrum>(f);
	}
	spec::make_current(f.song);
	f.song->setCurrentClip(f.clip);
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
	(void)f.instrument->setActiveClip(setupModelStackWithTimelineCounter(memory, f.song, f.clip), PgmChangeSend::NEVER);
	return f;
}

int32_t undo_steps() {
	int32_t n = 0;
	for (const Action* a = actionLogger.firstAction[BEFORE]; a != nullptr; a = a->nextAction) {
		n++;
	}
	return n;
}

deluge::project::ClipAddress address(const spec::SongFixture& f) {
	return {.clip_id = f.clip->id()};
}

} // namespace

// clang-format off
describe keyboard_ports("the host's keyboard ports", $ {
	it("reads the clip on screen: its instrument, key and rows", _ {
		spec::SongFixture f = fresh();
		const auto clip = host::keyboard_facts().current();
		expect(clip.has_value()).to_equal(true);
		expect(clip->clip == address(f)).to_equal(true);
		expect(clip->kind == deluge::project::TrackKind::SYNTH).to_equal(true);
		expect(clip->active_on_instrument).to_equal(true);
		spec::SongFixture k = fresh(true);
		expect(host::keyboard_facts().current()->kind == deluge::project::TrackKind::KIT).to_equal(true);
		expect(host::keyboard_facts().current()->kit_rows).to_equal(1);
	});

	it("keeps a keyboard state written through the edits and reads it back", _ {
		spec::SongFixture f = fresh();
		deluge::project::KeyboardState state = *host::keyboard_facts().keyboard_state(address(f));
		state.layout = deluge::project::KeyboardLayout::Piano;
		state.piano.scroll_offset = 5;
		state.columns.right = deluge::project::KeyboardColumn::Chord;
		const int32_t undo_before = undo_steps();
		host::clip_edits().set_keyboard_state(address(f), state);
		expect(*host::keyboard_facts().keyboard_state(address(f)) == state).to_equal(true);
		expect(undo_steps()).to_equal(undo_before);
	});

	it("enters and leaves scale mode through the scale edits (an empty clip moves no notes, so files no step)", _ {
		spec::SongFixture f = fresh();
		{
			const deluge::project::LaneWriteScope seed{deluge::project::LaneWrite::Fresh}; // the spec's seed
			f.clip->set_in_scale_mode(false);
		}
		expect(host::clip_edits().enter_scale_mode(address(f), deluge::ui::scenes::bind::ScaleEntry::scene_on(std::nullopt))).to_equal(deluge::ui::scenes::bind::ScaleOutcome{.ran = true});
		expect(f.clip->in_scale_mode()).to_equal(true);
		expect(undo_steps()).to_equal(0);
		expect(host::clip_edits().exit_scale_mode(address(f), deluge::ui::scenes::bind::ScalePresentation::Scene)).to_equal(true);
		expect(f.clip->in_scale_mode()).to_equal(false);
	});

	it("moves the song's key", _ {
		spec::SongFixture f = fresh();
		expect(host::clip_edits().change_root_note(address(f), 5)).to_equal(true);
		expect(static_cast<int>(f.song->project.scale.key.root % 12)).to_equal(5);
	});

	it("plays a melodic pad note on the instrument and ends it", _ {
		spec::SongFixture f = fresh();
		auto& m = *static_cast<MelodicInstrument*>(f.instrument);
		const PadNote note{.clip = address(f), .note = 60};
		expect(host::clip_notes().note_on(note, 100, {}, NoteOnCause::SolePress).sounded).to_be_true();
		expect(m.notesAuditioned.contains(60)).to_equal(true);
		host::clip_notes().note_off(note);
		expect(m.notesAuditioned.contains(60)).to_equal(false);
	});

	it("does not sound a pad whose row plays its sequence", _ {
		spec::SongFixture f = fresh();
		alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
		NoteRow* row =
		    f.clip->getOrCreateNoteRowForYNote(60, setupModelStackWithTimelineCounter(memory, f.song, f.clip))
		        ->getNoteRow();
		deluge::ui::scenes::spec::row_playing::player_of(*f.clip, *row).set_sounding(true);
		expect(host::clip_notes().note_on({.clip = address(f), .note = 60}, 100, {}, NoteOnCause::Press).sounded)
		    .to_be_false();
		expect(static_cast<MelodicInstrument*>(f.instrument)->notesAuditioned.contains(60)).to_equal(false);
	});

	it("lights a note incoming MIDI plays, and bumps the highlights", _ {
		spec::SongFixture f = fresh();
		deluge::gui::ui::installUiReceivers();
		spec::FeatureSetting on{RuntimeFeatureSettingType::HighlightIncomingNotes, RuntimeFeatureStateToggle::On};
		const uint32_t before = host::keyboard_facts().highlights_generation();
		alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
		bool thru = false;
		static_cast<MelodicInstrument*>(f.instrument)
		    ->receivedNote(setupModelStackWithTimelineCounter(memory, f.song, f.clip), deluge::test::group_of(MIDIDeviceManager::dinMIDIPorts),
		                   true, 0, MIDIMatchType::CHANNEL, 62, 90, false, &thru);
		expect(static_cast<int>(host::keyboard_facts().highlighted_notes()[62])).to_equal(90);
		expect(host::keyboard_facts().highlights_generation()).to_be_greater_than(before);
		static_cast<MelodicInstrument*>(f.instrument)
		    ->receivedNote(setupModelStackWithTimelineCounter(memory, f.song, f.clip), deluge::test::group_of(MIDIDeviceManager::dinMIDIPorts),
		                   false, 0, MIDIMatchType::CHANNEL, 62, 0, false, &thru);
		expect(static_cast<int>(host::keyboard_facts().highlighted_notes()[62])).to_equal(0);
	});

	it("lights the pad a norns grid's note sets, on the MIDI clip's channel in the norns layout", _ {
		actionLogger.deleteAllLogs();
		spec::SongFixture f = spec::make_midi_song();
		spec::make_current(f.song);
		f.song->setCurrentClip(f.clip);
		alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
		(void)f.instrument->setActiveClip(setupModelStackWithTimelineCounter(memory, f.song, f.clip), PgmChangeSend::NEVER);
		deluge::gui::ui::installUiReceivers();
		auto& midi = *static_cast<MIDIInstrument*>(f.instrument);
		{
			const deluge::project::LaneWriteScope seed{deluge::project::LaneWrite::Fresh}; // the spec's seed
			midi.setChannel(15);
		}
		f.clip->keyboardState.layout = deluge::project::KeyboardLayout::Norns;
		f.clip->onKeyboardScreen = true;
		const uint32_t before = host::keyboard_facts().highlights_generation();
		bool thru = false;
		midi.offerReceivedNote(setupModelStackWithTimelineCounter(memory, f.song, f.clip),
		                       deluge::test::group_of(MIDIDeviceManager::dinMIDIPorts), true, 15, 40, 70, false, &thru);
		expect(static_cast<int>(host::keyboard_facts().norns_notes()[40])).to_equal(70);
		expect(host::keyboard_facts().highlights_generation()).to_be_greater_than(before);
		midi.offerReceivedNote(setupModelStackWithTimelineCounter(memory, f.song, f.clip),
		                       deluge::test::group_of(MIDIDeviceManager::dinMIDIPorts), false, 15, 40, 0, false, &thru);
		expect(static_cast<int>(host::keyboard_facts().norns_notes()[40])).to_equal(0);
		f.clip->onKeyboardScreen = false;
	});

	it("gives no tick square while the song is not recording", _ {
		spec::SongFixture f = fresh();
		expect(static_cast<int>(host::keyboard_facts().recording_tick_square().x)).to_equal(255);
	});
});
// clang-format on

DELUGE_SPEC(keyboard_ports_spec, keyboard_ports)
