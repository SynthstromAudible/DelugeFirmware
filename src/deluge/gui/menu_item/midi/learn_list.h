// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "gui/menu_item/submenu.h"
#include "util/containers.h"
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
	explicit LearnList(LearnList* details = nullptr) : MenuItem(l10n::String::STRING_FOR_MAPPINGS), details(details) {}
	void beginSession(MenuItem* from) override;
	void selectEncoderAction(int32_t offset) override;
	MenuItem* selectButtonPress() override;
	void drawPixelsForOled() override;
	bool allowsLearnMode() override;
	void unlearnAction() override;
	std::string_view getTitle() const override;
	void endSession() override;
	void updateTotal();
	void drawName() override;
	void renderSubmenuItemTypeForOled(int32_t yPixel) override;
	int32_t getSubmenuItemTypeRenderLength() override;

private:
	void refresh();
	void redraw();
	LearnList* details;
	char totalText[12]{};
	int selected = 0;
	int category = 0;
	Output* categoryTrack = nullptr;
	Song* song = nullptr;
	std::string categoryTitle;
	deluge::vector<LearnListRow> rows;
};

class LearnMenu final : public Submenu {
public:
	using Submenu::Submenu;
	void beginSession(MenuItem* from) override;
};

extern LearnList learnListMenu;
} // namespace deluge::gui::menu_item::midi
