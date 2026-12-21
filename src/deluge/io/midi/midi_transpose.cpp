#include "midi_transpose.h"
#include "base/notify/dirty_set.h"
#include "definitions_cxx.hpp"
#include "gui/ui/ui.h"
#include "gui/views/arranger_root.h"
#include "gui/views/session_root.h"
#include "memory/heaps.h"
#include "model/action/action_logger.h"
#include "model/clip/instrument_clip.h"
#include "model/clip/scale_mode.h"
#include "model/edits/change_scale.h"
#include "model/edits/reversible_edit.h"
#include "model/edits/scale_change_request.h"
#include "model/edits/set_clip_scale_mode.h"
#include "model/instrument/non_audio_instrument.h"
#include "model/song/song.h"
#include "modulation/action/action_type.h"
#include "playback/render_requests.h"

import std.compat;
import deluge.music.core;

namespace MIDITranspose {

namespace {
/// A run of MIDI transposes joins one undo step, so a transpose clip playing for minutes is one UNDO and cannot push
/// the user's edits out of the history; anything else the user does starts a new step.
constexpr deluge::edits::StepOpening kTransposeStep{.type = ActionType::MIDI_TRANSPOSE,
                                                    .addition = ActionAddition::ALLOWED};
} // namespace

MIDITransposeControlMethod controlMethod;

void doTranspose(bool on, int32_t newNoteOrCC) {
	if (deluge::memory::onRenderTier()) {
		// A sequenced transpose clip plays on the render, which must not allocate: the interaction tier applies it
		deluge::playback::postMidiTranspose(on, newNoteOrCC);
		return;
	}
	bool doRender = false;

	if (on) {
		if (!currentSong->hasBeenTransposed) {
			/* First transpose event in a new song snaps to nearest octave */
			currentSong->transposeOffset =
			    (currentSong->project.scale.key.root - newNoteOrCC) / deluge::music::kStepsPerOctave;
			if (currentSong->project.scale.key.root < newNoteOrCC) {
				if (abs((currentSong->project.scale.key.root - newNoteOrCC) % deluge::music::kStepsPerOctave) > 6) {
					currentSong->transposeOffset -= 1;
				}
			}
			currentSong->transposeOffset = deluge::music::octave_steps(currentSong->transposeOffset);
			currentSong->hasBeenTransposed = true;
		}

		int32_t semitones;
		semitones = (newNoteOrCC + currentSong->transposeOffset) - currentSong->project.scale.key.root;

		if (controlMethod == MIDITransposeControlMethod::INKEY) {

			if (const std::optional<uint8_t> degree = currentSong->project.scale.key.degree_of(newNoteOrCC)) {
				const auto octaves = static_cast<int8_t>(deluge::music::octave_of(semitones));
				const int32_t steps = (octaves * currentSong->project.scale.key.mode.count()) + *degree;

				(void)deluge::edits::change_scale(
				    *currentSong, deluge::edits::scale::Transpose{.amount = steps, .chromatic = false}, kTransposeStep);

				doRender = true;
			}
		}
		else {
			(void)deluge::edits::change_scale(
			    *currentSong, deluge::edits::scale::Transpose{.amount = semitones, .chromatic = true}, kTransposeStep);

			doRender = true;
		}
		if (doRender) {
			RootUI* rootUI = getRootUI();
			// (a song load takes every UI down: there is no root then, and nothing on screen to redraw)
			if (rootUI != nullptr && rootUI->getUIContextType() == UIType::INSTRUMENT_CLIP) {
				switch (rootUI->getUIType()) {
				case UIType::KEYBOARD_SCREEN:
					deluge::base::notify::raise(deluge::base::notify::Dirty::GridMain);
					break;
				case UIType::INSTRUMENT_CLIP:
					deluge::base::notify::raise(deluge::base::notify::Dirty::GridMain);
					deluge::base::notify::raise(deluge::base::notify::Dirty::GridSidebar);
					break;
				case UIType::AUTOMATION:
					deluge::base::notify::raise(deluge::base::notify::Dirty::GridSidebar);
					break;
				default:
				    // fallthrough for everything else -- to many UIs to list explicitly
				    ;
				}
			}
		}
	}
	else {
		// off events tracked, in future can track
		// held notes in a chord.
	}

	UI* currentUI = getCurrentUI();
	bool isOLEDSessionView = (currentUI == &sessionView || arrangerIs(currentUI));
	if (isOLEDSessionView) {
		// The root note the song or arranger view last showed (legacy's `SessionView::lastDisplayedRootNote`).
		static int16_t lastDisplayedRootNote = 0;
		if (currentSong->project.scale.key.root != lastDisplayedRootNote) {
			currentSong->displayCurrentRootNoteAndScaleName();
			lastDisplayedRootNote = static_cast<int16_t>(currentSong->project.scale.key.root);
		}
	}
}

void exitScaleModeForMIDITransposeClips() {
	if (actionLogger.reverting()) {
		return; // an undo brought the clip's scale mode back: the view's focus coming back inside it leaves it so
	}
	if (currentUIMode == UI_MODE_NONE && getRootUI()->getUIContextType() == UIType::INSTRUMENT_CLIP) {
		InstrumentClip* clip = getCurrentInstrumentClip();

		if (clip != nullptr) {
			if (clip->output->type == OutputType::MIDI_OUT
			    && MIDITranspose::controlMethod == MIDITransposeControlMethod::CHROMATIC
			    && ((NonAudioInstrument*)clip->output)->getChannel() == MIDI_CHANNEL_TRANSPOSE) {
				(void)deluge::edits::leave_scale_mode(*currentSong, *clip);
				deluge::base::notify::raise(deluge::base::notify::Dirty::NoteRows);
			}
		}
	}
}

} // namespace MIDITranspose
