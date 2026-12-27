/// @file
/// @brief The host's `TrackAudition`: a track auditioned from its arrangement row, by its id. The arranger's audition
///        pad and its landings call the same functions, so each has one copy.

#include "ports/track_audition.h"
#include "definitions_cxx.hpp"
#include "extern.h"
#include "model/clip/instrument_clip.h"
#include "model/drum/drum.h"
#include "model/instrument/kit.h"
#include "model/instrument/melodic_instrument.h"
#include "model/lane_owner.h"
#include "model/model_stack.h"
#include "model/note/note_row.h"
#include "model/output.h"
#include "model/song/song.h"
#include "playback/playback_handler.h"
#include "ports/arrangement_rows.h"
#include "ports/board.h"
#include "ports/knob_focus.h"
#include "ports/view.h"
#include "processing/sound/sound_drum.h"
#include "project/topology/ids.h"
#include "ui/scenes/bind/ports/track_audition.h"
#include "ui/shell/gesture.h"

import std.compat;
import deluge.base.text.ascii;
import deluge.music.core;
import deluge.base.numeric.divide;

namespace deluge::ports {

namespace {

/// The octave a melodic track's audition note sounds in: the key's root, as MIDI note 60 up.
constexpr int32_t kAuditionOctaveBase = 60;

/// @brief The note a melodic track auditions: the song key's root in the octave from middle C.
int32_t audition_note() {
	return static_cast<int32_t>(base::numeric::divide(currentSong->project.scale.key.root + 120, 12).remainder)
	       + kAuditionOctaveBase;
}

/// @brief The drum @p kit auditions. With an active clip: its row for a sound drum named SNAR with its own params,
///        else the selected drum when the clip has a row for it, else the clip's first row's drum (none for a row with
///        no drum, or no rows). With none: the drum named SNAR, else the selected drum, else the kit's first.
::Drum* audition_drum(::Kit& kit) {
	auto* const clip = static_cast<::InstrumentClip*>(kit.getActiveClip());
	if (clip == nullptr) {
		if (::Drum* const snare = kit.getDrumFromName("SNAR")) {
			return snare;
		}
		return kit.selected_drum() != nullptr ? kit.selected_drum() : kit.drum_at(0);
	}
	for (::NoteRow& row : clip->noteRows) {
		if (row.drum != nullptr && row.drum->type == DrumType::SOUND
		    && row.paramManager.containsAnyMainParamCollections()
		    && base::text::caseless_equal(static_cast<::SoundDrum*>(row.drum)->name(), "SNAR")) {
			return row.drum;
		}
	}
	if (kit.selected_drum() != nullptr && clip->getNoteRowForDrum(kit.selected_drum()) != nullptr) {
		return kit.selected_drum();
	}
	return clip->noteRows.empty() ? nullptr : clip->noteRows[0].drum;
}

/// @brief @p output's audition note ended: a kit's audition drum, a melodic track's root note; nothing for audio.
void end_audition_of(::Output& output) {
	if (output.type == OutputType::AUDIO) {
		return;
	}
	if (output.type == OutputType::KIT) {
		auto& kit = static_cast<::Kit&>(output);
		if (::Drum* const drum = audition_drum(kit); drum != nullptr && drum->lane()) {
			kit.audition_off(*currentSong, static_cast<::InstrumentClip*>(kit.getActiveClip()), *drum->lane());
		}
		return;
	}
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
	ModelStack* const stack = setupModelStackWithSong(memory, currentSong);
	static_cast<::MelodicInstrument&>(output).endAuditioningForNote(stack, audition_note());
}

class HostTrackAudition final : public ::deluge::ui::scenes::bind::TrackAudition {
public:
	void begin_audition(project::TrackId track) override { begin_track_audition(track); }
	void end_audition(project::TrackId track) override { end_track_audition(track); }
	void point_knobs(project::TrackId track) override { point_knobs_at_track(track); }
	[[nodiscard]] bool knobs_stuttering() const override {
		return deluge::ports::view::held(deluge::ui::shell::Gesture::Stuttering);
	}
	void end_knobs_stutter() override {
		// Only a stutter the knobs hold ends.
		if (deluge::ports::view::held(deluge::ui::shell::Gesture::Stuttering)) {
			deluge::ports::end_knobs_stutter();
		}
	}
};

} // namespace

void begin_track_audition(project::TrackId track) {
	::Output* const output = output_for(track);
	if (output == nullptr || output->type == OutputType::AUDIO || playbackHandler.playbackState != 0
	    || deluge::ports::board::shift()) {
		return;
	}
	auto& instrument = static_cast<::Instrument&>(*output);
	if (output->type == OutputType::KIT) {
		auto& kit = static_cast<::Kit&>(instrument);
		if (::Drum* const drum = audition_drum(kit); drum != nullptr && drum->lane()) {
			kit.audition_on(*currentSong, static_cast<::InstrumentClip*>(kit.getActiveClip()), *drum->lane(),
			                kit.defaultVelocity, zeroMPEValues);
		}
		return;
	}
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
	ModelStack* const stack = setupModelStackWithSong(memory, currentSong);
	static_cast<::MelodicInstrument&>(instrument)
	    .beginAuditioningForNote(stack, audition_note(), instrument.defaultVelocity, zeroMPEValues);
}

void end_track_audition(project::TrackId track) {
	if (::Output* const output = output_for(track); output != nullptr && playbackHandler.playbackState == 0) {
		end_audition_of(*output);
	}
}

void end_track_audition_even_while_playing(project::TrackId track) {
	if (::Output* const output = output_for(track)) {
		end_audition_of(*output);
	}
}

void point_knobs_at_track(project::TrackId track) {
	::Output* const output = output_for(track);
	if (output == nullptr) {
		return;
	}
	if (output->getActiveClip() != nullptr) {
		deluge::ports::focus_knobs_on(output->getActiveClip());
	}
	else {
		deluge::ports::focus_knobs_on(model::owner_of(*output));
	}
}

::deluge::ui::scenes::bind::TrackAudition& track_audition() {
	static constinit HostTrackAudition audition;
	return audition;
}

} // namespace deluge::ports
