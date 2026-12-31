/*
 * Copyright © 2026 Synthstrom Audible Limited
 *
 * This file is part of The Synthstrom Audible Deluge Firmware.
 *
 * The Synthstrom Audible Deluge Firmware is free software: you can redistribute it and/or modify it under the
 * terms of the GNU General Public License as published by the Free Software Foundation,
 * either version 3 of the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY;
 * without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along with this program.
 * If not, see <https://www.gnu.org/licenses/>.
 */

/// @file
/// @brief A MIDI clip's CC lanes as model edits by address (P5-4a2c3b3): a write makes its CC in the model's sorted
/// list, recorded in the write's undo step; a look-up makes nothing; the collection follows the list.

#include "app/hosts.h"
#include "definitions_cxx.hpp"
#include "integration/scenarios/drivers/driver.h"
#include "model/action/action_logger.h"
#include "model/clip/instrument_clip.h"
#include "model/consequence/consequence.h"
#include "model/consequence/consequence_edit.h"
#include "model/edits/cable_model.h"
#include "model/edits/edit.h"
#include "model/edits/instance_edits.h"
#include "model/edits/midi_cc_model.h"
#include "model/edits/move_mod_knob_cc.h"
#include "model/edits/record_pairs.h"
#include "model/edits/reversible_edit.h"
#include "model/edits/set_mod_knob_cc.h"
#include "model/edits/set_param_value.h"
#include "model/instrument/midi_instrument.h"
#include "model/model_stack.h"
#include "model/project_bridge/param_projection.h"
#include "model/project_bridge/param_stack.h"
#include "model/song/clip_iterators.h"
#include "model/song/song.h"
#include "modulation/automation/lane_ops.h"
#include "modulation/midi/midi_param_collection.h"
#include "modulation/params/lane_publication.h"
#include "modulation/params/param.h"
#include "modulation/params/param_manager.h"
#include "modulation/patch/patch_cable_set.h"
#include "playback/playback_handler.h"
#include "ports/session_root.h"
#include "processing/players/playing_value.h"
#include "project/automation_codec.h"
#include "project/capture_stores.h"
#include "project/doc_output.h"
#include "project/interpolation.h"
#include "project/lane_write_scope.h"
#include "project/owner_key.h"
#include "project/param_address.h"
#include "project/param_automation.h"
#include "project/param_codec.h"
#include "project/param_edit.h"
#include "project/param_layers.h"
#include "project/param_node.h"
#include "project/setting_group.h"
#include "project/unrecorded.h"
#include "project/while_recording.h"
#include "storage/document_format.h"
#include "storage/storage_manager.h"
#include "support/cable_invariant.h"
#include "support/cc_invariant.h"
#include "support/lane_stacks.h"
#include "support/learned_fixture.h"
#include "support/song_fixture.h"
#include "support/song_load.h"

#include "support/current_song.h"
#include "support/lane_values.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "ui/scenes/root_kinds.h"

#include "cppspec.hpp"

import deluge.instruments.classic.patch;

using namespace deluge::ui::scenes;
using deluge::edits::SetParamValue;
using deluge::project::OwnerId;
using deluge::project::ParamAddress;
using deluge::project::ParamSpace;
namespace params = deluge::modulation::params;

namespace {

ParamAddress clip_owner(const InstrumentClip& clip) {
	return {.owner = OwnerId::clip(clip.id())};
}

ParamAddress cc_at(const InstrumentClip& clip, uint32_t cc) {
	return {.owner = OwnerId::clip(clip.id()), .space = ParamSpace::MIDI_CC, .id = {cc}};
}

/// A knob's write of @p value at @p address.
bool turn(::Song& song, const ParamAddress& address, int32_t value) {
	deluge::edits::Context ctx{song, song.project};
	SetParamValue write{address, value, deluge::project::WhileRecording::Record, 0, 0, SetParamValue::Resolve::WRITE};
	return deluge::edits::apply(ctx, write) == Error::NONE;
}

/// The value at @p address, where it resolves without making anything.
std::optional<int32_t> value_at(::Song& song, const ParamAddress& address) {
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
	ModelStackWithAutoParam* stack = deluge::test::param_stack_at(song, address, memory);
	return stack != nullptr ? std::optional{deluge::players::shownValue(*stack)} : std::nullopt;
}

/// The CCs of the model list @p clip's collection reads, in order.
std::vector<uint8_t> listed(::Song& song, const InstrumentClip& clip) {
	std::vector<uint8_t> ccs;
	for (const deluge::project::DocMidiParam& entry : deluge::edits::midi_ccs::list_at(song, clip_owner(clip))) {
		ccs.push_back(entry.cc);
	}
	return ccs;
}

MIDIParamCollection& ccs_of(InstrumentClip& clip) {
	return *clip.paramManager.getMIDIParamCollection();
}

bool follows(::Song& song, InstrumentClip& clip) {
	return deluge::test::ccs_follow_list(ccs_of(clip), deluge::edits::midi_ccs::list_at(song, clip_owner(clip)));
}

/// A MIDI track and its one session clip, added to @p f's song.
InstrumentClip* add_midi_track(spec::SongFixture& f) {
	InstrumentClip* clip = spec::detail::make_session_clip(f.song);
	ParamManagerForTimeline params;
	params.setupMIDI();
	auto* midi = static_cast<MIDIInstrument*>(StorageManager::createNewInstrument(OutputType::MIDI_OUT, &params));
	spec::detail::attach(f.song, clip, midi, params);
	return clip;
}

/// A pre-V2.0 song: a MIDI clip whose knob 0 sends CC 74 with two interpolated nodes, as V1 interpolated CCs.
constexpr std::string_view kPreV2MidiSong = R"(<?xml version="1.0" encoding="UTF-8"?>
<song firmwareVersion="1.2.0" earliestCompatibleFirmware="1.2.0" timePerTimerTick="229" timerTickFraction="-1342177280" inputTickMagnitude="2">
	<instruments>
	</instruments>
	<sessionClips>
		<instrumentClip instrumentPresetSlot="3" instrumentPresetSubSlot="-1" length="384" colourOffset="0">
			<modKnobs>
				<modKnob cc="74" value="0x200000000000000000000000400000008000006000000000800000C0" />
				<modKnob cc="none" />
			</modKnobs>
		</instrumentClip>
	</sessionClips>
</song>
)";

/// The CC 74 lane that song saves with, as next 084ae6b8e (before the fix-up moved to the bind) saved it: the two
/// ramps made into the steps V2.0 plays.
constexpr std::string_view kPreV2SavedLane =
    "0x200000000000000000000000020000008000000304000000800000060600000080000009080000008000000C0A0000"
    "008000000F0C000000800000120E000000800000151000000080000018120000008000001B140000008000001E160000"
    "008000002118000000800000241A000000800000271C0000008000002A1E0000008000002D2000000080000030220000"
    "008000003324000000800000362600000080000039280000008000003C2A0000008000003F2C000000800000422E0000"
    "00800000453000000080000048320000008000004B340000008000004E360000008000005138000000800000543A0000"
    "00800000573C0000008000005A3E0000008000005D40000000800000603E000000800000633C000000800000663A0000"
    "0080000069380000008000006C360000008000006F3400000080000072320000008000007530000000800000782E0000"
    "008000007B2C0000008000007E2A0000008000008128000000800000842600000080000087240000008000008A220000"
    "008000008D20000000800000901E000000800000931C000000800000961A00000080000099180000008000009C160000"
    "008000009F14000000800000A212000000800000A510000000800000A80E000000800000AB0C000000800000AE0A0000"
    "00800000B108000000800000B406000000800000B704000000800000BA02000000800000BD00000000800000C0";

const deluge::instruments::classic::patch::CableRecord kCutoff{
    PatchSource::Random, deluge::instruments::classic::patch::CableTarget::param(params::LOCAL_LPF_FREQ),
    deluge::instruments::classic::patch::CablePolarity::Bipolar};

using deluge::project::ModKnobCc;

/// A MIDI track's three clips (its session clip, a second session clip and an arrangement-only clip), its knob 0 on
/// @p cc, and each clip automating @p cc over its first half.
struct KnobRig {
	spec::SongFixture f = spec::make_midi_song();
	MIDIInstrument* midi = static_cast<MIDIInstrument*>(f.instrument);
	InstrumentClip* second = nullptr;
	InstrumentClip* arranged = nullptr;

	explicit KnobRig(int32_t cc) {
		deluge::test::make_current(f.song);
		second = spec::detail::make_session_clip(f.song);
		{
			ParamManagerForTimeline params;
			params.setupMIDI();
			second->setAudioInstrument(midi, f.song, true, &params);
		}
		arranged = spec::detail::place<InstrumentClip>(*f.song);
		arranged->setLoopLength(f.clip->loopLength());
		(void)f.song->live.clips.arrangement_only_clips.insertClipAt(arranged, 0);
		{
			ParamManagerForTimeline params;
			params.setupMIDI();
			arranged->setAudioInstrument(midi, f.song, true, &params);
		}
		arranged->setSection(255);
		deluge::edits::Context ctx{*f.song, f.song->project};
		{
			const deluge::project::LaneWriteScope seed{deluge::project::LaneWrite::Fresh}; // the spec's seed
			(void)deluge::edits::writes::insert(ctx, *midi, arranged, 0, arranged->loopLength());
		}
		(void)deluge::edits::modKnobCCFor(deluge::project::TrackAddress{*midi->id()}, 0,
		                                  MIDIInstrument::modKnobCcOf(static_cast<int8_t>(cc)));
		for (InstrumentClip* clip : clips()) {
			if (const std::optional<deluge::bridge::LaneTarget> lane =
			        midi->learnedLaneFor(*f.song, key(*clip), cc, true);
			    lane && lane->auto_param != nullptr) {
				const deluge::project::LaneWriteScope scope{
				    deluge::project::LaneWrite::Load}; // the clip's seed: no step holds it
				deluge::automation::set_value_possibly_for_region(*lane, 1 << 28, 0, clip->loopLength() / 2,
				                                                  deluge::project::Interpolation::step(),
				                                                  deluge::project::WhileRecording::Record);
			}
		}
		actionLogger.deleteAllLogs();
	}

	[[nodiscard]] std::vector<InstrumentClip*> clips() const { return {f.clip, second, arranged}; }
	static deluge::project::OwnerKey key(const InstrumentClip& clip) { return {.owner = OwnerId::clip(clip.id())}; }
	[[nodiscard]] bool automated(InstrumentClip& clip, int32_t cc) const {
		return midi->doesAutomationExistOnMIDIParam(*f.song, key(clip), cc);
	}
	/// Whether every clip automates @p cc.
	[[nodiscard]] bool all_automate(int32_t cc) const {
		return std::ranges::all_of(clips(), [&](InstrumentClip* clip) { return automated(*clip, cc); });
	}
	/// Whether no clip automates @p cc.
	[[nodiscard]] bool none_automate(int32_t cc) const {
		return std::ranges::none_of(clips(), [&](InstrumentClip* clip) { return automated(*clip, cc); });
	}
	[[nodiscard]] int32_t knob() const { return midi->modKnobCCAssignments[0]; }
	[[nodiscard]] ModKnobCc knob_record() const { return midi->doc()->mod_knob_ccs[0]; }
	[[nodiscard]] std::optional<int32_t> move() const {
		return deluge::edits::moveModKnobCCFor(deluge::project::TrackAddress{*midi->id()}, 0, 1);
	}
	/// Whether every clip's collection follows its list.
	[[nodiscard]] bool all_follow() const {
		return std::ranges::all_of(clips(), [&](InstrumentClip* clip) { return follows(*f.song, *clip); });
	}
};
/// @return How many of @p step's records hold an Edit's own way back rather than record pairs (as a structure delta
///         did): none, where the step holds what it changed as versions.
std::size_t inverses_in(const Action* step) {
	std::size_t count = 0;
	for (const Consequence* c = step != nullptr ? step->firstConsequence : nullptr; c != nullptr; c = c->next) {
		const deluge::edits::ReversibleEdit* inverse =
		    c->type == Consequence::CONSEQUENCE_EDIT ? static_cast<const ConsequenceEdit*>(c)->inverse() : nullptr;
		count += inverse == nullptr || inverse->merge_key() != deluge::edits::MergeKey::RECORD_PAIRS ? 1 : 0;
	}
	return count;
}

/// @return Whether @p step's lane pair of @p address holds a lane before the step, or none where no pair holds it.
std::optional<bool> held_before(const Action* step, const ParamAddress& address) {
	for (const Consequence* c = step != nullptr ? step->firstConsequence : nullptr; c != nullptr; c = c->next) {
		if (c->type != Consequence::CONSEQUENCE_EDIT) {
			continue;
		}
		const auto* pairs =
		    dynamic_cast<const deluge::edits::RecordPairs*>(static_cast<const ConsequenceEdit*>(c)->inverse());
		if (pairs == nullptr) {
			continue;
		}
		for (const auto& pair : pairs->pairs().of<deluge::project::ParamLaneRecords>()) {
			if (pair.key == address) {
				return static_cast<bool>(pair.before);
			}
		}
	}
	return std::nullopt;
}

} // namespace

describe midi_cc_model(
    "a MIDI clip's CC lanes as model edits", $ {
	    it(
	        "makes a written CC in the model, sorted by CC", _ {
		        spec::SongFixture f = spec::make_midi_song();
		        expect(turn(*f.song, cc_at(*f.clip, 74), 1 << 28)).to_equal(true);
		        expect(turn(*f.song, cc_at(*f.clip, 10), 1 << 27)).to_equal(true);
		        expect(listed(*f.song, *f.clip)).to_equal(std::vector<uint8_t>{10, 74});
		        deluge::modulation::publishDirtyLanes(true);
		        expect(follows(*f.song, *f.clip)).to_equal(true);
		        expect(f.song->pendingStructure.empty()).to_equal(true);
	        });

	    it(
	        "takes back the write and its CC in one undo, and brings both back in one redo", _ {
		        spec::SongFixture f = spec::make_midi_song();
		        deluge::app::change_root(
		            deluge::ui::scenes::root_kind::kSession); // an undo step opens only with a view as the current UI
		        actionLogger.deleteAllLogs();
		        expect(turn(*f.song, cc_at(*f.clip, 74), 1 << 28)).to_equal(true);
		        expect(actionLogger.revert(BEFORE, false, false)).to_equal(true);
		        expect(listed(*f.song, *f.clip)).to_equal(std::vector<uint8_t>{});
		        expect(ccs_of(*f.clip).params.size()).to_equal(size_t{0});
		        expect(actionLogger.revert(AFTER, false, false)).to_equal(true);
		        expect(listed(*f.song, *f.clip)).to_equal(std::vector<uint8_t>{74});
		        expect(value_at(*f.song, cc_at(*f.clip, 74))).to_equal(std::optional<int32_t>{1 << 28});
		        expect(follows(*f.song, *f.clip)).to_equal(true);
		        actionLogger.deleteAllLogs();
		        deluge::app::take_down_uis();
	        });

	    it(
	        "follows two CCs made in one job at one publish", _ {
		        spec::SongFixture f = spec::make_midi_song();
		        expect(deluge::edits::midi_ccs::ensure(*f.song, clip_owner(*f.clip), 20)).to_equal(true);
		        expect(deluge::edits::midi_ccs::ensure(*f.song, clip_owner(*f.clip), 5)).to_equal(true);
		        expect(deluge::edits::midi_ccs::ensure(*f.song, clip_owner(*f.clip), 20)).to_equal(false);
		        deluge::modulation::publishDirtyLanes(true);
		        expect(listed(*f.song, *f.clip)).to_equal(std::vector<uint8_t>{5, 20});
		        expect(follows(*f.song, *f.clip)).to_equal(true);
	        });

	    it(
	        "makes a display's CC with no undo step", _ {
		        spec::SongFixture f = spec::make_midi_song();
		        deluge::app::change_root(deluge::ui::scenes::root_kind::kSession);
		        actionLogger.deleteAllLogs();
		        expect(deluge::edits::midi_ccs::ensure(*f.song, clip_owner(*f.clip), 40,
				                                       deluge::edits::midi_ccs::Record::No))
		            .to_equal(true);
		        expect(actionLogger.firstAction[BEFORE]).to_be_null();
		        expect(listed(*f.song, *f.clip)).to_equal(std::vector<uint8_t>{40});
		        deluge::app::take_down_uis();
	        });

	    it(
	        "makes nothing for a look-up", _ {
		        spec::SongFixture f = spec::make_midi_song();
		        expect(value_at(*f.song, cc_at(*f.clip, 20)).has_value()).to_equal(false);
		        expect(deluge::bridge::lane_exact_found(*f.song, cc_at(*f.clip, 20)).has_value()).to_equal(false);
		        expect(listed(*f.song, *f.clip)).to_equal(std::vector<uint8_t>{});
		        expect(ccs_of(*f.clip).params.size()).to_equal(size_t{0});
	        });

	    it(
	        "puts a CC made for a track in its active clip's list", _ {
		        spec::SongFixture f = spec::make_midi_song();
		        alignas(ModelStackWithTimelineCounter) char memory[MODEL_STACK_MAX_SIZE];
		        (void)f.instrument->setActiveClip(setupModelStackWithTimelineCounter(memory, f.song, f.clip),
				                                  PgmChangeSend::NEVER);
		        const ParamAddress track{.owner = OwnerId::instrument(*f.instrument->id())};
		        expect(deluge::edits::midi_ccs::ensure(*f.song, track, 30)).to_equal(true);
		        expect(listed(*f.song, *f.clip)).to_equal(std::vector<uint8_t>{30});
		        expect(follows(*f.song, *f.clip)).to_equal(true);
	        });

	    it(
	        "makes no CC for an owner that does not resolve", _ {
		        spec::SongFixture f = spec::make_midi_song();
		        const ParamAddress gone{.owner = OwnerId::clip(f.clip->id() + 1000)};
		        expect(deluge::edits::midi_ccs::ensure(*f.song, gone, 20)).to_equal(false);
		        expect(listed(*f.song, *f.clip)).to_equal(std::vector<uint8_t>{});
		        expect(f.song->pendingStructure.empty()).to_equal(true);
	        });

	    it(
	        "follows a cable and a CC edited in one job at one publish", _ {
		        spec::SongFixture f = spec::make_synth_song();
		        InstrumentClip* midiClip = add_midi_track(f);
		        const ParamAddress synth{.owner = OwnerId::instrument(*f.instrument->id()), .clip_id = f.clip->id()};
		        expect(deluge::edits::cables::add(*f.song, synth, kCutoff).has_value()).to_equal(true);
		        expect(deluge::edits::midi_ccs::ensure(*f.song, clip_owner(*midiClip), 7)).to_equal(true);
		        deluge::modulation::publishDirtyLanes(true);
		        PatchCableSet& set = *f.clip->paramManager.getPatchCableSet();
		        expect(set.getPatchCableIndex(kCutoff.source, kCutoff.target)).not_().to_equal(uint8_t{255});
		        expect(deluge::test::cables_follow_list(set)).to_equal(true);
		        expect(listed(*f.song, *midiClip)).to_equal(std::vector<uint8_t>{7});
		        expect(follows(*f.song, *midiClip)).to_equal(true);
		        expect(f.song->pendingStructure.empty()).to_equal(true);
	        });

	    it(
	        "puts a CC learned on a clip that is not the active one in that clip's list, and its write in one undo", _ {
		        KnobRig rig{20};
		        deluge::app::change_root(
		            deluge::ui::scenes::root_kind::kSession); // an undo step opens only with a view as the current UI
		        actionLogger.deleteAllLogs();
		        // A learned knob's lane on the second session clip, while the first is the active one
		        const std::optional<deluge::bridge::LaneTarget> lane =
		            rig.midi->learnedLaneFor(*rig.f.song, KnobRig::key(*rig.second), 33, true);
		        expect(lane.has_value()).to_equal(true);
		        expect(listed(*rig.f.song, *rig.second)).to_contain(uint8_t{33});
		        expect(listed(*rig.f.song, *rig.f.clip)).not_().to_contain(uint8_t{33});
		        expect(follows(*rig.f.song, *rig.second)).to_equal(true);
		        // A write to a CC the non-active clip lacks makes it there, in the write's step
		        expect(turn(*rig.f.song, cc_at(*rig.second, 34), 1 << 27)).to_equal(true);
		        expect(listed(*rig.f.song, *rig.second)).to_contain(uint8_t{34});
		        expect(actionLogger.revert(BEFORE, false, false)).to_equal(true);
		        expect(listed(*rig.f.song, *rig.second)).not_().to_contain(uint8_t{34});
		        expect(listed(*rig.f.song, *rig.f.clip)).not_().to_contain(uint8_t{34});
		        expect(follows(*rig.f.song, *rig.second)).to_equal(true);
		        actionLogger.deleteAllLogs();
		        deluge::app::take_down_uis();
	        });

	    it(
	        "moves a knob's CC in every clip as one undo step, which undo and redo take whole", _ {
		        spec::learned::RootView root;
		        KnobRig rig{74};
		        expect(rig.all_automate(74)).to_equal(true);
		        const std::optional<int32_t> moved = rig.move();
		        expect(moved).to_equal(std::optional<int32_t>{75});
		        expect(rig.all_automate(75)).to_equal(true);
		        expect(rig.none_automate(74)).to_equal(true);
		        expect(actionLogger.firstAction[BEFORE]).not_().to_be_null();
		        expect(actionLogger.revert(BEFORE, false, false)).to_equal(true);
		        expect(actionLogger.firstAction[BEFORE]).to_be_null(); // one step
		        expect(rig.knob()).to_equal(74);
		        expect(rig.knob_record()).to_equal(ModKnobCc{.kind = ModKnobCc::Kind::NUMBER, .number = 74});
		        expect(rig.all_automate(74)).to_equal(true);
		        expect(rig.none_automate(75)).to_equal(true);
		        expect(listed(*rig.f.song, *rig.f.clip)).to_equal(std::vector<uint8_t>{74});
		        expect(rig.all_follow()).to_equal(true);
		        expect(actionLogger.revert(AFTER, false, false)).to_equal(true);
		        expect(rig.knob()).to_equal(75);
		        expect(rig.knob_record()).to_equal(ModKnobCc{.kind = ModKnobCc::Kind::NUMBER, .number = 75});
		        expect(rig.all_automate(75)).to_equal(true);
		        expect(rig.none_automate(74)).to_equal(true);
		        expect(listed(*rig.f.song, *rig.f.clip)).to_equal(std::vector<uint8_t>{75});
		        expect(rig.all_follow()).to_equal(true);
		        actionLogger.deleteAllLogs();
	        });

	    it(
	        "gives back the lane a knob's move displaced on undo", _ {
		        spec::learned::RootView root;
		        KnobRig rig{74};
		        // CC 75 holds a plain value in the session clip: the move puts 74's automation over it
		        (void)deluge::edits::midi_ccs::ensure(*rig.f.song, clip_owner(*rig.f.clip), 75,
				                                      deluge::edits::midi_ccs::Record::No);
		        {
			        const deluge::project::LaneWriteScope scope{
			            deluge::project::LaneWrite::Load}; // the clip's seed: no step holds it
			        set_base(*ccs_of(*rig.f.clip).docForParam(ccs_of(*rig.f.clip).params.firstAtOrAfter(75)), 0, 1234);
		        }
		        actionLogger.deleteAllLogs();
		        expect(rig.move()).to_equal(std::optional<int32_t>{75});
		        expect(actionLogger.revert(BEFORE, false, false)).to_equal(true);
		        expect(listed(*rig.f.song, *rig.f.clip)).to_equal(std::vector<uint8_t>{74, 75});
		        expect(deluge::players::shownValue(ccs_of(*rig.f.clip), 75)).to_equal(1234);
		        expect(rig.automated(*rig.f.clip, 75)).to_equal(false);
		        expect(rig.automated(*rig.f.clip, 74)).to_equal(true);
		        actionLogger.deleteAllLogs();
	        });

	    it(
	        "undoes a knob's move from a CC onto bend", _ {
		        spec::learned::RootView root;
		        KnobRig rig{119};
		        expect(rig.move()).to_equal(std::optional<int32_t>{CC_NUMBER_PITCH_BEND});
		        expect(rig.all_automate(CC_NUMBER_PITCH_BEND)).to_equal(true);
		        expect(rig.none_automate(119)).to_equal(true);
		        expect(actionLogger.revert(BEFORE, false, false)).to_equal(true);
		        expect(rig.knob()).to_equal(119);
		        expect(rig.all_automate(119)).to_equal(true);
		        expect(rig.none_automate(CC_NUMBER_PITCH_BEND)).to_equal(true);
		        expect(actionLogger.revert(AFTER, false, false)).to_equal(true);
		        expect(rig.all_automate(CC_NUMBER_PITCH_BEND)).to_equal(true);
		        expect(rig.none_automate(119)).to_equal(true);
		        actionLogger.deleteAllLogs();
	        });

	    it(
	        "puts every clip's lane and the knob back on undo of a move made while playing", _ {
		        spec::learned::RootView root;
		        KnobRig rig{74};
		        spec::learned::Transport playing{RecordingMode::OFF};
		        expect(rig.move()).to_equal(std::optional<int32_t>{75});
		        deluge::modulation::publishDirtyLanes(true);
		        expect(actionLogger.revert(BEFORE, false, false)).to_equal(true);
		        deluge::modulation::publishDirtyLanes(true);
		        expect(rig.knob()).to_equal(74);
		        expect(rig.all_automate(74)).to_equal(true);
		        expect(rig.none_automate(75)).to_equal(true);
		        expect(rig.all_follow()).to_equal(true);
		        actionLogger.deleteAllLogs();
	        });

	    it(
	        "takes no undo step for a knob that sends no CC", _ {
		        spec::learned::RootView root;
		        KnobRig rig{74};
		        (void)deluge::edits::modKnobCCFor(deluge::project::TrackAddress{*rig.midi->id()}, 0, ModKnobCc{});
		        actionLogger.deleteAllLogs();
		        (void)rig.move();
		        expect(actionLogger.firstAction[BEFORE]).to_be_null();
	        });

	    it(
	        "fixes a pre-V2.0 song's CC lanes below the expression keys, sorted, and stops there", _ {
		        const auto ramp = [] {
			        deluge::project::DocAutoParam lane;
			        const deluge::project::LaneWriteScope scope{
			            deluge::project::LaneWrite::Fresh}; // a lane nothing else holds
			        for (const auto [pos, value] : {std::pair{0, 0}, std::pair{96, 1 << 30}}) {
				        const int32_t i = *lane.write_nodes().insertSorted(pos);
				        deluge::test::set_value_of_node(lane, i, value);
				        lane.write_nodes()[i].set_interpolated(true);
			        }
			        return lane;
		        };
		        // A lane's nodes, each as its position, value and interpolation.
		        const auto flat = [](const deluge::project::DocAutoParam& lane) {
			        std::vector<int32_t> out;
			        for (const deluge::project::ParamNode& node : deluge::test::resolved_nodes(lane)) {
				        out.insert(out.end(), {node.pos, static_cast<int32_t>(node.value), node.interpolated ? 1 : 0});
			        }
			        return out;
		        };
		        std::vector<deluge::project::DocMidiParam> ccs{{.cc = 10, .param = ramp()},
				                                               {.cc = 74, .param = ramp()},
				                                               {.cc = CC_NUMBER_PITCH_BEND, .param = ramp()}};
		        const deluge::project::LaneWriteScope scope{
		            deluge::project::LaneWrite::Load}; // a file's lanes being read
		        deluge::project::DocAutoParam fixed = ramp();
		        expect(deluge::project::makeInterpolationGoodAgain(deluge::project::LaneFrame{}, fixed, 192, 25))
		            .to_equal(true);
		        expect(deluge::project::fix_pre_v2_cc_lanes(ccs, 192)).to_equal(true);
		        expect(flat(ccs[0].param)).to_equal(flat(fixed));
		        expect(flat(ccs[1].param)).to_equal(flat(fixed));
		        expect(flat(ccs[2].param)).to_equal(flat(ramp()));
		        expect(flat(fixed)).not_().to_equal(flat(ramp())); // the fix changed something to compare
	        });
	    it(
	        "loads a pre-V2.0 MIDI song and saves its CC lane fixed, as the fix-up in the clip read did", _ {
		        Song* song = spec::load_song(kPreV2MidiSong);
		        deluge::test::make_current(song);
		        std::vector<char> buffer(1 << 20);
		        const long length = deluge::scenarios::driver::saveSongCapture(*song, buffer.data(), buffer.size());
		        expect(length).to_be_greater_than(0L);
		        const std::string text(buffer.data(), length > 0 ? static_cast<size_t>(length) : 0);
		        // The save holds the lane as offsets from the track's CC baseline: read back, it plays the steps
		        Song* again = spec::load_song(text, deluge::storage::DocumentFormat::JSON);
		        deluge::test::make_current(again);
		        const auto values = [](const deluge::project::DocAutoParam& lane) {
			        std::vector<int32_t> out;
			        for (const deluge::project::ParamNode& node : deluge::test::resolved_nodes(lane)) {
				        out.insert(out.end(), {node.pos, static_cast<int32_t>(node.value), node.interpolated ? 1 : 0});
			        }
			        return out;
		        };
		        std::vector<int32_t> read;
		        expect(again).not_().to_be_null();
		        for (Clip* clip : again != nullptr ? AllClips::everywhere(again) : AllClips::everywhere(song)) {
			        MIDIParamCollection* midi = clip->paramManager.getMIDIParamCollection();
			        for (const deluge::project::DocMidiParam& cc : midi != nullptr
			                                                           ? deluge::bridge::toDocMidiParams(*midi)
																	   : std::vector<deluge::project::DocMidiParam>{}) {
				        if (cc.cc == 74) {
					        read = values(cc.param);
				        }
			        }
		        }
		        expect(read).to_equal(values(deluge::project::decode_automation(kPreV2SavedLane, 384).value()));
		        deluge::test::make_current(nullptr);
	        });

	    it(
	        "reads a CC lane its clip does not hold as absent", _ {
		        spec::SongFixture f = spec::make_midi_song();
		        const auto live = deluge::project::ParamLaneRecords::live(f.song->project, cc_at(*f.clip, 20));
		        expect(static_cast<bool>(live)).to_equal(false);
	        });

	    it(
	        "drops a CC lane restored to absent, and makes it again restored to a version", _ {
		        spec::SongFixture f = spec::make_midi_song();
		        expect(turn(*f.song, cc_at(*f.clip, 20), 1 << 28)).to_equal(true);
		        const auto version = deluge::project::ParamLaneRecords::live(f.song->project, cc_at(*f.clip, 20));
		        expect(static_cast<bool>(version)).to_equal(true);
		        {
			        const deluge::project::LaneWriteScope scope{deluge::project::LaneWrite::Undo};
			        deluge::project::ParamLaneRecords::restore(f.song->project, cc_at(*f.clip, 20), {},
					                                           deluge::project::kUnrecorded);
		        }
		        expect(listed(*f.song, *f.clip)).to_equal(std::vector<uint8_t>{});
		        {
			        const deluge::project::LaneWriteScope scope{deluge::project::LaneWrite::Undo};
			        deluge::project::ParamLaneRecords::restore(f.song->project, cc_at(*f.clip, 20), version,
					                                           deluge::project::kUnrecorded);
		        }
		        expect(listed(*f.song, *f.clip)).to_equal(std::vector<uint8_t>{20});
		        const deluge::project::DocAutoParam* lane = f.song->project.read_lane(cc_at(*f.clip, 20));
		        expect(lane).not_().to_be_null();
		        expect(lane != nullptr ? lane->clip_offset : -1).to_equal(version->clip_offset);
	        });

	    it(
	        "makes the collection follow a CC lane a restore brings back", _ {
		        spec::SongFixture f = spec::make_midi_song();
		        expect(turn(*f.song, cc_at(*f.clip, 20), 1 << 28)).to_equal(true);
		        const auto version = deluge::project::ParamLaneRecords::live(f.song->project, cc_at(*f.clip, 20));
		        {
			        const deluge::project::LaneWriteScope scope{deluge::project::LaneWrite::Undo};
			        deluge::project::ParamLaneRecords::restore(f.song->project, cc_at(*f.clip, 20), {},
					                                           deluge::project::kUnrecorded);
			        deluge::project::ParamLaneRecords::restore(f.song->project, cc_at(*f.clip, 20), version,
					                                           deluge::project::kUnrecorded);
		        }
		        deluge::modulation::publishDirtyLanes(true);
		        expect(follows(*f.song, *f.clip)).to_equal(true);
		        expect(value_at(*f.song, cc_at(*f.clip, 20))).to_equal(std::optional<int32_t>{1 << 28});
	        });
	    it(
	        "holds a CC a write makes as a lane pair whose before is absent, and no other record", _ {
		        spec::SongFixture f = spec::make_midi_song();
		        deluge::app::change_root(deluge::ui::scenes::root_kind::kSession);
		        actionLogger.deleteAllLogs();
		        expect(turn(*f.song, cc_at(*f.clip, 20), 1 << 28)).to_equal(true);
		        expect(inverses_in(actionLogger.firstAction[BEFORE])).to_equal(size_t{0});
		        expect(held_before(actionLogger.firstAction[BEFORE], cc_at(*f.clip, 20)))
		            .to_equal(std::optional<bool>{false});
		        actionLogger.deleteAllLogs();
		        deluge::app::take_down_uis();
	        });

	    it(
	        "redoes a CC add after a look-up made its lane again, empty", _ {
		        spec::SongFixture f = spec::make_midi_song();
		        deluge::app::change_root(deluge::ui::scenes::root_kind::kSession);
		        actionLogger.deleteAllLogs();
		        expect(turn(*f.song, cc_at(*f.clip, 20), 1 << 28)).to_equal(true);
		        expect(actionLogger.revert(BEFORE, false, false)).to_equal(true);
		        expect(listed(*f.song, *f.clip)).to_equal(std::vector<uint8_t>{});
		        (void)deluge::edits::midi_ccs::ensure(*f.song, clip_owner(*f.clip), 20,
				                                      deluge::edits::midi_ccs::Record::No);
		        expect(listed(*f.song, *f.clip)).to_equal(std::vector<uint8_t>{20});
		        expect(actionLogger.revert(AFTER, false, false)).to_equal(true);
		        expect(value_at(*f.song, cc_at(*f.clip, 20))).to_equal(std::optional<int32_t>{1 << 28});
		        expect(follows(*f.song, *f.clip)).to_equal(true);
		        actionLogger.deleteAllLogs();
		        deluge::app::take_down_uis();
	        });

	    it(
	        "refuses the redo of a CC add whose lane a value no step holds made since", _ {
		        spec::SongFixture f = spec::make_midi_song();
		        deluge::app::change_root(deluge::ui::scenes::root_kind::kSession);
		        actionLogger.deleteAllLogs();
		        expect(turn(*f.song, cc_at(*f.clip, 20), 1 << 28)).to_equal(true);
		        expect(actionLogger.revert(BEFORE, false, false)).to_equal(true);
		        (void)deluge::edits::midi_ccs::ensure(*f.song, clip_owner(*f.clip), 20,
				                                      deluge::edits::midi_ccs::Record::No);
		        {
			        const deluge::project::LaneWriteScope scope{deluge::project::LaneWrite::Runtime};
			        set_base(*ccs_of(*f.clip).docForParam(ccs_of(*f.clip).params.firstAtOrAfter(20)), 0, 1234);
		        }
		        expect(actionLogger.revert(AFTER, false, false)).to_equal(false);
		        expect(deluge::players::shownValue(ccs_of(*f.clip), 20)).to_equal(1234);
		        actionLogger.deleteAllLogs();
		        deluge::app::take_down_uis();
	        });
    });

CPPSPEC_SPEC(midi_cc_model)
