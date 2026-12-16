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

bool inSection(const Clip* clip) {
	return clip != nullptr && clip->section < kMaxNumSections;
}

const TimeSignature* shownFor(Scope scope) {
	return scope == Scope::SONG ? &currentSong->timeSignature : EditTarget::shown();
}

TimeSignature* editedFor(Scope scope) {
	return scope == Scope::SONG ? &currentSong->timeSignature : EditTarget::edited();
}

} // namespace

int32_t EditTarget::section_ = -1;

const TimeSignature* EditTarget::shown() {
	if (section_ >= 0 && section_ < kMaxNumSections) {
		const auto& signature = currentSong->sections[section_].timeSignature;
		return signature.has_value() ? &*signature : &currentSong->timeSignature;
	}
	Clip* clip = getCurrentClip();
	return clip != nullptr ? &clip->getEffectiveTimeSignature(*currentSong) : nullptr;
}

TimeSignature* EditTarget::edited() {
	if (section_ >= 0 && section_ < kMaxNumSections) {
		auto& signature = currentSong->sections[section_].timeSignature;
		if (!signature.has_value()) {
			signature = currentSong->timeSignature;
		}
		return &*signature;
	}
	Clip* clip = getCurrentClip();
	if (clip == nullptr) {
		return nullptr;
	}
	if (clip->timeSignatureOverride.has_value()) {
		return &*clip->timeSignatureOverride;
	}
	if (inSection(clip) && currentSong->sections[clip->section].timeSignature.has_value()) {
		return &*currentSong->sections[clip->section].timeSignature;
	}
	return &currentSong->timeSignature;
}

Follows::Option Follows::getOption() const {
	const Clip* clip = getCurrentClip();
	if (clip == nullptr) {
		return SONG;
	}
	if (clip->timeSignatureOverride.has_value()) {
		return THIS_CLIP;
	}
	if (inSection(clip) && currentSong->sections[clip->section].timeSignature.has_value()) {
		return SECTION;
	}
	return SONG;
}

void Follows::readCurrentValue() {
	const Option option = getOption();
	// Without a section, the options are the song and this clip
	setValue(!inSection(getCurrentClip()) && option == THIS_CLIP ? 1 : static_cast<int32_t>(option));
}

void Follows::writeCurrentValue() {
	Clip* clip = getCurrentClip();
	if (clip == nullptr) {
		return;
	}
	const bool hasSection = inSection(clip);
	const auto option = static_cast<Option>(!hasSection && getValue() == 1 ? THIS_CLIP : getValue());
	switch (option) {
	case THIS_CLIP:
		if (!clip->timeSignatureOverride.has_value()) {
			clip->timeSignatureOverride = clip->getEffectiveTimeSignature(*currentSong);
		}
		break;
	case SECTION: {
		auto& section = currentSong->sections[clip->section].timeSignature;
		if (!section.has_value()) {
			section = currentSong->timeSignature;
		}
		clip->timeSignatureOverride.reset();
		break;
	}
	case SONG:
		clip->timeSignatureOverride.reset();
		if (hasSection) {
			currentSong->sections[clip->section].timeSignature.reset();
		}
		break;
	}
	timeSignatureChanged();
}

deluge::vector<std::string_view> Follows::getOptions(OptType optType) {
	(void)optType;
	Clip* clip = getCurrentClip();
	if (!inSection(clip)) {
		return {l10n::getView(l10n::String::STRING_FOR_SONG), l10n::getView(l10n::String::STRING_FOR_THIS_CLIP)};
	}
	snprintf(sectionName_.data(), sectionName_.size(), "%s %d", l10n::get(l10n::String::STRING_FOR_SECTION),
	         clip->section + 1);
	return {l10n::getView(l10n::String::STRING_FOR_SONG), sectionName_.data(),
	        l10n::getView(l10n::String::STRING_FOR_THIS_CLIP)};
}

bool Follows::isRelevant(ModControllableAudio* modControllable, int32_t whichThing) const {
	(void)modControllable;
	(void)whichThing;
	return EditTarget::section() < 0 && getCurrentClip() != nullptr;
}

void Beats::readCurrentValue() {
	const TimeSignature* signature = shownFor(scope_);
	setValue(signature != nullptr ? signature->beats : 4);
}

void Beats::writeCurrentValue() {
	TimeSignature* signature = editedFor(scope_);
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
	const TimeSignature* signature = shownFor(scope_);
	int32_t index = 1; // 4
	for (int32_t i = 0; i < static_cast<int32_t>(kUnits.size()); i++) {
		if (signature != nullptr && kUnits[i] == signature->unit) {
			index = i;
		}
	}
	setValue(index);
}

void Unit::writeCurrentValue() {
	TimeSignature* signature = editedFor(scope_);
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
Beats songBeatsMenu{l10n::String::STRING_FOR_BEATS, Scope::SONG};
Unit songUnitMenu{l10n::String::STRING_FOR_BEAT_UNIT, Scope::SONG};

} // namespace deluge::gui::menu_item::time_signature
