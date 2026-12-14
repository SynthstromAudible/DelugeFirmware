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

#pragma once

#include "gui/menu_item/integer.h"
#include "gui/menu_item/selection.h"
#include "model/time_signature.h"

#include <array>

namespace deluge::gui::menu_item::time_signature {

/// The time signature the Time signature menu edits. From a clip's menu: the clip's own if it has one, else its
/// section's. A section's menu (opened from the section pad) points it at that section instead.
class EditTarget {
public:
	/// nullptr only with no current clip. A clip only in the arrangement, which has no section, gets its own first.
	static TimeSignature* get();
	/// Point the menu at a section's time signature; -1 to follow the current clip again (the default).
	static void setSection(int32_t section) { section_ = section; }
	[[nodiscard]] static int32_t section() { return section_; }

private:
	static int32_t section_;
};

/// Whether the clip follows its section's time signature ("Section N") or has its own ("This clip").
class Follows final : public Selection {
public:
	using Selection::Selection;
	enum Option : int32_t { SECTION = 0, THIS_CLIP = 1 };

	void readCurrentValue() override;
	void writeCurrentValue() override;
	deluge::vector<std::string_view> getOptions(OptType optType = OptType::FULL) override;
	/// Only for a clip in a section, edited from its own menu.
	[[nodiscard]] bool isRelevant(ModControllableAudio* modControllable, int32_t whichThing) const override;

private:
	std::array<char, 24> sectionName_{};
};

/// How many beats a bar has.
class Beats final : public Integer {
public:
	using Integer::Integer;
	void readCurrentValue() override;
	void writeCurrentValue() override;
	[[nodiscard]] int32_t getMinValue() const override { return kMinTimeSignatureBeats; }
	[[nodiscard]] int32_t getMaxValue() const override { return kMaxTimeSignatureBeats; }
};

/// The beat's note value: 2, 4, 8 or 16.
class Unit final : public Selection {
public:
	using Selection::Selection;
	void readCurrentValue() override;
	void writeCurrentValue() override;
	deluge::vector<std::string_view> getOptions(OptType optType = OptType::FULL) override;
};

extern Follows followsMenu;
extern Beats beatsMenu;
extern Unit unitMenu;

} // namespace deluge::gui::menu_item::time_signature
