#include "model/edits/bend_range_for.h"

#include "definitions_cxx.hpp"
#include "model/clip/instrument_clip.h"
#include "model/edits/setting_edit.h"
#include "model/note/note_row.h"
#include "model/output.h"
#include <cstdint>

namespace deluge::edits {

void bendRangeFor(::Output& output, ::InstrumentClip* clip, ::NoteRow* row, int32_t which, int32_t semitones) {
	const auto value = deluge::serialization::Value::make_integer(semitones);
	if (clip == nullptr) {
		// A kit bends by its rows and an audio track not at all: only a melodic track holds ranges of its own
		if (output.type != OutputType::KIT && output.type != OutputType::AUDIO) {
			trackSettingFor(output, which == BEND_RANGE_MAIN ? "bendRange" : "bendRangeMPE", value);
		}
	}
	else if (row == nullptr) {
		clipValueSettingFor(*clip, which == BEND_RANGE_MAIN ? "bendRange" : "bendRangeMPE", value);
	}
	else if (which == BEND_RANGE_FINGER_LEVEL) {
		noteRowSettingFor(*row, *clip, "bendRange", value);
	}
}

} // namespace deluge::edits
