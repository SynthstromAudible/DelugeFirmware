/// @file
/// @brief An instrument clip into and out of scale mode, and the key's root moved under it.

#include "model/clip/scale_mode.h"

#include "base/notify/dirty_set.h"
#include "board_layout.hpp"
#include "definitions_cxx.hpp"
#include "io/midi/midi_transpose.h"
#include "model/clip/instrument_clip.h"
#include "model/edits/change_scale.h"
#include "model/edits/scale_change_request.h"
#include "model/instrument/non_audio_instrument.h"
#include "model/song/song.h"
#include "music/pitch.h"
#include "project/clip_address.h"
#include "util/notify.h"
#include <cstdint>
#include <optional>

namespace deluge::model {

int32_t exit_scale_mode(InstrumentClip& clip, Song& song) {
	// The pitch at the row the exit keeps still: the lowest root note on screen, else the bottom row's.
	int32_t adjust = clip.getYNoteFromYVisual(clip.yScroll + 1, &song) - 1 - clip.yScroll;
	for (int32_t y = 0; y < kDisplayHeight; ++y) {
		const int32_t pitch = clip.getYNoteFromYDisplay(y, &song);
		if (deluge::music::same_pitch_class(static_cast<int16_t>(song.project.scale.key.root),
		                                    static_cast<int16_t>(pitch))) {
			adjust = pitch - y - clip.yScroll;
			break;
		}
	}
	clip.inScaleMode = false;
	clip.deleteOldDrumNames();
	clip.yScroll += adjust;
	deluge::base::notify::raise(deluge::base::notify::Dirty::RowColours);
	return adjust;
}

bool scale_mode_refused(const InstrumentClip& clip) {
	return clip.output->type == OutputType::MIDI_OUT
	       && MIDITranspose::controlMethod == MIDITransposeControlMethod::CHROMATIC
	       && static_cast<const NonAudioInstrument*>(clip.output)->getChannel() == MIDI_CHANNEL_TRANSPOSE;
}

int32_t enter_scale_mode(InstrumentClip& clip, Song& song, int32_t root, std::optional<int32_t> pin_row) {
	if (!pin_row) {
		// The lowest row showing the root (in any octave) stays put, else row 2.
		for (int32_t y = 0; y < kDisplayHeight && !pin_row; ++y) {
			if (deluge::music::same_pitch_class(static_cast<int16_t>(root),
			                                    static_cast<int16_t>(clip.getYNoteFromYDisplay(y, &song)))) {
				pin_row = y;
			}
		}
	}
	const int32_t row = pin_row.value_or(2);
	const int32_t pitch = clip.getYNoteFromYDisplay(row, &song);
	(void)deluge::edits::change_scale(
	    song, deluge::edits::scale::EnterScaleMode{.clip = {.clip_id = clip.id()}, .root = static_cast<int16_t>(root)});
	clip.deleteOldDrumNames();
	return clip.getYVisualFromYNote(pitch, &song) - row;
}

int32_t change_root_note(InstrumentClip& clip, Song& song, int32_t root, int32_t pin_row) {
	const int32_t visual = pin_row + clip.yScroll;
	const int32_t pitch = clip.getYNoteFromYVisual(visual, &song);
	(void)deluge::edits::change_scale(
	    song, deluge::edits::scale::ChangeRoot{.root = static_cast<int16_t>(root),
	                                           .clip_keeping_scroll = project::ClipAddress{.clip_id = clip.id()}});
	const int32_t change = clip.getYVisualFromYNote(pitch, &song) - visual;
	clip.yScroll += change;
	return change;
}

} // namespace deluge::model
