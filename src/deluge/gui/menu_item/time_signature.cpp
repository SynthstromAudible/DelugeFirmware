/*
 * Copyright © 2026 Mark Adams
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

#include "gui/menu_item/time_signature.h"
#include "gui/l10n/l10n.h"
#include "gui/ui/ui.h"
#include "model/clip/clip.h"
#include "model/song/song.h"

#include <algorithm>
#include <cstdio>

namespace deluge::gui::menu_item::time_signature {

namespace {

constexpr std::array<uint8_t, 4> kUnits{2, 4, 8, 16};

// The grid redraws when the menu is left; this makes sure it does once the time signature has changed.
void timeSignatureChanged() {
	uiNeedsRendering(getRootUI(), 0xFFFFFFFF, 0);
}

} // namespace

int32_t EditTarget::section_ = -1;

TimeSignature* EditTarget::get() {
	if (section_ >= 0 && section_ < kMaxNumSections) {
		return &currentSong->sections[section_].timeSignature;
	}
	Clip* clip = getCurrentClip();
	if (clip == nullptr) {
		return nullptr;
	}
	if (clip->timeSignatureOverride.has_value()) {
		return &*clip->timeSignatureOverride;
	}
	if (clip->section < kMaxNumSections) {
		return &currentSong->sections[clip->section].timeSignature;
	}
	clip->timeSignatureOverride = TimeSignature{};
	return &*clip->timeSignatureOverride;
}

void Follows::readCurrentValue() {
	Clip* clip = getCurrentClip();
	setValue(clip != nullptr && clip->timeSignatureOverride.has_value() ? THIS_CLIP : SECTION);
}

void Follows::writeCurrentValue() {
	Clip* clip = getCurrentClip();
	if (clip == nullptr) {
		return;
	}
	if (getValue() == THIS_CLIP) {
		if (!clip->timeSignatureOverride.has_value()) {
			clip->timeSignatureOverride = clip->getEffectiveTimeSignature(*currentSong);
		}
	}
	else {
		clip->timeSignatureOverride.reset();
	}
	timeSignatureChanged();
}

deluge::vector<std::string_view> Follows::getOptions(OptType optType) {
	(void)optType;
	Clip* clip = getCurrentClip();
	int32_t section = clip != nullptr && clip->section < kMaxNumSections ? clip->section + 1 : 0;
	snprintf(sectionName_.data(), sectionName_.size(), "%s %d", l10n::get(l10n::String::STRING_FOR_SECTION), section);
	return {sectionName_.data(), l10n::getView(l10n::String::STRING_FOR_THIS_CLIP)};
}

bool Follows::isRelevant(ModControllableAudio* modControllable, int32_t whichThing) const {
	(void)modControllable;
	(void)whichThing;
	Clip* clip = getCurrentClip();
	return EditTarget::section() < 0 && clip != nullptr && clip->section < kMaxNumSections;
}

void Beats::readCurrentValue() {
	TimeSignature* signature = EditTarget::get();
	setValue(signature != nullptr ? signature->beats : 4);
}

void Beats::writeCurrentValue() {
	TimeSignature* signature = EditTarget::get();
	if (signature == nullptr) {
		return;
	}
	signature->beats = static_cast<uint8_t>(getValue());
	if (!signature->isValid()) {
		// A grouping that no longer adds up to the beats
		signature->numGroups = 0;
		signature->groups = {};
	}
	timeSignatureChanged();
}

void Unit::readCurrentValue() {
	TimeSignature* signature = EditTarget::get();
	int32_t index = 1; // 4
	for (int32_t i = 0; i < static_cast<int32_t>(kUnits.size()); i++) {
		if (signature != nullptr && kUnits[i] == signature->unit) {
			index = i;
		}
	}
	setValue(index);
}

void Unit::writeCurrentValue() {
	TimeSignature* signature = EditTarget::get();
	if (signature == nullptr) {
		return;
	}
	signature->unit = kUnits[std::clamp<int32_t>(getValue(), 0, kUnits.size() - 1)];
	timeSignatureChanged();
}

deluge::vector<std::string_view> Unit::getOptions(OptType optType) {
	(void)optType;
	return {"2", "4", "8", "16"};
}

Follows followsMenu{l10n::String::STRING_FOR_FOLLOWS};
Beats beatsMenu{l10n::String::STRING_FOR_BEATS};
Unit unitMenu{l10n::String::STRING_FOR_BEAT_UNIT};

} // namespace deluge::gui::menu_item::time_signature
