/*
 * Copyright © 2026 Sean Ditny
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

// A sound's shared parameter baselines, apart from the audio processing, so the parameter tests can link them.

#include "memory/general_memory_allocator.h"
#include "model/clip/instrument_clip.h"
#include "model/mod_controllable/mod_controllable_audio.h"
#include "model/note/note_row.h"
#include "model/output.h"
#include "model/song/clip_iterators.h"
#include "model/song/song.h"
#include "modulation/params/param.h"
#include "modulation/params/param_descriptor.h"
#include "modulation/params/param_set.h"
#include "modulation/patch/patch_cable_set.h"
#include "storage/parameter_value_io.h"
#include "storage/storage_manager.h"
#include "util/db_shift.h"
#include "util/functions.h"
#include <algorithm>
#include <array>
#include <bitset>
#include <cstddef>
#include <cstring>
#include <iterator>
#include <optional>
#include <span>
#include <utility>

namespace params = deluge::modulation::params;

// PatchCablePresetValues keeps a polarity in one bit.
static_assert(static_cast<uint8_t>(Polarity::UNIPOLAR) == 0 && static_cast<uint8_t>(Polarity::BIPOLAR) == 1);

ModControllableAudio::PresetValues* ModControllableAudio::ensurePresets() {
	if (presets_ == nullptr) {
		void* memory = GeneralMemoryAllocator::get().allocLowSpeed(sizeof(PresetValues));
		if (memory != nullptr) {
			// NOLINTNEXTLINE(cppcoreguidelines-owning-memory)
			presets_ = new (memory) PresetValues();
		}
	}
	return presets_;
}

void ModControllableAudio::clonePresetsFrom(ModControllableAudio const& other) {
	// Baselines the other took late are late here too.
	presets_late_ = other.presets_late_;
	if (other.presets_ != nullptr) {
		if (PresetValues* presets = ensurePresets(); presets != nullptr) {
			*presets = *other.presets_;
		}
		else {
			// Baselines taken later may hold edits made meanwhile.
			presets_late_ = true;
		}
	}
	else if (presets_ != nullptr) {
		*presets_ = PresetValues{};
	}
}

void ModControllableAudio::freePresets() {
	if (presets_ != nullptr) {
		presets_->~PresetValues();
		delugeDealloc(presets_);
		presets_ = nullptr;
	}
}

bool ModControllableAudio::holdsPreset(const int32_t* preset) const {
	if (presets_ == nullptr || preset == nullptr) {
		return false;
	}
	// Only addresses are compared.
	// NOLINTBEGIN(cppcoreguidelines-pro-type-reinterpret-cast)
	auto address = reinterpret_cast<uintptr_t>(preset);
	auto begin = reinterpret_cast<uintptr_t>(presets_);
	// NOLINTEND(cppcoreguidelines-pro-type-reinterpret-cast)
	return address >= begin && address < begin + sizeof(PresetValues);
}

const PatchCablePresetValues& ModControllableAudio::getPresetPatchCableValues() const {
	static const PatchCablePresetValues none{};
	return presets_ != nullptr ? presets_->patchCables : none;
}

namespace {
// The routes of the first manager bound become the baselines. A baseline whose polarity isn't known, as one read
// from a song, which doesn't save it, takes that of the first manager bound with the route.
PLACE_SDRAM_TEXT void bindPatchCablePresets(PatchCableSet* cables, PatchCablePresetValues& values, bool& known) {
	if (!known) {
		values.count = cables->numPatchCables;
		for (int32_t c = 0; c < cables->numPatchCables; ++c) {
			auto& cable = cables->patchCables[c];
			values.entries[c] = {
			    .id = static_cast<uint32_t>(PatchCableSet::getParamId(cable.destinationParamDescriptor, cable.from)),
			    .value = cable.clipValue.getValue()};
			values.setPolarityAt(c, cable.polarity);
		}
		known = true;
		// As for fixed parameters, clips may already be bound to these baselines.
		parameterBaselinesChanged();
	}
	else {
		for (int32_t c = 0; std::cmp_less(c, cables->numPatchCables); ++c) {
			auto& cable = cables->patchCables[c];
			values.notePolarity(PatchCableSet::getParamId(cable.destinationParamDescriptor, cable.from), cable.polarity,
			                    false);
		}
	}
	cables->bindPresetValues(&values);
}

// A parameter without a saved baseline, as in a song saved before baselines were, takes its value here.
template <size_t N>
PLACE_SDRAM_TEXT void bindFixedPresets(ParamSet* set, int32_t* baseline, std::bitset<N>& known) {
	bool captured = false;
	for (int32_t p = 0; p < set->getNumParams(); ++p) {
		if (!known.test(p)) {
			baseline[p] = set->getClipValue(p);
			known.set(p);
			captured = true;
		}
	}
	if (captured) {
		// Clips may already be bound to the baselines just filled. Otherwise rebinding changes a value
		// only where its binding changes, which records the change itself, so a clip launch does not
		// invalidate every resolved value.
		parameterBaselinesChanged();
	}
	set->bindPresetValues(baseline);
}

// The unpatched baselines' tag also holds the sequencer collection's, which were unpatched parameters once.
using SequencerPresetValues = std::array<int32_t, params::SEQUENCER_KIT_NUM_PARAMS>;
using SequencerPresetKnown = std::bitset<params::SEQUENCER_KIT_NUM_PARAMS>;

template <size_t N>
void readPresetParams(Deserializer& reader, const char* tag, params::Kind kind, std::array<int32_t, N>* values,
                      std::bitset<N>* known, SequencerPresetValues* sequencerValues = nullptr,
                      SequencerPresetKnown* sequencerKnown = nullptr) {
	params::ParamType first = kind == params::Kind::PATCHED ? 0 : params::UNPATCHED_START;
	if (known != nullptr) {
		known->reset();
	}
	if (sequencerKnown != nullptr) {
		sequencerKnown->reset();
	}
	readNamedParameterObject(reader, tag, [&](char const* name, Deserializer& value) {
		params::ParamType id = params::fileKeyToParam(kind, name);
		auto p = static_cast<size_t>(id - first);
		if (known != nullptr && id != util::to_underlying(params::GLOBAL_NONE) && id >= first && p < N
		    && value.valueIsInteger()) {
			(*values)[p] = value.readTagOrAttributeValueInt();
			known->set(p);
		}
		else if (sequencerKnown != nullptr && id == util::to_underlying(params::GLOBAL_NONE)
		         && value.valueIsInteger()) {
			id = params::fileKeyToParam(params::Kind::SEQUENCER, name);
			p = static_cast<size_t>(id - params::SEQUENCER_START);
			if (id != util::to_underlying(params::GLOBAL_NONE) && p < sequencerValues->size()) {
				(*sequencerValues)[p] = value.readTagOrAttributeValueInt();
				sequencerKnown->set(p);
			}
		}
	});
}

// A song writes an output's baselines keyed by name, in decimal. Each fixed parameter has one.
template <size_t N>
void writePresetParams(Serializer& writer, const char* tag, params::Kind kind, const std::array<int32_t, N>& values,
                       const std::bitset<N>& known, const SequencerPresetValues* sequencerValues = nullptr,
                       const SequencerPresetKnown* sequencerKnown = nullptr) {
	if (known.none() && (sequencerKnown == nullptr || sequencerKnown->none())) {
		return;
	}
	params::ParamType first = kind == params::Kind::PATCHED ? 0 : params::UNPATCHED_START;
	writer.writeOpeningTagBeginning(tag);
	for (size_t p = 0; p < N; ++p) {
		char const* name = params::paramKeyForFile(kind, first + p);
		if (known.test(p) && strcmp(name, "none") != 0) {
			writer.writeAttribute(name, Output::SongWrite::baselineToSave(&values.at(p)));
		}
	}
	for (size_t p = 0; sequencerKnown != nullptr && p < sequencerValues->size(); ++p) {
		if (sequencerKnown->test(p)) {
			writer.writeAttribute(params::paramKeyForFile(params::Kind::SEQUENCER, params::SEQUENCER_START + p),
			                      sequencerValues->at(p));
		}
	}
	writer.closeTag();
}

// A patch route's baseline name: its destination, then its sources from the nearest to the destination. A route has a
// baseline only if the preset has it.
PLACE_SDRAM_TEXT std::array<char, 80> patchRouteKey(uint32_t id) {
	std::array<char, 80> key{};
	ParamDescriptor route(static_cast<int32_t>(id));
	std::array<char const*, 3> parts{
	    params::paramNameForFile(params::Kind::UNPATCHED_SOUND, route.getJustTheParam()),
	    sourceToString(route.getTopLevelSource()),
	    route.hasSecondSource() ? sourceToString(route.getSecondSourceFromTop()) : nullptr,
	};
	size_t length = 0;
	for (char const* part : parts) {
		size_t part_length = (part != nullptr) ? strlen(part) : 0;
		if (part_length == 0 || length + part_length + 2 > key.size()) {
			break;
		}
		if (length != 0) {
			key.at(length++) = '.';
		}
		memcpy(std::next(key.data(), static_cast<std::ptrdiff_t>(length)), part, part_length);
		length += part_length;
	}
	return key;
}

// The route a name from patchRouteKey() names, or 0, which names none.
PLACE_SDRAM_TEXT uint32_t patchRouteFromKey(char const* name) {
	std::array<char, 80> key{};
	size_t length = strlen(name);
	if (length >= key.size()) {
		return 0;
	}
	memcpy(key.data(), name, length);
	std::array<char*, 3> parts{key.data(), nullptr, nullptr};
	size_t num_parts = 1;
	for (size_t i = 0; i < length; ++i) {
		if (key[i] == '.') {
			if (num_parts == parts.size()) {
				return 0;
			}
			key[i] = 0;
			parts[num_parts++] = &key[i + 1];
		}
	}
	if (num_parts < 2) {
		return 0;
	}
	params::ParamType param = params::fileStringToParam(params::Kind::UNPATCHED_SOUND, parts[0], true);
	ParamDescriptor route{};
	if (num_parts == 2) {
		route.setToHaveParamAndSource(param, stringToSource(parts[1]));
	}
	else {
		route.setToHaveParamAndTwoSources(param, stringToSource(parts[1]), stringToSource(parts[2]));
	}
	return PatchCableSet::isValidParamId(route.data) ? route.data : 0;
}
} // namespace

// Clip launches call this, so it stays in internal RAM. A bind covers a whole manager, so one fixed
// parameter shows whether the manager is bound to these baselines.
bool ModControllableAudio::isBoundToPresetValues(ParamManager* manager) {
	// Without baselines there's nothing to bind to; binding now would only allocate them.
	if (presets_ == nullptr) {
		return true;
	}
	for (auto* summary = manager->summaries; summary != manager->paramCollectionsEnd(); ++summary) {
		auto kind = summary->paramCollection->getParamKind();
		bool patched = kind == params::Kind::PATCHED;
		if (patched || kind == params::Kind::UNPATCHED_SOUND || kind == params::Kind::UNPATCHED_GLOBAL) {
			const int32_t* baseline = patched ? presets_->patched.data() : presets_->unpatched.data();
			size_t count = summary->paramCollection != nullptr
			                   ? static_cast<size_t>(static_cast<ParamSet*>(summary->paramCollection)->getNumParams())
			                   : 0;
			bool initialized = (patched ? presets_->patchedKnown.count() : presets_->unpatchedKnown.count()) >= count;
			auto* scalar = summary->paramCollection->getClipValueStorage(0);
			return initialized && scalar != nullptr && scalar->isBoundTo(baseline);
		}
	}
	return false;
}

PLACE_SDRAM_TEXT void ModControllableAudio::detachPresetValues(ParamManager* manager) {
	for (auto* summary = manager->summaries; summary != manager->paramCollectionsEnd(); ++summary) {
		auto kind = summary->paramCollection->getParamKind();
		if (kind == params::Kind::PATCHED || kind == params::Kind::UNPATCHED_SOUND
		    || kind == params::Kind::UNPATCHED_GLOBAL || kind == params::Kind::SEQUENCER) {
			static_cast<ParamSet*>(summary->paramCollection)->bindPresetValues(nullptr);
		}
		else if (kind == params::Kind::PATCH_CABLE) {
			static_cast<PatchCableSet*>(summary->paramCollection)->bindPresetValues(nullptr);
		}
	}
}

PLACE_SDRAM_TEXT bool ModControllableAudio::bindPresetValues(ParamManager* manager) {
	PresetValues* presets = ensurePresets();
	if (presets == nullptr) {
		// Without storage every baseline reads as zero. The manager may still be bound to another owner's
		// baselines, which could be freed, so detach it. Baselines taken later may hold edits made meanwhile.
		detachPresetValues(manager);
		presets_late_ = true;
		return false;
	}
	for (auto* summary = manager->summaries; summary != manager->paramCollectionsEnd(); ++summary) {
		auto* collection = summary->paramCollection;
		auto kind = collection->getParamKind();
		if (kind == params::Kind::PATCH_CABLE) {
			bindPatchCablePresets(static_cast<PatchCableSet*>(collection), presets->patchCables,
			                      presets->hasPatchCables);
		}
		else if (kind == params::Kind::PATCHED) {
			bindFixedPresets(static_cast<ParamSet*>(collection), presets->patched.data(), presets->patchedKnown);
		}
		else if (kind == params::Kind::UNPATCHED_SOUND || kind == params::Kind::UNPATCHED_GLOBAL) {
			bindFixedPresets(static_cast<ParamSet*>(collection), presets->unpatched.data(), presets->unpatchedKnown);
		}
		else if (kind == params::Kind::SEQUENCER) {
			bindFixedPresets(static_cast<ParamSet*>(collection), presets->sequencer.data(), presets->sequencerKnown);
		}
	}
	return true;
}

namespace {
// Whether another cable controls this one's depth. The baseline of a deleted cable stays, at 0.
PLACE_SDRAM_TEXT bool depthIsControlled(PatchCablePresetValues const& cables, uint32_t id) {
	for (const auto& entry : std::span(cables.entries).first(cables.count)) {
		if (entry.value != 0 && ParamDescriptor(static_cast<int32_t>(entry.id)).getDestination().data == id) {
			return true;
		}
	}
	return false;
}
} // namespace

PLACE_SDRAM_TEXT void ModControllableAudio::scalePresetWarbleDepths(PatchSource source, double scale) {
	if (presets_ == nullptr) {
		return;
	}
	PatchCablePresetValues& cables = presets_->patchCables;
	for (int32_t c = 0; c < cables.count; ++c) {
		auto& entry = cables.entries[c];
		PatchSource from = PatchSource::NOT_AVAILABLE;
		ParamDescriptor destination{};
		PatchCableSet::dissectParamId(entry.id, &destination, &from);
		// No clip has a route whose polarity isn't known, so it counts as bipolar
		const Polarity polarity = cables.polarityAt(c).value_or(Polarity::BIPOLAR);
		if (from != source || (polarity == Polarity::UNIPOLAR && depthIsControlled(cables, entry.id))) {
			continue;
		}
		auto rescaled = PatchCableSet::rescaledWarbleDepth(destination, polarity, entry.value, scale);
		entry.value = rescaled.amount;
		if (rescaled.knobShift != 0) {
			int32_t& knob = presets_->patched[destination.getJustTheParam()];
			knob = ClipParamValue::resolve(int64_t{knob} + rescaled.knobShift);
		}
	}
	parameterBaselinesChanged();
}

PLACE_SDRAM_TEXT void ModControllableAudio::convertLegacyPresets(uint32_t /*tickInverse*/) {
	if (presets_ == nullptr || (legacyConversions & kLegacyModFXLevel) == 0) {
		return;
	}
	if (auto off = modFXOffParam(); off.has_value() && presets_->unpatched[*off] == -2147483648) {
		return;
	}
	int32_t& volume = asSound() != nullptr ? presets_->patched[params::GLOBAL_VOLUME_POST_FX]
	                                       : presets_->unpatched[params::UNPATCHED_VOLUME];
	volume = shiftVolumeByDB(volume,
	                         modfx::legacyLevelDB(modFXType_, presets_->unpatched[params::UNPATCHED_MOD_FX_FEEDBACK]));
	parameterBaselinesChanged();
}

int32_t ModControllableAudio::getPresetValue(params::Kind kind, int32_t id) const {
	if (presets_ == nullptr) {
		return 0;
	}
	if (kind == params::Kind::PATCHED && id >= 0 && id < static_cast<int32_t>(presets_->patched.size())) {
		return presets_->patched[id];
	}
	if ((kind == params::Kind::UNPATCHED_SOUND || kind == params::Kind::UNPATCHED_GLOBAL) && id >= 0
	    && id < static_cast<int32_t>(presets_->unpatched.size())) {
		return presets_->unpatched[id];
	}
	if (kind == params::Kind::SEQUENCER && id >= 0 && id < static_cast<int32_t>(presets_->sequencer.size())) {
		return presets_->sequencer[id];
	}
	return 0;
}

PLACE_SDRAM_TEXT int32_t* ModControllableAudio::getPresetValueStorage(params::Kind kind, int32_t id) {
	PresetValues* presets = ensurePresets();
	if (presets == nullptr) {
		return nullptr;
	}
	if (kind == params::Kind::PATCHED && id >= 0 && id < static_cast<int32_t>(presets->patched.size())) {
		return &presets->patched[id];
	}
	if ((kind == params::Kind::UNPATCHED_SOUND || kind == params::Kind::UNPATCHED_GLOBAL) && id >= 0
	    && id < static_cast<int32_t>(presets->unpatched.size())) {
		return &presets->unpatched[id];
	}
	if (kind == params::Kind::SEQUENCER && id >= 0 && id < static_cast<int32_t>(presets->sequencer.size())) {
		return &presets->sequencer[id];
	}
	if (kind == params::Kind::PATCH_CABLE) {
		for (int32_t c = 0; c < presets->patchCables.count; ++c) {
			if (presets->patchCables.entries[c].id == static_cast<uint32_t>(id)) {
				return &presets->patchCables.entries[c].value;
			}
		}
		if (presets->patchCables.count == kMaxNumPatchCables) {
			return nullptr;
		}
		auto& entry = presets->patchCables.entries[presets->patchCables.count++];
		entry = {.id = static_cast<uint32_t>(id), .value = 0};
		return &entry.value;
	}
	return nullptr;
}

PLACE_SDRAM_TEXT bool ModControllableAudio::hasPresetValueStorage(params::Kind kind, int32_t id) const {
	if (presets_ == nullptr) {
		return false;
	}
	// A route's ID has its top bits set.
	if (kind == params::Kind::PATCH_CABLE) {
		return std::ranges::any_of(std::span(presets_->patchCables.entries).first(presets_->patchCables.count),
		                           [&](const auto& entry) { return entry.id == static_cast<uint32_t>(id); });
	}
	auto p = static_cast<size_t>(id);
	if (kind == params::Kind::PATCHED) {
		return id >= 0 && p < presets_->patched.size() && presets_->patchedKnown.test(p);
	}
	return (kind == params::Kind::UNPATCHED_SOUND || kind == params::Kind::UNPATCHED_GLOBAL) && id >= 0
	       && p < presets_->unpatched.size() && presets_->unpatchedKnown.test(p);
}

PLACE_SDRAM_TEXT int32_t* ModControllableAudio::reuseZeroPresetPatchCable(Song* song, uint32_t id) {
	// This is only needed when the stable slot table fills. Include undo-backed
	// clips and detached kit rows: their scalar pointers must not follow a reused ID.
	// Only bindings to the reused slot detach; other zero-baseline routes keep following the preset.
	if (presets_ == nullptr) {
		return nullptr;
	}
	const int32_t* slot = presets_->patchCables.zeroEntry();
	if (slot == nullptr) {
		return nullptr;
	}
	auto detach = [&](ParamManager& manager) {
		for (auto* summary = manager.summaries; summary != manager.paramCollectionsEnd(); ++summary) {
			if (summary->paramCollection->getParamKind() == params::Kind::PATCH_CABLE) {
				static_cast<PatchCableSet*>(summary->paramCollection)->detachPresetSlot(slot);
			}
		}
	};
	for (Clip* clip : AllClips::everywhere(song)) {
		detach(clip->paramManager);
		if (clip->type == ClipType::INSTRUMENT) {
			auto* instrument_clip = static_cast<InstrumentClip*>(clip);
			for (int32_t r = 0; r < instrument_clip->noteRows.getNumElements(); ++r) {
				detach(instrument_clip->noteRows.getElement(r)->paramManager);
			}
		}
	}
	for (int32_t i = 0; i < song->backedUpParamManagers.getNumElements(); ++i) {
		auto* backup = static_cast<BackedUpParamManager*>(song->backedUpParamManagers.getElementAddress(i));
		detach(backup->paramManager);
	}
	return presets_->patchCables.reuseZeroEntry(id);
}

PLACE_SDRAM_TEXT void ModControllableAudio::notePresetPatchCablePolarity(uint32_t id, Polarity polarity) {
	if (presets_ != nullptr) {
		presets_->patchCables.notePolarity(id, polarity, true);
	}
}

PLACE_SDRAM_TEXT void ModControllableAudio::restorePresetPatchCablePolarity(uint32_t id,
                                                                            std::optional<Polarity> polarity) {
	if (presets_ != nullptr) {
		presets_->patchCables.restorePolarity(id, polarity);
	}
}

PLACE_SDRAM_TEXT void ModControllableAudio::readPresetPatchCables(Deserializer& reader, PresetValues* presets) {
	// Polarities known already, as read before the strengths in a file whose fields are reordered, are kept for their
	// routes.
	std::optional<PatchCablePresetValues> polarities_read;
	if (presets != nullptr) {
		if (presets->patchCables.polarity_known.any()) {
			polarities_read = presets->patchCables;
		}
		presets->patchCables.clear();
	}
	// A route the preset doesn't have has no baseline, which reads as zero.
	readNamedParameterObject(reader, "presetPatchCables", [&](char const* name, Deserializer& value) {
		uint32_t id = patchRouteFromKey(name);
		if (presets != nullptr && id != 0 && presets->patchCables.count < kMaxNumPatchCables
		    && value.valueIsInteger()) {
			presets->patchCables.entries.at(presets->patchCables.count++) = {
			    .id = id, .value = value.readTagOrAttributeValueInt()};
		}
	});
	if (presets != nullptr) {
		presets->hasPatchCables = true;
	}
	if (polarities_read.has_value()) {
		for (int32_t c = 0; c < polarities_read->count; ++c) {
			std::optional<Polarity> polarity = polarities_read->polarityAt(c);
			if (polarity.has_value()) {
				presets->patchCables.notePolarity(polarities_read->entries.at(c).id, *polarity, true);
			}
		}
	}
}

PLACE_SDRAM_TEXT void ModControllableAudio::writePresetValuesToFile(Serializer& writer) const {
	if (presets_ == nullptr) {
		return;
	}
	if (presets_->hasPatchCables) {
		// Writing can service MIDI input, which can change the table, so both tags write one copy of it,
		// keeping each route's strength and polarity together.
		PatchCablePresetValues table = presets_->patchCables;
		for (int32_t c = 0; c < table.count; ++c) {
			table.entries.at(c).value = Output::SongWrite::baselineToSave(&presets_->patchCables.entries.at(c).value);
		}
		auto entries = std::span(table.entries).first(table.count);
		writer.writeOpeningTagBeginning("presetPatchCables");
		for (const auto& entry : entries) {
			std::array<char, 80> key = patchRouteKey(entry.id);
			if (key.front() != 0) {
				writer.writeAttribute(key.data(), entry.value);
			}
		}
		writer.closeTag();
		// Each route's polarity, which a reset recreating it gives it, in a tag of its own, which firmware reading
		// only the strengths skips.
		if (table.polarity_known.any()) {
			writer.writeOpeningTagBeginning("presetPatchCablePolarities");
			for (int32_t c = 0; c < table.count; ++c) {
				std::array<char, 80> key = patchRouteKey(table.entries.at(c).id);
				std::optional<Polarity> polarity = table.polarityAt(c);
				if (key.front() != 0 && polarity.has_value()) {
					// Each polarity's name is a string literal, so null-terminated.
					// NOLINTNEXTLINE(bugprone-suspicious-stringview-data-usage)
					writer.writeAttribute(key.data(), polarityToFileString(*polarity).data());
				}
			}
			writer.closeTag();
		}
	}
	writePresetParams(writer, "presetPatchedParams", params::Kind::PATCHED, presets_->patched, presets_->patchedKnown);
	writePresetParams(writer, "presetUnpatchedParams", unpatchedParamKind_, presets_->unpatched,
	                  presets_->unpatchedKnown, &presets_->sequencer, &presets_->sequencerKnown);
}

PLACE_SDRAM_TEXT Error ModControllableAudio::readPresetValuesTag(Deserializer& reader, char const* tagName) {
	bool cables = strcmp(tagName, "presetPatchCables") == 0;
	bool polarities = strcmp(tagName, "presetPatchCablePolarities") == 0;
	bool patched = strcmp(tagName, "presetPatchedParams") == 0;
	if (!cables && !polarities && !patched && strcmp(tagName, "presetUnpatchedParams") != 0) {
		return Error::RESULT_TAG_UNUSED;
	}
	PresetValues* presets = ensurePresets();
	if (cables) {
		readPresetPatchCables(reader, presets);
	}
	else if (polarities) {
		// Written after the strengths. In a file whose fields are reordered, a route not read yet takes an entry, which
		// reading the strengths keeps the polarity of.
		readNamedParameterObject(reader, "presetPatchCablePolarities", [&](char const* name, Deserializer& value) {
			uint32_t id = patchRouteFromKey(name);
			if (presets == nullptr || id == 0 || !value.valueIsString()) {
				return;
			}
			char const* polarity = value.readTagOrAttributeValue();
			auto& table = presets->patchCables;
			if (std::ranges::none_of(std::span(table.entries).first(table.count),
			                         [id](const auto& entry) { return entry.id == id; })
			    && table.count < kMaxNumPatchCables) {
				table.entries.at(table.count++) = {.id = id, .value = 0};
			}
			table.notePolarity(id, stringToPolarity(polarity), true);
		});
	}
	else if (patched) {
		readPresetParams(reader, "presetPatchedParams", params::Kind::PATCHED,
		                 presets != nullptr ? &presets->patched : nullptr,
		                 presets != nullptr ? &presets->patchedKnown : nullptr);
	}
	else {
		readPresetParams(
		    reader, "presetUnpatchedParams", unpatchedParamKind_, presets != nullptr ? &presets->unpatched : nullptr,
		    presets != nullptr ? &presets->unpatchedKnown : nullptr, presets != nullptr ? &presets->sequencer : nullptr,
		    presets != nullptr ? &presets->sequencerKnown : nullptr);
	}
	parameterBaselinesChanged();
	// Loading without the baselines would lose them, so the load fails.
	return presets != nullptr ? Error::NONE : Error::INSUFFICIENT_RAM;
}
