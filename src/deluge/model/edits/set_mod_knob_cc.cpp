#include "model/edits/set_mod_knob_cc.h"

#include "base/error.h"
#include "definitions_cxx.hpp"
#include "model/edits/edit.h"
#include "model/edits/reversible_edit.h"
#include "model/edits/setting_step.h"
#include "model/instrument/midi_instrument.h"
#include "model/song/song.h"
import std.compat;

namespace deluge::edits {

Error SetModKnobCC::apply(Context& ctx) {
	Output* output = ctx.song.outputForId(track_.output_id);
	if (output == nullptr || output->type != OutputType::MIDI_OUT || output->doc() == nullptr) {
		return Error::UNSPECIFIED;
	}
	auto& midi = *static_cast<MIDIInstrument*>(output);
	if (knob_ >= midi.modKnobCCAssignments.size()) {
		return Error::UNSPECIFIED;
	}
	midi.markEdited(); // the track now saves its knobs, and its record holds every one
	output->writeDoc()->mod_knob_ccs.write(knob_) = cc_;
	midi.modKnobCCAssignments[knob_] = MIDIInstrument::engineCcOf(cc_);
	return Error::NONE;
}

bool modKnobCCFor(project::TrackAddress track, uint8_t knob, project::ModKnobCc cc,
                  const std::optional<StepOpening>& step) {
	if (currentSong == nullptr) {
		return false;
	}
	Context ctx{*currentSong, currentSong->project};
	SetModKnobCC edit{track, knob, cc};
	return deluge::edits::apply(ctx, edit, step) == Error::NONE;
}

} // namespace deluge::edits
