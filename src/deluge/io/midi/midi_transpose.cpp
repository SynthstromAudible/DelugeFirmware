#include "midi_transpose.h"
#include "gui/ui/ui.h"
#include "gui/views/arranger_view.h"
#include "gui/views/instrument_clip_view.h"
#include "gui/views/session_view.h"
#include "hid/display/display.h"
#include "midi_device.h"
#include "model/clip/instrument_clip.h"
#include "model/instrument/non_audio_instrument.h"
#include "model/song/song.h"
#include "util/notify.h"

namespace MIDITranspose {

MIDITransposeControlMethod controlMethod;

void doTranspose(bool on, int32_t newNoteOrCC) {
	bool doRender = false;

	if (on) {
		if (!currentSong->hasBeenTransposed) {
			/* First transpose event in a new song snaps to nearest octave */
			currentSong->transposeOffset = (currentSong->project.scale.key.rootNote - newNoteOrCC) / 12;
			if (currentSong->project.scale.key.rootNote < newNoteOrCC) {
				if (abs((currentSong->project.scale.key.rootNote - newNoteOrCC) % 12) > 6) {
					currentSong->transposeOffset -= 1;
				}
			}
			currentSong->transposeOffset *= 12;
			currentSong->hasBeenTransposed = true;
		}

		int32_t semitones;
		semitones = (newNoteOrCC + currentSong->transposeOffset) - currentSong->project.scale.key.rootNote;

		if (controlMethod == MIDITransposeControlMethod::INKEY) {

			int8_t degree = currentSong->project.scale.key.degreeOf(newNoteOrCC);
			if (degree >= 0) {
				int8_t octaves;
				if (semitones < 0) {
					octaves = ((semitones + 1) / 12) - 1;
				}
				else {
					octaves = (semitones / 12);
				}
				int32_t steps = octaves * currentSong->project.scale.key.modeNotes.count() + degree;

				currentSong->transposeAllScaleModeClips(steps, false);

				doRender = true;
			}
		}
		else {
			currentSong->transposeAllScaleModeClips(semitones, true);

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
	bool isOLEDSessionView = (currentUI == &sessionView || currentUI == &arrangerView);
	if (isOLEDSessionView) {
		if (currentSong->project.scale.key.rootNote != sessionView.lastDisplayedRootNote) {
			currentSong->displayCurrentRootNoteAndScaleName();
			sessionView.lastDisplayedRootNote = currentSong->project.scale.key.rootNote;
		}
	}
}

void exitScaleModeForMIDITransposeClips() {
	if (currentUIMode == UI_MODE_NONE && getRootUI()->getUIContextType() == UIType::INSTRUMENT_CLIP) {
		InstrumentClip* clip = getCurrentInstrumentClip();

		if (clip != nullptr) {
			if (clip->output->type == OutputType::MIDI_OUT
			    && MIDITranspose::controlMethod == MIDITransposeControlMethod::CHROMATIC
			    && ((NonAudioInstrument*)clip->output)->getChannel() == MIDI_CHANNEL_TRANSPOSE) {
				instrumentClipView.exitScaleMode();
				clip->inScaleMode = false;
			}
		}
	}
}

} // namespace MIDITranspose
