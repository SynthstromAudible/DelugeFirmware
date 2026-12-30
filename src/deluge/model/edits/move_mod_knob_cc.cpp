#include "model/edits/move_mod_knob_cc.h"

#include "base/error.h"
#include "definitions_cxx.hpp"
#include "model/action/action.h"
#include "model/action/action_logger.h"
#include "model/edits/edit.h"
#include "model/edits/recording.h"
#include "model/edits/reversible_edit.h"
#include "model/instrument/midi_instrument.h"
#include "model/song/song.h"
#include "modulation/action/action_type.h"

import std.compat;
import deluge.project.transaction;

namespace deluge::edits {

Error MoveModKnobCC::apply(Context& ctx) {
	Output* output = ctx.song.outputForId(track_.output_id);
	if (output == nullptr || output->type != OutputType::MIDI_OUT || output->doc() == nullptr) {
		return Error::UNSPECIFIED;
	}
	auto& midi = *static_cast<MIDIInstrument*>(output);
	if (knob_ >= midi.modKnobCCAssignments.size()) {
		return Error::UNSPECIFIED;
	}
	// A knob that sends nothing stays so: legacy's move reports it as it is.
	if (midi.modKnobCCAssignments[knob_] >= CC_NUMBER_NONE) {
		moved_to_ = midi.modKnobCCAssignments[knob_];
		return Error::NONE;
	}
	if (midi.moveKnobCCAutomation(knob_, offset_, ctx.song, /*move=*/false) < 0) {
		return Error::UNSPECIFIED; // no free CC: nothing moves, no undo step
	}
	// One undo step (P5-4a2c3b3, decision 6): every clip's lane move (their records join it), and the output record's
	// versions either side, which undo the knob's assignment field by field
	Action* action = actionLogger.getNewAction(ActionType::MISC, ActionAddition::NOT_ALLOWED);
	const auto move = [&] {
		const int32_t moved = [&] {
			const ParamStoresShield lane_moves{ctx.model}; // each clip's move records its own way back
			return midi.moveKnobCCAutomation(knob_, offset_, ctx.song);
		}();
		if (moved < 0) {
			return Error::UNSPECIFIED;
		}
		midi.markEdited(); // its record holds every knob
		output->writeDoc()->mod_knob_ccs.write(knob_) = MIDIInstrument::modKnobCcOf(static_cast<int8_t>(moved));
		moved_to_ = moved;
		return Error::NONE;
	};
	if (action == nullptr) {
		return move();
	}
	project::Transaction transaction{ctx.model};
	const Error error = [&] {
		const RecordInto recording = RecordInto::nested(transaction);
		const InTransaction in{ctx, &transaction};
		return move();
	}();
	if (error != Error::NONE) {
		return error;
	}
	record_pairs(*action, ctx.song, transaction.take());
	actionLogger.closeAction(ActionType::MISC);
	return Error::NONE;
}

std::optional<int32_t> moveModKnobCCFor(project::TrackAddress track, uint8_t knob, int32_t offset) {
	if (currentSong == nullptr) {
		return std::nullopt;
	}
	Context ctx{*currentSong, currentSong->project};
	MoveModKnobCC edit{track, knob, offset};
	if (deluge::edits::apply(ctx, edit) != Error::NONE) {
		return std::nullopt;
	}
	return edit.moved_to();
}

} // namespace deluge::edits
