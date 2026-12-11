/*
 * Copyright (c) 2014-2023 Synthstrom Audible Limited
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
#pragma once
#include "gui/menu_item/unpatched_param.h"
#include "gui/ui/sound_editor.h"
#include "model/mod_controllable/mod_controllable_audio.h"

namespace deluge::gui::menu_item::mod_fx {
class Rate_Unpatched final : public UnpatchedParam {
public:
	using UnpatchedParam::UnpatchedParam;

	bool isRelevant(ModControllableAudio* modControllable, int32_t whichThing) const {
		return modControllable->getModFXType() != ModFXType::NONE;
	}
	[[nodiscard]] std::string_view getName() const override {
		const char* name = modfx::getRateName(soundEditor.currentModControllable->getModFXType());
		return name != nullptr ? std::string_view{name} : UnpatchedParam::getName();
	}
	[[nodiscard]] std::string_view getTitle() const override {
		const char* name = modfx::getRateName(soundEditor.currentModControllable->getModFXType());
		return name != nullptr ? std::string_view{name} : UnpatchedParam::getTitle();
	}
	void getColumnLabel(StringBuf& label) override {
		const char* name = modfx::getRateName(soundEditor.currentModControllable->getModFXType(), true);
		if (name == nullptr) {
			UnpatchedParam::getColumnLabel(label);
			return;
		}
		label.append(name);
	}
};
} // namespace deluge::gui::menu_item::mod_fx
