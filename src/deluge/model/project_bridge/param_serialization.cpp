/*
 * Copyright © 2024 Synthstrom Audible Limited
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

#include "model/project_bridge/param_serialization.h"

#include "base/error.h"
#include "definitions_cxx.hpp"
#include "instruments/classic/cable_codec.h"
#include "instruments/classic/cables.h"
#include "instruments/classic/element_names.h"
#include "instruments/classic/engine_params.h"
#include "model/preset_rebase.h"
#include "plugin/types/param.h"
#include "plugin/types/param_naming.h"
#include "project/controller_mapping.h"
#include "project/instrument_slot.h"
#include "project/lane_write_scope.h"

#include "host/chains/element_names.h"
#include "host/chains/naming.h"
#include "host/chains/params.h"
#include "instruments/classic/naming.h"
#include "model/project_bridge/baseline_codec.h"
#include "model/project_bridge/controls_bridge.h"
#include "model/project_bridge/param_ids.h"
#include "model/project_bridge/patch_cable_words.h"
#include "modulation/automation/auto_param.h"
#include "modulation/params/param_collection.h"
#include "modulation/params/param_set.h"
#include "modulation/patch/patch_cable.h"
#include "project/automation_codec.h"
#include "project/edit_guard.h"
#include "project/expression_names.h"
#include "project/param_automation.h"
#include "project/param_encode.h"
#include "project/param_layers.h"
#include "storage/storage_manager.h"
#include "util/functions.h" // sourceToString
import std.compat;
import deluge.instruments.classic.types;
import deluge.instruments.classic.params;
import deluge.instruments.classic.patch;
import deluge.note_devices.arp.params;

namespace deluge::bridge {

using deluge::plugin::ParamId;
namespace ip = deluge::instruments::classic::params;
namespace gp = deluge::host::chains::param;
namespace classic = deluge::instruments::classic;

using namespace deluge::project;

namespace params = deluge::modulation::params;

// --- Generic serialization ---

namespace {

/// @brief The instrument codec the layered writers hand a sound's cables to.
const deluge::project::InstrumentCodec& instrumentCodec() {
	static const deluge::project::CodecPlugins plugins = codecPlugins();
	return plugins.instruments;
}

void writeBoxedCable(Serializer& out, const deluge::serialization::Value& item);

/// @brief Write @p members (encode_set's and its kin's) into the element @p out has open: a run of plain members as
/// they are, a cable list's items each boxed on its line, as every file writes them.
void writeMembers(Serializer& out, const deluge::serialization::Value& members) {
	using deluge::serialization::Value;
	Value run = Value::make_map();
	const auto flush = [&] {
		if (!run.entries().empty()) {
			out.writeValue(run);
			run = Value::make_map();
		}
	};
	for (const auto& [name, value] : members.entries()) {
		if (value.is_array() && (name == "patchCables" || name == "depthControlledBy")) {
			flush();
			out.writeArrayStart(name.c_str());
			for (const Value& item : value.items()) {
				writeBoxedCable(out, item);
			}
			out.writeArrayEnding(name.c_str());
			continue;
		}
		run.set(name, value);
	}
	flush();
}

void writeBoxedCable(Serializer& out, const deluge::serialization::Value& item) {
	const deluge::serialization::Value* cable = item.find("patchCable");
	if (cable == nullptr) {
		return;
	}
	out.writeOpeningTagBeginning("patchCable", true);
	writeMembers(out, *cable);
	out.closeTag(true);
}

static_assert(deluge::project::kNoCc == CC_NUMBER_NONE, "a MIDI clip's `none` CC is the runtime's");

/// @brief Whether @p target is live in the synth mode @p mode points at.
bool liveInMode(const void* mode, ParamId target) {
	return deluge::instruments::classic::target_is_live(
	    *static_cast<const deluge::instruments::classic::types::SynthMode*>(mode), target);
}

} // namespace

void writeDocAutoParam(const DocAutoParam& doc, Serializer& out, bool writeAutomation,
                       const int32_t* valueForOverride) {
	// The model's encoding; an override replaces the base only of an automated param.
	const std::optional<int32_t> base =
	    valueForOverride != nullptr && !doc.nodes().empty() ? std::optional{*valueForOverride} : std::nullopt;
	// What is written is a copy over baseline 0 (toDocParamSetFromStore and its kin)
	deluge::project::write_automation(deluge::project::kUnownedFrame, doc, writeAutomation, base,
	                                  [&](const char* piece) { out.write(piece); });
}
void writeDocParamAsAttribute(const DocParamSet& doc, char const* name, ParamId id, Serializer& out,
                              bool writeAutomation, bool onlyIfContainsSomething, const int32_t* valuesForOverride) {
	// Byte-for-byte reproduction of ParamSet::writeParamAsAttribute.
	// The override arrays are a global effectable's, indexed by its runtime index: its store's position for the id
	const size_t p = *doc.indexOf(id);
	const DocAutoParam& param = doc.params[p];
	// What a preset holds of it: its value written, or (left out) the value it holds now, which a load leaves
	deluge::save::record_param(out, doc, id, deluge::project::base_value(deluge::project::kUnownedBaseline, param));
	// containsSomething(neutral=0): automated, or currentValue != 0 (as an unsigned compare).
	if (onlyIfContainsSomething && param.nodes().empty()
	    && static_cast<uint32_t>(deluge::project::base_value(deluge::project::kUnownedBaseline, param)) == 0u) {
		return;
	}
	const int32_t* valueForOverride = valuesForOverride ? &valuesForOverride[p] : nullptr;
	writeLaneMember(out, name, param, writeAutomation, valueForOverride);
}

void writeLaneMember(Serializer& out, char const* name, const DocAutoParam& lane, bool writeAutomation,
                     const int32_t* valueForOverride) {
	out.insertCommaIfNeeded();
	out.write("\n");
	out.printIndents();
	out.writeTagNameAndSeperator(name);
	out.write("\"");
	writeDocAutoParam(lane, out, writeAutomation, valueForOverride);
	out.write("\"");
}

namespace {

/// @brief The arp params as a global effectable with no arp (the song, an audio clip) saves them: a kit's arp's
///        starting values, which nothing plays.
const DocParamSet& arpDefaultsForSave() {
	static const DocParamSet defaults = [] {
		DocParamSet doc{.first = ParamId{0},
		                .params = std::vector<DocAutoParam>(note_devices::arp::params::kParamCount)};
		for (std::size_t i = 0; i < note_devices::arp::params::kParamCount; ++i) {
			deluge::project::set_base(doc.params[i], deluge::project::kUnownedBaseline,
			                          note_devices::arp::params::default_value(note_devices::arp::params::Owner::Kit,
			                                                                   note_devices::arp::params::id_at(i)));
		}
		return doc;
	}();
	return defaults;
}
} // namespace

void writeDocParamGroup(Serializer& out, const char* groupName, std::span<const plugin::ParamElementName> names,
                        const DocParamSet& doc, bool writeAutomation, const int32_t* valuesForOverride) {
	out.writeOpeningTagBeginning(groupName);
	for (const plugin::ParamElementName& row : names) {
		if (row.group == groupName) {
			writeDocParamAsAttribute(doc, row.name.data(), row.id, out, writeAutomation, false, valuesForOverride);
		}
	}
	out.closeTag();
}

void serializeModControllableParamAttributes(const DocParamSet& unpatched, Serializer& out, bool writeAutomation,
                                             const int32_t* valuesForOverride, const DocParamSet* arp) {
	for (const plugin::ParamElementName& row : classic::kSharedEffectNames) {
		if (row.group.empty()) {
			writeDocParamAsAttribute(unpatched, row.name.data(), row.id, out, writeAutomation, false,
			                         valuesForOverride);
		}
	}
	// The arp/probability/spread attrs are always written without the override; its rate is written by the owner.
	const DocParamSet& arpParams = arp != nullptr ? *arp : arpDefaultsForSave();
	for (const plugin::ParamElementName& row : note_devices::arp::params::kElementNames) {
		if (row.id != note_devices::arp::params::kRate) {
			writeDocParamAsAttribute(arpParams, row.name.data(), row.id, out, writeAutomation && arp != nullptr);
		}
	}
}

void serializeModControllableParamTags(const DocParamSet& unpatched, Serializer& out, bool writeAutomation,
                                       const int32_t* valuesForOverride) {
	writeDocParamGroup(out, "equalizer", classic::kSharedEffectNames, unpatched, writeAutomation, valuesForOverride);
}

namespace {
// containsSomething(neutral): automated, or currentValue != neutral (unsigned compare) — the engine's
// AutoParam::containsSomething. Used for the host chain block's bespoke conditional attrs.
bool docContainsSomething(const DocAutoParam& param, uint32_t neutral) {
	return !param.nodes().empty()
	       || static_cast<uint32_t>(deluge::project::base_value(deluge::project::kUnownedBaseline, param)) != neutral;
}
} // namespace

void serializeGlobalEffectableParamAttributes(const DocParamSet& unpatched, Serializer& out, bool writeAutomation,
                                              const int32_t* ovr, const DocParamSet* arp) {
	if (out.writesLayers()) {
		// The shared layered encoder writes the whole element here, its groups too: the tags' writer adds none
		DocParamManager set;
		set.engine_params[0] = unpatched;
		if (arp != nullptr) {
			set.arp = *arp;
		}
		writeMembers(out, encode_set(set, {.naming = &deluge::host::chains::kNaming,
		                                   .with_nodes = writeAutomation,
		                                   .live = {},
		                                   .instruments = nullptr}));
		return;
	}
	// Byte-for-byte what main's `GlobalEffectable::writeParamAttributesToFile` writes (the file format). The flat
	// global attrs wrap the shared effects attrs; pitchAdjust and sidechainCompressorVolume are written only when they
	// contain something (with their own neutral values), the rest unconditionally.
	writeDocParamAsAttribute(unpatched, "reverbAmount", gp::kReverbAmount, out, writeAutomation, false, ovr);
	writeDocParamAsAttribute(unpatched, "volume", gp::kVolume, out, writeAutomation, false, ovr);
	writeDocParamAsAttribute(unpatched, "pan", gp::kPan, out, writeAutomation, false, ovr);

	// A preset leaving one out holds the value it has now, which a load leaves: recorded as written
	const auto leftOut = [&](ParamId id) {
		deluge::save::record_param(out, unpatched, id,
		                           deluge::project::base_value(deluge::project::kUnownedBaseline, *unpatched.find(id)));
	};
	if (docContainsSomething(*unpatched.find(gp::kPitchAdjust), 0)) {
		writeDocParamAsAttribute(unpatched, "pitchAdjust", gp::kPitchAdjust, out, writeAutomation, false, ovr);
	}
	else {
		leftOut(gp::kPitchAdjust);
	}
	if (docContainsSomething(*unpatched.find(gp::kSidechainCompressorVolume), 0x80000000u)) {
		writeDocParamAsAttribute(unpatched, "sidechainCompressorVolume", gp::kSidechainCompressorVolume, out,
		                         writeAutomation, false, ovr);
	}
	else {
		leftOut(gp::kSidechainCompressorVolume);
	}

	writeDocParamAsAttribute(unpatched, "sidechainCompressorShape", ip::kCompressorShape, out, writeAutomation, false,
	                         ovr);
	writeDocParamAsAttribute(unpatched, "modFXDepth", gp::kModFXDepth, out, writeAutomation, false, ovr);
	writeDocParamAsAttribute(unpatched, "modFXRate", gp::kModFXRate, out, writeAutomation, false, ovr);

	serializeModControllableParamAttributes(unpatched, out, writeAutomation, ovr, arp);

	// Community Firmware parameters (always written after the official ones, just before the parent closes).
	writeDocParamAsAttribute(unpatched, "lpfMorph", gp::kLpfMorph, out, writeAutomation, false, ovr);
	writeDocParamAsAttribute(unpatched, "hpfMorph", gp::kHpfMorph, out, writeAutomation, false, ovr);
	writeDocParamAsAttribute(unpatched, "tempo", gp::kTempo, out, writeAutomation, false, ovr);
	writeDocParamAsAttribute(arp != nullptr ? *arp : arpDefaultsForSave(), "arpeggiatorRate",
	                         note_devices::arp::params::kRate, out, writeAutomation && arp != nullptr);
}

void serializeGlobalEffectableParamTags(const DocParamSet& unpatched, Serializer& out, bool writeAutomation,
                                        const int32_t* ovr) {
	if (out.writesLayers()) {
		return; // serializeGlobalEffectableParamAttributes wrote them
	}
	// Byte-for-byte what main's `GlobalEffectable::writeParamTagsToFile` writes: the <delay>/<lpf>/<hpf>
	// groups, then the shared effects tags (<equalizer>).
	writeDocParamGroup(out, "delay", host::chains::kElementNames, unpatched, writeAutomation, ovr);
	writeDocParamGroup(out, "lpf", host::chains::kElementNames, unpatched, writeAutomation, ovr);
	writeDocParamGroup(out, "hpf", host::chains::kElementNames, unpatched, writeAutomation, ovr);
	serializeModControllableParamTags(unpatched, out, writeAutomation, ovr);
}

namespace {} // namespace

bool serializeExpressionParams(const DocParamSet& expression, Serializer& out, bool mustWriteOpeningTagEndFirst,
                               bool writeAutomation) {
	if (out.writesLayers()) {
		std::optional<deluge::serialization::Value> element = encode_expression_data(expression, writeAutomation);
		if (!element) {
			return false;
		}
		if (mustWriteOpeningTagEndFirst) {
			out.writeOpeningTagEnd();
		}
		deluge::serialization::Value member = deluge::serialization::Value::make_map();
		member.set("expressionData", std::move(*element));
		out.writeValue(member);
		return true;
	}
	// Byte-for-byte reproduction of ExpressionParamSet::writeToFile.
	bool writtenAnyYet = false;
	for (const plugin::ParamElementName& a : project::kExpressionWrittenNames) {
		if (docContainsSomething(*expression.find(a.id), 0)) {
			if (!writtenAnyYet) {
				writtenAnyYet = true;
				if (mustWriteOpeningTagEndFirst) {
					out.writeOpeningTagEnd();
				}
				out.writeOpeningTagBeginning("expressionData");
			}
			writeDocParamAsAttribute(expression, a.name.data(), a.id, out, writeAutomation);
		}
	}
	if (writtenAnyYet) {
		out.closeTag();
	}
	return writtenAnyYet;
}

namespace {} // namespace

void serializeSoundParams(const DocParamSet& patched, const DocParamSet& unpatched,
                          std::span<const deluge::instruments::classic::patch::CableRecord> cables,
                          const std::vector<DocCableDepth>& cableDepths, Serializer& out, bool writeAutomation,
                          const DocParamSet* arp, deluge::instruments::classic::types::SynthMode mode) {
	if (out.writesLayers()) {
		// The shared layered encoder, over a set of these lanes whose cable list names each cable by its word
		DocParamManager set;
		set.engine_params[0] = patched;
		set.engine_params[1] = unpatched;
		for (const deluge::instruments::classic::patch::CableRecord& cable : cables) {
			set.cables.push_back({.depth = cableWordIdOf(cable_depth(cable.source, cable.target)),
			                      .polarity = static_cast<uint8_t>(cable.polarity)});
		}
		set.cable_depths = cableDepths;
		if (arp != nullptr) {
			set.arp = *arp;
		}
		const SetEncode how{.naming = &classic::kNaming,
		                    .with_nodes = writeAutomation,
		                    .live = {.is_live = &liveInMode, .data = &mode},
		                    .instruments = &instrumentCodec()};
		writeMembers(out, encode_set(set, how));
		return;
	}
	// Byte-for-byte reproduction of Sound::writeParamsToFile. Two unpatched flat attrs lead, then the
	// patched flat attrs; the pitchAdjust family is onlyIfContainsSomething; the shared effects
	// attrs sit before the community attrs (lpfMorph/hpfMorph/waveFold).
	// Only the playing engine's params, and the sound's own, are saved
	const auto live = [mode](ParamId id) { return deluge::instruments::classic::param_is_live(mode, id); };
	const auto patchedAttr = [&](char const* name, ParamId id, bool onlyIfContainsSomething = false) {
		if (live(id)) {
			writeDocParamAsAttribute(patched, name, id, out, writeAutomation, onlyIfContainsSomething);
		}
	};
	writeDocParamAsAttribute(unpatched, "portamento", ip::kPortamento, out, writeAutomation);
	writeDocParamAsAttribute(unpatched, "compressorShape", ip::kCompressorShape, out, writeAutomation);

	patchedAttr("oscAVolume", ip::kOscAVolume);
	patchedAttr("oscAPulseWidth", ip::kOscAPhaseWidth);
	patchedAttr("oscAWavetablePosition", ip::kOscAWavetablePosition);
	patchedAttr("oscBVolume", ip::kOscBVolume);
	patchedAttr("oscBPulseWidth", ip::kOscBPhaseWidth);
	patchedAttr("oscBWavetablePosition", ip::kOscBWavetablePosition);
	patchedAttr("noiseVolume", ip::kNoiseVolume);

	patchedAttr("volume", ip::kVolumePostFX);
	patchedAttr("pan", ip::kPan);

	patchedAttr("lpfFrequency", ip::kLpfFrequency);
	patchedAttr("lpfResonance", ip::kLpfResonance);

	patchedAttr("hpfFrequency", ip::kHpfFrequency);
	patchedAttr("hpfResonance", ip::kHpfResonance);

	patchedAttr("lfo1Rate", ip::kLfo1Rate);
	patchedAttr("lfo2Rate", ip::kLfo2Rate);
	patchedAttr("lfo3Rate", ip::kLfo3Rate);
	patchedAttr("lfo4Rate", ip::kLfo4Rate);

	patchedAttr("modulator1Amount", ip::kModulator1Volume);
	patchedAttr("modulator1Feedback", ip::kModulator1Feedback);
	patchedAttr("modulator2Amount", ip::kModulator2Volume);
	patchedAttr("modulator2Feedback", ip::kModulator2Feedback);

	patchedAttr("carrier1Feedback", ip::kCarrier1Feedback);
	patchedAttr("carrier2Feedback", ip::kCarrier2Feedback);

	patchedAttr("pitchAdjust", ip::kPitch, true);
	patchedAttr("oscAPitchAdjust", ip::kOscAPitch, true);
	patchedAttr("oscBPitchAdjust", ip::kOscBPitch, true);
	patchedAttr("mod1PitchAdjust", ip::kModulator1Pitch, true);
	patchedAttr("mod2PitchAdjust", ip::kModulator2Pitch, true);

	patchedAttr("modFXRate", ip::kModFXRate);
	patchedAttr("modFXDepth", ip::kModFXDepth);

	patchedAttr("delayRate", ip::kDelayRate);
	patchedAttr("delayFeedback", ip::kDelayFeedback);

	patchedAttr("reverbAmount", ip::kReverbAmount);

	writeDocParamAsAttribute(arp != nullptr ? *arp : arpDefaultsForSave(), "arpeggiatorRate",
	                         note_devices::arp::params::kRate, out, writeAutomation && arp != nullptr);

	serializeModControllableParamAttributes(unpatched, out, writeAutomation, nullptr, arp);

	// Community Firmware parameters (always written after the official ones, just before the parent closes).
	patchedAttr("lpfMorph", ip::kLpfMorph);
	patchedAttr("hpfMorph", ip::kHpfMorph);
	patchedAttr("waveFold", ip::kWaveFold);

	patchedAttr("dx7Level", ip::kDx7Level);
	patchedAttr("dx7AmpMod", ip::kDx7AmpMod);
	patchedAttr("dx7PitchAdjust", ip::kDx7Pitch, true);

	out.writeOpeningTagEnd();

	writeDocParamGroup(out, "envelope1", classic::kElementNames, patched, writeAutomation);
	writeDocParamGroup(out, "envelope2", classic::kElementNames, patched, writeAutomation);
	writeDocParamGroup(out, "envelope3", classic::kElementNames, patched, writeAutomation);
	writeDocParamGroup(out, "envelope4", classic::kElementNames, patched, writeAutomation);

	// A cable is saved while the param its chain roots at is
	std::vector<deluge::instruments::classic::patch::CableRecord> liveCables;
	liveCables.reserve(cables.size());
	for (const deluge::instruments::classic::patch::CableRecord& cable : cables) {
		if (live(deluge::instruments::classic::params::flat_param_id(cable.target.param_index()))) {
			liveCables.push_back(cable);
		}
	}
	serializePatchCables(liveCables, cableDepths, out, writeAutomation);

	serializeModControllableParamTags(unpatched, out, writeAutomation);
}

namespace {
deluge::instruments::classic::patch::CableTarget
destinationOf(const deluge::instruments::classic::patch::CableRecord& cable) {
	return cable.target;
}

/// The depth id of @p cable's route.
deluge::plugin::ParamId depthIdOf(const deluge::instruments::classic::patch::CableRecord& cable) {
	return cable_depth(cable.source, destinationOf(cable));
}

/// The lane of @p cable's depth; an empty one when the table has none.
const DocAutoParam& laneOf(const std::vector<DocCableDepth>& lanes,
                           const deluge::instruments::classic::patch::CableRecord& cable) {
	static const DocAutoParam kEmpty{};
	const deluge::plugin::ParamId id = cable_depth(cable.source, destinationOf(cable));
	for (const DocCableDepth& lane : lanes) {
		if (lane.depth == id) {
			return lane.amount;
		}
	}
	return kEmpty;
}
} // namespace

namespace {
/// @brief A route's strength lane as a preset writes it: at the strength heard, a route playing within ±2^30 however
/// far past its layers reach (#5425's APresetSavesARoutesStrengthAsHeard).
DocAutoParam heardStrength(const DocAutoParam& amount) {
	DocAutoParam heard = amount;
	deluge::project::set_base(
	    heard, deluge::project::kUnownedBaseline,
	    deluge::project::base_value(deluge::project::kUnownedBaseline, amount, deluge::project::kCableDepthRange));
	return heard;
}
} // namespace

void serializePatchCables(std::span<const deluge::instruments::classic::patch::CableRecord> cables,
                          const std::vector<DocCableDepth>& cableDepths, Serializer& out, bool writeAutomation) {
	// The instrument decides which cables the file holds and how they nest (encode_cables); this renders its encoding,
	// byte-for-byte as PatchCableSet::writePatchCablesToFile does. The early-out matches the engine's
	// `if (!numPatchCables) return;`.
	if (cables.empty()) {
		return;
	}
	std::vector<deluge::instruments::classic::CableState> states;
	states.reserve(cables.size());
	for (const deluge::instruments::classic::patch::CableRecord& cable : cables) {
		states.push_back({.source = cable.source,
		                  .destination = cableDepthIdOf(cable.target.word),
		                  .polarity = static_cast<deluge::instruments::classic::Polarity>(cable.polarity)});
	}
	out.writeArrayStart("patchCables");
	for (const deluge::instruments::classic::EncodedCable& cable :
	     deluge::instruments::classic::encode_cables(states)) {
		out.writeOpeningTagBeginning("patchCable", true);
		out.writeAttribute("source", sourceToString(cable.route.source));
		// The route names its destination by id; an id no row has (an unknown destination) is written "none"
		const deluge::plugin::ParamInfo* destination =
		    deluge::plugin::find_param(deluge::instruments::classic::params::kParams, cable.route.destination);
		out.writeAttribute("destination", destination != nullptr ? destination->file_name.data() : "none");
		// A route with no strength, or none, loads as nothing, and so do the routes controlling its depth: a preset
		// records them at 0
		bool loadsAsNothing = cable.absent;
		if (cable.absent) {
			// A route a clip lost while cables still control its depth: no cable, no amount (#5425's form)
			out.writeAttribute("absent", "1");
		}
		else {
			out.writeAttribute("polarity", polarityToString(static_cast<Polarity>(cable.polarity)).data());
			const DocAutoParam amount = heardStrength(laneOf(cableDepths, cables[cable.record]));
			writeLaneMember(out, "amount", amount, writeAutomation);
			const int32_t written = deluge::project::base_value(deluge::project::kUnownedBaseline, amount);
			loadsAsNothing = written == 0;
			deluge::save::record_route(out, depthIdOf(cables[cable.record]),
			                           {.amount = written, .polarity = static_cast<uint8_t>(cable.polarity)});
		}

		// The cables controlling this one's depth, each with its own polarity.
		if (!cable.depth_controllers.empty()) {
			out.writeOpeningTagEnd();
			out.writeArrayStart("depthControlledBy");
			for (const deluge::instruments::classic::EncodedCable::Controller& d : cable.depth_controllers) {
				out.writeOpeningTagBeginning("patchCable", true);
				out.writeAttribute("source", sourceToString(d.source));
				out.writeAttribute("polarity", polarityToString(static_cast<Polarity>(d.polarity)).data());
				const DocAutoParam amount = heardStrength(laneOf(cableDepths, cables[d.record]));
				writeLaneMember(out, "amount", amount, writeAutomation);
				deluge::save::record_route(
				    out, depthIdOf(cables[d.record]),
				    {.amount =
					     loadsAsNothing ? 0 : deluge::project::base_value(deluge::project::kUnownedBaseline, amount),
					 .polarity = static_cast<uint8_t>(d.polarity)});
				out.closeTag(true);
			}
			out.writeArrayEnding("depthControlledBy");
			out.writeClosingTag("patchCable", true, true);
		}
		else {
			out.closeTag(true);
		}
	}
	out.writeArrayEnding("patchCables");
}

void serializeMidiParams(const std::vector<DocMidiParam>& midiParams, Serializer& out, bool writeAutomation) {
	// Byte-for-byte reproduction of MIDIParamCollection::writeToFile. Early-out matches the engine's
	// `if (!params.empty())`; each param emits a <cc> tag (number, or "none" for CC_NUMBER_NONE) and a <value>
	// leaf. writeDocAutoParam writes exactly what AutoParam::writeToFile does (the "0x…" hex + automation nodes).
	if (out.writesLayers()) {
		// The shared layered encoder's element, in the tags its `param` entries have always been written with
		const std::optional<deluge::serialization::Value> element = encode_midi_params(midiParams, writeAutomation);
		if (!element) {
			return;
		}
		out.writeOpeningTag("midiParams");
		for (const auto& [key, param] : element->entries()) {
			out.writeOpeningTag(key.c_str());
			const deluge::serialization::Value* cc = param.find("cc");
			if (const std::optional<int64_t> number = cc->as_integer()) {
				out.writeTag("cc", static_cast<int32_t>(*number));
			}
			else {
				out.writeTag("cc", cc->str().c_str());
			}
			if (const deluge::serialization::Value* value = param.find("value")) {
				deluge::serialization::Value member = deluge::serialization::Value::make_map();
				member.set("value", *value);
				out.writeValue(member);
			}
			out.writeClosingTag(key.c_str());
		}
		out.writeClosingTag("midiParams");
		return;
	}
	if (midiParams.empty()) {
		return;
	}
	out.writeOpeningTag("midiParams");
	for (const DocMidiParam& mp : midiParams) {
		out.writeOpeningTag("param");
		int32_t cc = mp.cc;
		if (cc == CC_NUMBER_NONE) {
			out.writeTag("cc", "none");
		}
		else {
			out.writeTag("cc", cc);
		}
		// <value> is a text-content element (its hex is written incrementally): an element in XML,
		// a string in JSON (writeOpeningTag would make it an invalid object box {0x…} in JSON).
		out.writeOpeningTextTag("value");
		writeDocAutoParam(mp.param, out, writeAutomation);
		out.writeClosingTextTag("value");
		out.writeClosingTag("param");
	}
	out.writeClosingTag("midiParams");
}

DocAutoParam readDocAutoParam(Deserializer& in, int32_t readAutomationUpToPos) {
	const deluge::project::LaneWriteScope load_scope{deluge::project::LaneWrite::Load}; // a read: no history holds it
	// Reuse the engine's leaf parser (hex blob, node reading, back-compat) on a throwaway AutoParam, reading the
	// nodes straight into a local DocAutoParam (an AutoParam has no inline node storage). readFromFile writes the base
	// and the nodes into `result`.
	AutoParam tmp;
	DocAutoParam result;
	tmp.readFromFile(result, deluge::project::kUnownedBaseline, in, readAutomationUpToPos);
	return result;
}

void clearLanesForLayeredRead(const Deserializer& in, DocParamSet* store) {
	// #5425's lanes are read absolute: a lane the file leaves out keeps its default, as in a file with no layers
	const LayeredRead* read = in.layeredRead();
	if (read == nullptr || read->form == LayeredRead::LaneForm::Absolute || store == nullptr) {
		return;
	}
	const deluge::project::EditGuard guard{deluge::project::ModelEdit::ParamStore};
	for (DocAutoParam& lane : store->params) {
		lane.clip_offset = 0;
		lane.clear_nodes();
	}
}

// --- DOM-native read of the owner param blocks ---

namespace {
// Read one leaf into a live param + mark its automation flag (matching ParamSet::readParam). The leaf
// goes through the DOM (readDocAutoParam → assign_values) so the file format + back-compat are shared
// with the write side; the net effect on the played value + nodes is identical to a direct readParam.
void readLiveParam(Deserializer& in, ParamSet& set, ParamCollectionSummary& summary, ParamId id,
                   int32_t readAutomationUpToPos) {
	// The live set holds the param at its runtime index, through its engine's map.
	const int32_t p = *runtimeIndexOf(set.getParamKind(), id);
	DocAutoParam doc = readDocAutoParam(in, readAutomationUpToPos);
	// The base and the nodes land in the set's owner-resolved DOM store, where readers of an unplayed set take them.
	deluge::project::assign_values(*set.docForParam(p), set.baselineOf(p), doc, 0);
	if (set.params[p].isAutomated(*set.docForParam(p))) {
		set.paramHasAutomationNow(&summary, p);
	}
}

/// If @p tagName is a flat attribute or a group element @p names has, read each param it holds with @p read (given
/// the param's id) and return true. A group's members @p names does not have are passed over.
template <class Read>
bool readNamedParams(Deserializer& in, char const* tagName, std::span<const plugin::ParamElementName> names,
                     Read&& read) {
	if (plugin::is_element_group(names, tagName)) {
		const std::string group{tagName};
		in.match('{');
		while (*(tagName = in.readNextTagOrAttributeName())) {
			const plugin::ParamElementName* row = plugin::find_element_name(names, group, tagName);
			if (row == nullptr) {
				in.exitTag(tagName);
				continue;
			}
			read(row->id);
			in.exitTag(row->name.data()); // the reader's tag buffer may hold the value by now
		}
		in.exitTag(group.c_str(), true);
		return true;
	}
	const plugin::ParamElementName* row = plugin::find_element_name(names, {}, tagName);
	if (row == nullptr) {
		return false;
	}
	read(row->id);
	in.exitTag(row->name.data());
	return true;
}

/// Whether a sound's param @p id is in its patched block (else its unpatched).
bool isPatched(ParamId id) {
	return classic::params::kParamBlocks[0].contains(id);
}
} // namespace

bool readModControllableParamTag(Deserializer& in, char const* tagName, ParamSet& unpatched,
                                 ParamCollectionSummary& unpatchedSummary, int32_t readAutomationUpToPos, LiveArp arp) {
	return readNamedParams(
	           in, tagName, classic::kSharedEffectNames,
	           [&](ParamId id) { readLiveParam(in, unpatched, unpatchedSummary, id, readAutomationUpToPos); })
	       || (arp.set != nullptr
	           && readNamedParams(in, tagName, note_devices::arp::params::kElementNames, [&](ParamId id) {
		              readLiveParam(in, *arp.set, *arp.summary, id, readAutomationUpToPos);
	              }));
}

bool readGlobalEffectableParamTag(Deserializer& in, char const* tagName, ParamSet& unpatched,
                                  ParamCollectionSummary& unpatchedSummary, int32_t readAutomationUpToPos,
                                  LiveArp arp) {
	return readNamedParams(
	           in, tagName, host::chains::kElementNames,
	           [&](ParamId id) { readLiveParam(in, unpatched, unpatchedSummary, id, readAutomationUpToPos); })
	       || (arp.set != nullptr
	           && readNamedParams(in, tagName, note_devices::arp::params::kElementNames, [&](ParamId id) {
		              readLiveParam(in, *arp.set, *arp.summary, id, readAutomationUpToPos);
	              }));
}

bool readSoundParamTag(Deserializer& in, char const* tagName, ParamSet& patched, ParamCollectionSummary& patchedSummary,
                       ParamSet& unpatched, ParamCollectionSummary& unpatchedSummary, int32_t readAutomationUpToPos,
                       LiveArp arp) {
	return readNamedParams(in, tagName, classic::kElementNames,
	                       [&](ParamId id) {
		                       readLiveParam(in, isPatched(id) ? patched : unpatched,
							                 isPatched(id) ? patchedSummary : unpatchedSummary, id,
							                 readAutomationUpToPos);
	                       })
	       || (arp.set != nullptr
	           && readNamedParams(in, tagName, note_devices::arp::params::kElementNames, [&](ParamId id) {
		              readLiveParam(in, *arp.set, *arp.summary, id, readAutomationUpToPos);
	              }));
}

bool readExpressionParamTag(Deserializer& in, char const* tagName, ParamSet& expression,
                            ParamCollectionSummary& summary, int32_t readAutomationUpToPos) {
	return readNamedParams(in, tagName, project::kExpressionElementNames,
	                       [&](ParamId id) { readLiveParam(in, expression, summary, id, readAutomationUpToPos); });
}

namespace {
/// Read the #5425 leaf at the reader straight into @p lane, over baseline 0 (a string it cannot read leaves the lane as
/// it was); an error it fails with is the load's, through the reader's LayeredRead.
void readLayeredLeaf(Deserializer& in, DocAutoParam& lane, int32_t readAutomationUpToPos) {
	AutoParam leaf;
	const Error error = leaf.readFromFile(lane, deluge::project::kUnownedBaseline, in, readAutomationUpToPos);
	LayeredRead* read = in.layeredRead();
	if (error != Error::NONE && read != nullptr && read->failure == Error::NONE) {
		read->failure = error;
	}
}

/// Read the leaf at the reader into @p doc's lane for @p id, which keeps its kind (tempo's nodes stay absolute).
void readDocParamLeaf(Deserializer& in, DocParamSet& doc, ParamId id, int32_t readAutomationUpToPos) {
	const DocAutoParam read = readDocAutoParam(in, readAutomationUpToPos);
	// A store being read is in no owner's frame yet (a song's baselines are taken after its read)
	deluge::project::assign_values(*doc.find(id), deluge::project::kUnownedBaseline, read, 0);
}
} // namespace

bool readModControllableParamTagToDoc(Deserializer& in, char const* tagName, DocParamSet& doc,
                                      int32_t readAutomationUpToPos, DocParamSet* arp) {
	return readNamedParams(in, tagName, classic::kSharedEffectNames,
	                       [&](ParamId id) { readDocParamLeaf(in, doc, id, readAutomationUpToPos); })
	       || (arp != nullptr
	           && readNamedParams(in, tagName, note_devices::arp::params::kElementNames,
	                              [&](ParamId id) { readDocParamLeaf(in, *arp, id, readAutomationUpToPos); }));
}

bool readGlobalEffectableParamTagToDoc(Deserializer& in, char const* tagName, DocParamSet& doc,
                                       int32_t readAutomationUpToPos, DocParamSet* arp) {
	return readNamedParams(in, tagName, host::chains::kElementNames,
	                       [&](ParamId id) { readDocParamLeaf(in, doc, id, readAutomationUpToPos); })
	       || (arp != nullptr
	           && readNamedParams(in, tagName, note_devices::arp::params::kElementNames,
	                              [&](ParamId id) { readDocParamLeaf(in, *arp, id, readAutomationUpToPos); }));
}

bool readSoundParamTagToDoc(Deserializer& in, char const* tagName, DocParamSet& patched, DocParamSet& unpatched,
                            int32_t readAutomationUpToPos, DocParamSet* arp) {
	return readNamedParams(in, tagName, classic::kElementNames,
	                       [&](ParamId id) {
		                       readDocParamLeaf(in, isPatched(id) ? patched : unpatched, id, readAutomationUpToPos);
	                       })
	       || (arp != nullptr
	           && readNamedParams(in, tagName, note_devices::arp::params::kElementNames,
	                              [&](ParamId id) { readDocParamLeaf(in, *arp, id, readAutomationUpToPos); }));
}

bool readExpressionParamTagToDoc(Deserializer& in, char const* tagName, DocParamSet& doc,
                                 int32_t readAutomationUpToPos) {
	// #5425 names a dimension's layered string by the dimension and this suffix
	constexpr std::string_view kLayeredSuffix = "Layered";
	const std::string_view name{tagName};
	if (name.ends_with(kLayeredSuffix)) {
		const plugin::ParamElementName* row = plugin::find_element_name(
		    project::kExpressionElementNames, {}, name.substr(0, name.size() - kLayeredSuffix.size()));
		if (row == nullptr) {
			return false;
		}
		const std::string tag{name}; // the reader's tag buffer may hold the value by now
		readLayeredLeaf(in, *doc.find(row->id), readAutomationUpToPos);
		in.exitTag(tag.c_str());
		return true;
	}
	return readNamedParams(in, tagName, project::kExpressionElementNames,
	                       [&](ParamId id) { readDocParamLeaf(in, doc, id, readAutomationUpToPos); });
}

namespace {
constexpr std::string_view kLayeredPatchedTag = "layeredPatchedParams";
constexpr std::string_view kLayeredUnpatchedTag = "layeredUnpatchedParams";

/// The arp's param #5425 names @p name, or null.
const plugin::ParamInfo* arpParamNamed(std::string_view name) {
	const auto row =
	    std::ranges::find(note_devices::arp::params::kParams, name,
		                  [](const note_devices::arp::params::Param& param) { return param.info.file_name; });
	return row != note_devices::arp::params::kParams.end() ? &row->info : nullptr;
}

/// The lane @p name names among @p table's params (in @p patched where it is patched and @p patched is given) and
/// then the arp's, or null.
DocAutoParam* layeredLaneNamed(std::string_view name, std::span<const plugin::ParamInfo> table, DocParamSet* patched,
                               DocParamSet& unpatched, DocParamSet* arp) {
	if (const plugin::ParamInfo* info = plugin::find_param(table, name)) {
		return (patched != nullptr && isPatched(info->id) ? *patched : unpatched).find(info->id);
	}
	const plugin::ParamInfo* info = arpParamNamed(name);
	return info != nullptr && arp != nullptr ? arp->find(info->id) : nullptr;
}
} // namespace

bool readLayeredParamTagToDoc(Deserializer& in, char const* tagName, std::span<const plugin::ParamInfo> table,
                              DocParamSet* patched, DocParamSet& unpatched, DocParamSet* arp,
                              int32_t readAutomationUpToPos) {
	const std::string group{tagName};
	if (group != kLayeredPatchedTag && group != kLayeredUnpatchedTag) {
		return false;
	}
	LayeredRead* read = in.layeredRead();
	if (read == nullptr || read->form != LayeredRead::LaneForm::Absolute
	    || (group == kLayeredPatchedTag && patched == nullptr)) {
		in.exitTag(group.c_str());
		return true;
	}
	in.match('{');
	while (*(tagName = in.readNextTagOrAttributeName())) {
		const std::string name{tagName}; // the reader's tag buffer may hold the value by now
		DocAutoParam* lane = layeredLaneNamed(name, table, patched, unpatched, arp);
		if (lane != nullptr) {
			readLayeredLeaf(in, *lane, readAutomationUpToPos);
		}
		in.exitTag(name.c_str());
	}
	in.exitTag(group.c_str(), true);
	return true;
}

} // namespace deluge::bridge
