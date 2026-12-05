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

// A sound's shared parameter baselines, apart from the audio processing.
#include "memory/general_memory_allocator.h"
#include "model/clip/instrument_clip.h"
#include "model/mod_controllable/mod_controllable_audio.h"
#include "model/note/note_row.h"
#include "model/song/clip_iterators.h"
#include "model/song/song.h"
#include "modulation/params/param.h"
#include "modulation/params/param_descriptor.h"
#include "modulation/params/param_set.h"
#include "modulation/patch/patch_cable_set.h"
#include "storage/parameter_value_io.h"
#include "storage/storage_manager.h"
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
	if (other.presets_ != nullptr) {
		if (PresetValues* presets = ensurePresets(); presets != nullptr) {
			*presets = *other.presets_;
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
	}
}

namespace {
// Binds a manager's collections to no baseline, keeping each clip value.
PLACE_SDRAM_TEXT void detachPresetValues(ParamManager* manager) {
	for (auto* summary = manager->summaries; summary->paramCollection != nullptr; ++summary) {
		auto kind = summary->paramCollection->getParamKind();
		if (kind == params::Kind::PATCHED || kind == params::Kind::UNPATCHED_SOUND
		    || kind == params::Kind::UNPATCHED_GLOBAL) {
			static_cast<ParamSet*>(summary->paramCollection)->bindPresetValues(nullptr);
		}
	}
}

template <size_t N>
void readPresetParams(Deserializer& reader, const char* tag, params::Kind kind, std::array<int32_t, N>* values,
                      std::bitset<N>* known) {
	params::ParamType first = kind == params::Kind::PATCHED ? 0 : params::UNPATCHED_START;
	if (known != nullptr) {
		known->reset();
	}
	readNamedParameterObject(reader, tag, [&](char const* name, Deserializer& value) {
		params::ParamType id = params::fileKeyToParam(kind, name);
		auto p = static_cast<size_t>(id - first);
		if (known != nullptr && id != util::to_underlying(params::GLOBAL_NONE) && id >= first && p < N
		    && value.valueIsInteger()) {
			(*values)[p] = value.readTagOrAttributeValueInt();
			known->set(p);
		}
	});
}

// A song writes an output's baselines keyed by name, in decimal. Each fixed parameter has one.
template <size_t N>
void writePresetParams(Serializer& writer, const char* tag, params::Kind kind, const std::array<int32_t, N>& values,
                       const std::bitset<N>& known) {
	if (known.none()) {
		return;
	}
	params::ParamType first = kind == params::Kind::PATCHED ? 0 : params::UNPATCHED_START;
	writer.writeOpeningTagBeginning(tag);
	for (size_t p = 0; p < N; ++p) {
		char const* name = params::paramKeyForFile(kind, first + p);
		if (known[p] && strcmp(name, "none") != 0) {
			writer.writeAttribute(name, values[p]);
		}
	}
	writer.closeTag();
}

} // namespace

// Clip launches call this, so it stays in internal RAM. A bind covers a whole manager, so one fixed
// parameter shows whether the manager is bound to these baselines.
bool ModControllableAudio::isBoundToPresetValues(ParamManager* manager) {
	// Without baselines there's nothing to bind to; binding now would only allocate them.
	if (presets_ == nullptr) {
		return true;
	}
	for (auto* summary = manager->summaries; summary->paramCollection != nullptr; ++summary) {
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

PLACE_SDRAM_TEXT void ModControllableAudio::bindPresetValues(ParamManager* manager) {
	PresetValues* presets = ensurePresets();
	if (presets == nullptr) {
		// Without storage every baseline reads as zero. The manager may still be bound to another owner's
		// baselines, which could be freed, so detach it.
		detachPresetValues(manager);
		return;
	}
	for (auto* summary = manager->summaries; summary->paramCollection != nullptr; ++summary) {
		auto kind = summary->paramCollection->getParamKind();

		bool patched = kind == params::Kind::PATCHED;
		if (!patched && kind != params::Kind::UNPATCHED_SOUND && kind != params::Kind::UNPATCHED_GLOBAL) {
			continue;
		}
		auto* set = static_cast<ParamSet*>(summary->paramCollection);
		int32_t* baseline = patched ? presets->patched.data() : presets->unpatched.data();
		// A parameter without a saved baseline, as in a song saved before baselines were, takes its value here.
		bool captured = false;
		for (int32_t p = 0; p < set->getNumParams(); ++p) {
			bool known = patched ? presets->patchedKnown.test(p) : presets->unpatchedKnown.test(p);
			if (!known) {
				baseline[p] = set->getClipValue(p);
				if (patched) {
					presets->patchedKnown.set(p);
				}
				else {
					presets->unpatchedKnown.set(p);
				}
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
	return nullptr;
}

PLACE_SDRAM_TEXT void ModControllableAudio::writePresetValuesToFile(Serializer& writer) const {
	if (presets_ == nullptr) {
		return;
	}
	writePresetParams(writer, "presetPatchedParams", params::Kind::PATCHED, presets_->patched, presets_->patchedKnown);
	writePresetParams(writer, "presetUnpatchedParams", unpatchedParamKind_, presets_->unpatched,
	                  presets_->unpatchedKnown);
}

PLACE_SDRAM_TEXT Error ModControllableAudio::readPresetValuesTag(Deserializer& reader, char const* tagName) {
	if (strcmp(tagName, "presetPatchedParams") == 0 || strcmp(tagName, "presetUnpatchedParams") == 0) {
		bool patched = strcmp(tagName, "presetPatchedParams") == 0;
		PresetValues* presets = ensurePresets();
		if (patched) {
			readPresetParams(reader, "presetPatchedParams", params::Kind::PATCHED,
			                 presets != nullptr ? &presets->patched : nullptr,
			                 presets != nullptr ? &presets->patchedKnown : nullptr);
		}
		else {
			readPresetParams(reader, "presetUnpatchedParams", unpatchedParamKind_,
			                 presets != nullptr ? &presets->unpatched : nullptr,
			                 presets != nullptr ? &presets->unpatchedKnown : nullptr);
		}
		parameterBaselinesChanged();
		return Error::NONE;
	}
	return Error::RESULT_TAG_UNUSED;
}
