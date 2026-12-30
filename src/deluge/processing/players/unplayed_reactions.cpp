#include "processing/players/unplayed_reactions.h"

#include "definitions_cxx.hpp"
#include "model/clip/instrument_clip.h"
#include "model/drum/drum.h"
#include "model/instrument/expression_receiver.h"
#include "model/instrument/melodic_instrument.h"
#include "model/instrument/midi_instrument.h"
#include "model/lane_owner.h"
#include "model/note/note_row.h"
#include "model/project_bridge/lane_target.h"
#include "model/song/song.h"
#include "modulation/params/param_manager.h"
#include "processing/players/reaction_counts.h"
#include "processing/players/set_kind.h"
#include "processing/sound/sound.h"
import std.compat;

namespace deluge::players {

void ccReaction(Song& song, MIDIInstrument& instrument, int32_t key, int32_t old_value, int32_t new_value) {
	if (song.isOutputActiveInArrangement(&instrument)) {
		instrument.ccValueChanged(key, old_value, new_value);
	}
}

void expressionReaction(InstrumentClip& clip, std::optional<RowTarget> row, int32_t key, int32_t old_value,
                        int32_t new_value) {
	// As model::expressionReceiverOf(): a kit's row tells its drum, any other clip its instrument
	const bool kit = clip.output->type == OutputType::KIT;
	const model::ExpressionReceiver receiver =
	    kit ? model::ExpressionReceiver{.drum = row ? row->drum : nullptr}
		    : model::ExpressionReceiver{.melodic = static_cast<MelodicInstrument*>(clip.output)};
	if (receiver.drum != nullptr) {
		if (old_value != new_value) {
			DELUGE_COUNT_REACTION(expression);
			receiver.drum->polyphonicExpressionEventOnChannelOrNote(new_value, key, row->y, MIDICharacteristic::Note);
		}
	}
	else if (receiver.melodic != nullptr && receiver.melodic->expressionChangeMatters(old_value, new_value, key)) {
		if (row) {
			DELUGE_COUNT_REACTION(expression);
			receiver.melodic->polyphonicExpressionEventOnChannelOrNote(new_value, key, row->y,
			                                                           MIDICharacteristic::Note);
		}
		else {
			DELUGE_COUNT_REACTION(expression);
			receiver.melodic->monophonicExpressionEvent(new_value, key);
		}
	}
}

void reactUnplayed(const bridge::LaneTarget& lane, SetKind kind, int32_t key, int32_t old_value, int32_t new_value,
                   bool automated) {
	// The clip whose set this is plays on its output (or the set has no clip): as the managers' notifies gated
	const bool clipActive = lane.timeline == nullptr || static_cast<Clip*>(lane.timeline)->isActiveOnOutput();
	switch (kind) {
	case SetKind::PATCHED:
	case SetKind::CABLES:
	case SetKind::ARP:
		if (clipActive) {
			model::sound_of(lane.owner)
			    .reactToValueChange(kind, key, old_value, new_value, *lane.engine_manager, automated,
				                    [&](void* memory) { return bridge::owner_stack_of(lane, memory); });
		}
		break;
	case SetKind::EXPRESSION:
		if (clipActive) {
			const std::optional<RowTarget> row =
			    lane.note_row != nullptr
			        ? std::optional{RowTarget{.drum = lane.note_row->drum, .y = lane.note_row->heard_y()}}
			        : std::nullopt;
			expressionReaction(*static_cast<InstrumentClip*>(lane.timeline), row, key, old_value, new_value);
		}
		break;
	case SetKind::CCS:
		ccReaction(*lane.song, *static_cast<MIDIInstrument*>(std::get<NonAudioInstrument*>(lane.owner)), key, old_value,
		           new_value);
		break;
	case SetKind::UNPATCHED:
		break;
	}
}

} // namespace deluge::players
