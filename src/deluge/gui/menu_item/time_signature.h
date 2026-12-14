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

/// The time signature the Time signature menu edits. From a clip's menu: the one the clip follows - its own if it has
/// one, else its section's if the section has one, else the song's. A section's menu (opened from the section pad)
/// points it at that section instead.
class EditTarget {
public:
	/// The time signature shown. nullptr only with no current clip.
	static const TimeSignature* shown();
	/// The time signature an edit changes. nullptr only with no current clip. A section pointed at that follows the
	/// song gets its own first, a copy of the song's.
	static TimeSignature* edited();
	/// Point the menu at a section's time signature; -1 to follow the current clip again (the default).
	static void setSection(int32_t section) { section_ = section; }
	[[nodiscard]] static int32_t section() { return section_; }

private:
	static int32_t section_;
};

/// Which time signature an item edits: the one the menu's EditTarget points at, or the song's (from the song's menu).
enum class Scope : uint8_t { TARGET, SONG };

/// Where the clip's time signature comes from: the song's ("Song"), its section's ("Section N", only for a clip in a
/// section) or its own ("This clip"). Choosing the section or the clip starts it as a copy of the one it was following;
/// choosing the song also drops the section's own, for every clip in the section.
class Follows final : public Selection {
public:
	using Selection::Selection;
	enum Option : int32_t { SONG = 0, SECTION = 1, THIS_CLIP = 2 };

	void readCurrentValue() override;
	void writeCurrentValue() override;
	deluge::vector<std::string_view> getOptions(OptType optType = OptType::FULL) override;
	/// Only for a clip, edited from its own menu.
	[[nodiscard]] bool isRelevant(ModControllableAudio* modControllable, int32_t whichThing) const override;
	/// The option the clip follows, whichever options it is offered.
	[[nodiscard]] Option getOption() const;

private:
	std::array<char, 24> sectionName_{};
};

/// How many beats a bar has.
class Beats final : public Integer {
public:
	explicit Beats(l10n::String name, Scope scope = Scope::TARGET) : Integer(name), scope_(scope) {}
	void readCurrentValue() override;
	void writeCurrentValue() override;
	[[nodiscard]] int32_t getMinValue() const override { return kMinTimeSignatureBeats; }
	[[nodiscard]] int32_t getMaxValue() const override { return kMaxTimeSignatureBeats; }

private:
	Scope scope_;
};

/// The beat's note value: 2, 4, 8 or 16.
class Unit final : public Selection {
public:
	explicit Unit(l10n::String name, Scope scope = Scope::TARGET) : Selection(name), scope_(scope) {}
	void readCurrentValue() override;
	void writeCurrentValue() override;
	deluge::vector<std::string_view> getOptions(OptType optType = OptType::FULL) override;

private:
	Scope scope_;
};

extern Follows followsMenu;
extern Beats beatsMenu;
extern Unit unitMenu;
/// The song's own, in the song's menu.
extern Beats songBeatsMenu;
extern Unit songUnitMenu;

} // namespace deluge::gui::menu_item::time_signature
