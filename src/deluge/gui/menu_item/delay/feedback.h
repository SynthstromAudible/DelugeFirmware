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

#include "gui/menu_item/delay/amount_unpatched.h"
#include "model/mod_controllable/mod_controllable_audio.h"

namespace deluge::gui::menu_item::delay {

/// The delay's own feedback, on the amount's scale: past 24, it builds up
class Feedback final : public Amount_Unpatched {
public:
	using Amount_Unpatched::Amount_Unpatched;

	[[nodiscard]] bool isRelevant(ModControllableAudio* modControllable, int32_t whichThing) const override {
		return modControllable != nullptr && modControllable->delay.mode == DelayMode::FEEDBACK;
	}

	void getColumnLabel(StringBuf& label) override { label.append(l10n::get(l10n::String::STRING_FOR_FEEDBACK_SHORT)); }
};

} // namespace deluge::gui::menu_item::delay
