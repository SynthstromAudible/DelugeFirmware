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
#include "definitions_cxx.hpp"
#include "gui/menu_item/patched_param/integer.h"
#include "gui/ui/sound_editor.h"
#include "model/mod_controllable/mod_controllable_audio.h"

namespace deluge::gui::menu_item::mod_fx {
class Rate final : public patched_param::Integer {
public:
	using patched_param::Integer::Integer;

	bool isRelevant(ModControllableAudio* modControllable, int32_t whichThing) const override {
		return modControllable->getModFXType() != ModFXType::NONE;
	}
	[[nodiscard]] std::string_view getName() const override {
		const char* name = modfx::getRateName(soundEditor.currentModControllable->getModFXType());
		return name != nullptr ? std::string_view{name} : patched_param::Integer::getName();
	}
	[[nodiscard]] std::string_view getTitle() const override {
		const char* name = modfx::getRateName(soundEditor.currentModControllable->getModFXType());
		return name != nullptr ? std::string_view{name} : patched_param::Integer::getTitle();
	}
	void getColumnLabel(StringBuf& label) override {
		const char* name = modfx::getRateName(soundEditor.currentModControllable->getModFXType(), true);
		if (name == nullptr) {
			patched_param::Integer::getColumnLabel(label);
			return;
		}
		label.append(name);
	}
};
} // namespace deluge::gui::menu_item::mod_fx
