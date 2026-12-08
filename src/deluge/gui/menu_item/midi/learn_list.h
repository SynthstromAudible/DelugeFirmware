// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "gui/menu_item/submenu.h"
#include "util/containers.h"
#include <array>
#include <string>

class LearnedMIDI;
class Output;
class Song;

namespace deluge::gui::menu_item::midi {
struct LearnListRow {
	std::string text;
	const LearnedMIDI* mapping = nullptr;
	Output* track = nullptr;
	int count = 0;
	int group = 0;
};

class LearnList final : public MenuItem {
public:
	explicit LearnList(LearnList* details = nullptr) : MenuItem(l10n::String::STRING_FOR_MAPPINGS), details_(details) {}
	void beginSession(MenuItem* from) override;
	void selectEncoderAction(int32_t offset) override;
	MenuItem* selectButtonPress() override;
	void drawPixelsForOled() override;
	bool allowsLearnMode() override;
	void unlearnAction() override;
	[[nodiscard]] std::string_view getTitle() const override;
	void endSession() override;
	void updateTotal();
	void drawName() override;
	void renderSubmenuItemTypeForOled(int32_t yPixel) override;
	int32_t getSubmenuItemTypeRenderLength() override;

private:
	void refresh();
	void redraw();
	LearnList* details_;
	std::array<char, 12> total_text_{};
	int selected_ = 0;
	int category_ = 0;
	Output* category_track_ = nullptr;
	Song* song_ = nullptr;
	std::string category_title_;
	deluge::vector<LearnListRow> rows_;
};

class LearnMenu final : public Submenu {
public:
	LearnMenu(LearnList& mappings, MenuItem& follow, MenuItem& commands, MenuItem& transpose)
	    : Submenu(l10n::String::STRING_FOR_LEARN, {&mappings, &follow, &commands, &transpose}), mappings_(&mappings) {}
	void beginSession(MenuItem* from) override;

private:
	LearnList* mappings_;
};
} // namespace deluge::gui::menu_item::midi
