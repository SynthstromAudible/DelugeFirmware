#include "model/edits/learn_mapping.h"
#include "base/error.h"
#include "definitions_cxx.hpp"
#include "instruments/classic/cables.h"
#include "model/edits/reversible_edit.h"
#include "model/edits/setting_step.h"
#include "model/edits/write_recorder.h"

#include "io/midi/learned_midi.h"
#include "io/midi/mapping_index.h"
#include "io/midi/midi_device.h"
#include "model/clip/instrument_clip.h"
#include "model/drum/drum.h"
#include "model/edits/bend_range_for.h"
#include "model/edits/edit.h"
#include "model/edits/set_patch_cable.h"
#include "model/edits/setting_edit.h"
#include "model/fx/effects_owner.h"
#include "model/instrument/instrument.h"
#include "model/instrument/kit.h"
#include "model/lane_owner.h"
#include "model/model_log.h"
#include "model/note/note_row.h"
#include "model/project_bridge/controls_bridge.h"
#include "model/project_bridge/mapping_bridge.h"
#include "model/project_bridge/midi_command.h"
#include "model/project_bridge/patch_cable_words.h"
#include "model/song/song.h"
#include "model/topology/render_instances.h"
#include "model/topology/topology_snapshot.h"
#include "modulation/knob_target.h"
#include "modulation/params/param_set.h"
#include "modulation/patch/patch_cable.h"
#include "project/capture_stores.h"
#include "project/controller_mapping.h"
#include "project/mapping_table.h"
#include "project/owner_plugin.h"
#include "project/param_address.h"
#include "project/while_recording.h"

import std.compat;
import deluge.midi.protocol;
import deluge.instruments.classic.params;
import deluge.instruments.classic.patch;

using namespace deluge::log::literals;
using deluge::model::model_log;

namespace deluge::edits {

namespace {

/// Bring the engine into line with the table @p ctx's model now holds, by @p projected (the projection's result); on
/// refusal put back @p before, the table as it was before the write.
Error project(Context& ctx, Error projected, deluge::project::MappingTable before) {
	if (projected != Error::NONE) {
		ctx.model.mappings = std::move(before);
		deluge::midi::rebuildMappingIndex(ctx.song);
		return projected;
	}
	deluge::midi::rebuildMappingIndex(ctx.song);
	return Error::NONE;
}

/// Apply @p edit to the current song, if there is one.
void applyToCurrentSong(Edit& edit) {
	if (currentSong == nullptr) {
		return;
	}
	Context ctx{*currentSong, currentSong->project};
	if (deluge::edits::apply(ctx, edit) != Error::NONE) {
		// A gesture names only what the song holds; a refusal here is a gesture and the song out of step.
		model_log::info("mapping refused: its owner is not in the song"_f);
	}
}

/// The current song's param target for @p param of @p owner, when @p owner holds controls of the current song.
std::optional<deluge::project::OwnerParamTarget> knobTargetIn(const deluge::model::LaneOwner& owner,
                                                              const deluge::modulation::KnobTarget& param) {
	if (currentSong == nullptr) {
		return std::nullopt;
	}
	const std::optional<deluge::project::ControlsAddress> address =
	    deluge::bridge::controlsAddressOf(owner, *currentSong);
	const std::optional<deluge::model::EffectsOwner> effects = deluge::model::effects_owner_of(owner);
	const std::optional<deluge::model::EffectsOwner> holder =
	    address ? deluge::bridge::effectsOwnerAt(*currentSong, *address) : std::nullopt;
	if (!effects || !holder || holder->core != effects->core) {
		return std::nullopt;
	}
	const bool isSound = effects->sound != nullptr;
	return deluge::project::OwnerParamTarget{
	    *address, deluge::bridge::controlTargetOf(param, isSound ? deluge::project::OwnerPlugin::INSTRUMENT
		                                                         : deluge::project::OwnerPlugin::GLOBAL_EFFECTABLE)};
}

/// The kit whose row @p drum is.
::Kit* kitOf(::Song& song, const ::Drum& drum) {
	for (::Output* list : {song.live.media.first_output.head(), song.live.parked.parked().head()}) {
		for (::Output* output = list; output != nullptr; output = output->next) {
			if (output->type == OutputType::KIT && static_cast<::Kit*>(output)->drumWithId(*drum.id()) == &drum) {
				return static_cast<::Kit*>(output);
			}
		}
	}
	return nullptr;
}

/// Every clip @p output plays in: its session clips, then its arrangement-only ones.
template <typename Visit>
void forEachClipOf(::Song& song, ::Output& output, Visit visit) {
	for (::Clip* clip : song.live.clips.session_clips) {
		if (clip->output == &output) {
			visit(*clip);
		}
	}
	for (const deluge::model::InstanceView instance : deluge::model::instances_of(song, output)) {
		if (instance.clip != nullptr && instance.clip->isArrangementOnlyClip()) {
			visit(*instance.clip);
		}
	}
}

/// Is @p params' expression bend automated? An automated bend's range is the automation's to keep. A set made here
/// takes a drum's or a track's bend defaults, as @p forDrum says.
bool bendAutomated(::ParamManager& params, bool forDrum) {
	ExpressionParamSet* expression = params.getOrCreateExpressionParamSet(forDrum);
	return expression == nullptr || expression->params[0].isAutomated(*expression->docForParam(0));
}

/// A kit row's input learned from a note: the row's bend range from the note's channel or zone, and the cable's
/// velocity-to-level default on the row in every kit clip.
void laneInputLearned(Context& ctx, ::Kit& kit, ::Drum& drum, const InputLearn& input) {
	// A stored device names a port: its bend ranges are the port's saved ones, which follow what its connections
	// received
	const deluge::midi::Device& cable = *input.cable;
	// A CC learned as a note names no channel or zone of the cable's, so it brings no bend range.
	const std::optional<deluge::midi::Zone> zone = mpeZoneOf(input.channel_or_zone);
	const int32_t bend = zone ? zoneBendRange(cable.expression_config(), *zone, BEND_RANGE_FINGER_LEVEL)
	                     : input.channel_or_zone < IS_A_CC
	                         ? channelBendRange(cable.expression_config(), input.channel_or_zone)
	                         : 0;
	::Clip* current = ctx.song.getCurrentClip();
	if (bend != 0 && current != nullptr && current->type == ClipType::INSTRUMENT && current->output == &kit) {
		auto* clip = static_cast<::InstrumentClip*>(current);
		if (::NoteRow* row = clip->getNoteRowForDrum(&drum);
		    row != nullptr && !bendAutomated(row->paramManager, /*forDrum=*/true)) {
			bendRangeFor(kit, clip, row, BEND_RANGE_FINGER_LEVEL, bend);
		}
	}
	if (drum.type != DrumType::SOUND || cable.settings().velocity_to_level == 0) {
		return;
	}
	forEachClipOf(ctx.song, kit, [&](::Clip& clip) {
		if (static_cast<::InstrumentClip&>(clip).getNoteRowForDrum(&drum) != nullptr) {
			velocityCableFor(ctx, project::OwnerId::drum(*drum.id()), clip, cable);
		}
	});
}

/// A track's input learned from a note: its bend ranges from the note's channel or zone, and, for a synth, the cable's
/// velocity-to-level default in every clip it plays in.
void trackInputLearned(Context& ctx, ::Instrument& instrument, const InputLearn& input) {
	// A stored device names a port: its bend ranges are the port's saved ones, which follow what its connections
	// received
	const deluge::midi::Device& cable = *input.cable;
	// Null for a CV track with no clips.
	::ParamManager* params = instrument.getParamManager(&ctx.song);
	auto* active = static_cast<::InstrumentClip*>(instrument.getActiveClip());
	int32_t main = 0;
	if (const std::optional<deluge::midi::Zone> zone = mpeZoneOf(input.channel_or_zone)) {
		main = zoneBendRange(cable.expression_config(), *zone, BEND_RANGE_MAIN);
		const int32_t finger = zoneBendRange(cable.expression_config(), *zone, BEND_RANGE_FINGER_LEVEL);
		if (finger != 0 && (active == nullptr || !active->hasAnyPitchExpressionAutomationOnNoteRows())
		    && params != nullptr && params->getOrCreateExpressionParamSet() != nullptr) {
			bendRangeFor(instrument, active, nullptr, BEND_RANGE_FINGER_LEVEL, finger); // the active clip's own
		}
	}
	else if (input.channel_or_zone < IS_A_CC) {
		main = channelBendRange(cable.expression_config(), input.channel_or_zone);
	}
	if (main != 0 && params != nullptr && !bendAutomated(*params, /*forDrum=*/false)) {
		bendRangeFor(instrument, active, nullptr, BEND_RANGE_MAIN, main);
	}
	if (instrument.type != OutputType::SYNTH || cable.settings().velocity_to_level == 0) {
		return;
	}
	forEachClipOf(ctx.song, instrument, [&](::Clip& clip) {
		velocityCableFor(ctx, project::OwnerId::instrument(*instrument.id()), clip, cable);
	});
}

/// What learning or unlearning @p target's input brings: the instrument counts as edited, and a note learned brings
/// @p input's bend ranges and velocity cable.
void inputLearned(Context& ctx, const project::MappingTarget& target, const std::optional<InputLearn>& input) {
	if (const auto* track = std::get_if<project::TrackInputTarget>(&target)) {
		::Output* output = ctx.song.outputForId(track->output_id);
		if (output == nullptr || output->type == OutputType::AUDIO) {
			return;
		}
		auto& instrument = static_cast<::Instrument&>(*output);
		instrument.beenEdited(false);
		if (input && input->cable != nullptr) {
			trackInputLearned(ctx, instrument, *input);
		}
	}
	else if (const auto* lane = std::get_if<project::LaneInputTarget>(&target)) {
		::Drum* drum = deluge::bridge::drumWithId(ctx.song, lane->drum_id);
		::Kit* kit = drum != nullptr ? kitOf(ctx.song, *drum) : nullptr;
		if (kit == nullptr) {
			return;
		}
		kit->beenEdited(false);
		if (input && input->cable != nullptr) {
			laneInputLearned(ctx, *kit, *drum, *input);
		}
	}
}

} // namespace

void velocityCableFor(Context& ctx, project::OwnerId owner, ::Clip& clip, const deluge::midi::Device& cable) {
	const deluge::instruments::classic::patch::CableTarget volume =
	    deluge::instruments::classic::cable_target_of(deluge::instruments::classic::params::kVolume);
	SetPatchCable write{{.owner = owner,
	                     .space = project::ParamSpace::ENGINE,
	                     .id = deluge::bridge::cable_depth(PatchSource::Velocity, volume),
	                     .clip_id = clip.id()},
	                    cable.settings().velocity_to_level,
	                    PatchCable::getDefaultPolarity(PatchSource::Velocity),
	                    project::WhileRecording::Record, // a setup write records nothing
	                    SetPatchCable::Write::SETUP};
	(void)deluge::edits::apply(ctx, write);
}

Error LearnMapping::apply(Context& ctx) {
	(void)land_render_mapping_writes(ctx.song); // a write the render made first lands first
	if (!replaces_ && ctx.model.mappings.holds(mapping_)) {
		inputLearned(ctx, mapping_.target, input_);
		return Error::NONE; // learned already: the table is left as it is
	}
	deluge::project::MappingTable before = ctx.model.mappings;
	const auto* param = std::get_if<deluge::project::OwnerParamTarget>(&mapping_.target);
	const bool replacing = replaces_ && param != nullptr
	                       && std::ranges::any_of(before.entries(), [&](const deluge::project::Mapping& entry) {
		                          return entry.target == mapping_.target && entry.source == *replaces_;
	                          });
	// The flag of the entry a plain learn finds already there: a learn that changes it makes the knob a new one.
	std::optional<bool> relativeBefore;
	if (!replacing && param != nullptr) {
		for (const deluge::project::Mapping& entry : before.entries()) {
			if (entry.target == mapping_.target && entry.source == mapping_.source) {
				relativeBefore = entry.relative;
			}
		}
	}
	if (replaces_) {
		ctx.model.mappings.relearn(*replaces_, mapping_,
		                           deluge::edits::sink<deluge::project::MappingRecords>(ctx.model));
	}
	else {
		ctx.model.mappings.learn(mapping_, deluge::edits::sink<deluge::project::MappingRecords>(ctx.model));
	}
	const Error result = project(ctx, deluge::bridge::projectMapping(ctx.song, mapping_.target), std::move(before));
	if (result == Error::NONE) {
		// Only an engine or arp param's knob has a takeover state to carry or to lose.
		if (param != nullptr
		    && (param->param.space == deluge::project::ParamSpace::ENGINE
		        || param->param.space == deluge::project::ParamSpace::ARP)
		    && &ctx.song == currentSong) {
			if (replacing) { // a knob learned again in place keeps its state, whatever else of it changed
				deluge::midi::takeoverStore().relearn(*param, *replaces_, mapping_.source);
			}
			else if (relativeBefore) {
				for (const deluge::project::Mapping& entry : ctx.model.mappings.entries()) {
					if (entry.target == mapping_.target && entry.source == mapping_.source
					    && entry.relative != *relativeBefore) {
						deluge::midi::takeoverStore().forget(*param, mapping_.source);
					}
				}
			}
		}
		inputLearned(ctx, mapping_.target, input_);
	}
	return result;
}

Error UnlearnMapping::apply(Context& ctx) {
	(void)land_render_mapping_writes(ctx.song); // a write the render made first lands first
	deluge::project::MappingTable before = ctx.model.mappings;
	// The sources the knobs of the param play from, which the unlearn forgets.
	std::vector<deluge::project::MidiCommand> sources;
	const auto* param = std::get_if<deluge::project::OwnerParamTarget>(&target_);
	if (param != nullptr) {
		for (const deluge::project::Mapping& entry : before.entries()) {
			if (entry.target == target_) {
				sources.push_back(entry.source);
			}
		}
	}
	ctx.model.mappings.unlearn(target_, deluge::edits::sink<deluge::project::MappingRecords>(ctx.model));
	const Error result = project(ctx, deluge::bridge::projectMapping(ctx.song, target_), std::move(before));
	if (result == Error::NONE) {
		if (&ctx.song == currentSong) {
			for (const deluge::project::MidiCommand& source : sources) {
				deluge::midi::takeoverStore().forget(*param, source);
			}
		}
		inputLearned(ctx, target_, std::nullopt);
	}
	return result;
}

Error learnedMappingIn(::Song& song, deluge::project::MappingTarget target, const ::LearnedMIDI& learned,
                       std::optional<InputLearn> input) {
	Context ctx{song, song.project};
	if (learned.containsSomething()) {
		LearnMapping edit{
		    deluge::project::Mapping{.source = deluge::bridge::command_of(learned), .target = std::move(target)},
		    std::nullopt, input};
		return deluge::edits::apply(ctx, edit);
	}
	UnlearnMapping edit{std::move(target)};
	return deluge::edits::apply(ctx, edit);
}

void learnedMappingFor(deluge::project::MappingTarget target, const ::LearnedMIDI& learned,
                       std::optional<InputLearn> input) {
	if (currentSong != nullptr && learnedMappingIn(*currentSong, target, learned, input) != Error::NONE) {
		model_log::info("mapping refused: its owner is not in the song"_f);
	}
}

void learnMappingFor(deluge::project::MidiCommand source, deluge::project::MappingTarget target) {
	LearnMapping edit{deluge::project::Mapping{.source = std::move(source), .target = std::move(target)}};
	applyToCurrentSong(edit);
}

void unlearnMappingFor(deluge::project::MappingTarget target) {
	UnlearnMapping edit{std::move(target)};
	applyToCurrentSong(edit);
}

bool learnKnobFor(const deluge::model::LaneOwner& owner, const deluge::modulation::KnobTarget& param,
                  deluge::midi::Device* cable, uint8_t noteOrCC, uint8_t channel) {
	const std::optional<deluge::project::OwnerParamTarget> target = knobTargetIn(owner, param);
	if (!target) {
		return false; // a learned knob lives in the song's table, so its owner is one the song holds
	}
	::LearnedMIDI learned;
	learned.cable = cable;
	learned.channelOrZone = channel;
	learned.noteOrCC = noteOrCC;
	(void)deluge::edits::land_render_mapping_writes(*currentSong); // the knob it replaces may be one the render wrote
	std::optional<deluge::project::MidiCommand> replaces;
	for (const deluge::project::Mapping& entry : currentSong->project.mappings.entries()) {
		if (cable != nullptr && entry.target == deluge::project::MappingTarget{*target}
		    && deluge::bridge::matches(entry.source, *cable, channel, noteOrCC)) {
			replaces = entry.source;
			break;
		}
	}
	Context ctx{*currentSong, currentSong->project};
	LearnMapping edit{deluge::project::Mapping{.source = deluge::bridge::command_of(learned), .target = *target},
	                  std::move(replaces)};
	return deluge::edits::apply(ctx, edit, kLearnStep) == Error::NONE; // the user's learn: a step of its own
}

bool learnKnobOn(const deluge::model::LaneOwner& owner, const deluge::modulation::KnobTarget& param,
                 deluge::midi::Device* cable, int32_t whichKnob, int32_t modKnobMode, int32_t midiChannel) {
	if (midiChannel >= 16) { // a mod knob: the owner's controls, which only a sound has
		const std::optional<deluge::model::EffectsOwner> effects = deluge::model::effects_owner_of(owner);
		if (!effects || effects->sound == nullptr
		    || !effects->sound->learnModKnob(param, static_cast<uint8_t>(whichKnob), static_cast<uint8_t>(modKnobMode),
		                                     currentSong)) {
			return false;
		}
		recordControlsOf(owner, kLearnStep); // the user's learn: a step of its own
		return true;
	}
	// a MIDI knob: the song's mapping table
	return learnKnobFor(owner, param, cable, whichKnob, midiChannel);
}

} // namespace deluge::edits
