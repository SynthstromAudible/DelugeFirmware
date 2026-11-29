#pragma once

/// @file
/// @brief `PresetFolderReader` -- the browser the preset walks read folders through.
///
/// A walk (the next preset of a type, a stepped preset, a change-type's confirm, a new instrument's slot name) reads
/// one folder at a time through `Browser`'s own protected reads, the same ones a browser lists with. It is never
/// opened, so no listing of its own is ever active: the walks' reads count against no browser's listing, and an open
/// browser's navigation does not follow them.

#include "gui/ui/browser/browser.h"

namespace deluge::gui {
class ConfirmPreset;
class PresetNavigation;
class PresetWalk;
class SlotNameScan;
} // namespace deluge::gui

class PresetFolderReader final : public Browser {
	friend class deluge::gui::ConfirmPreset;
	friend class deluge::gui::PresetNavigation;
	friend class deluge::gui::PresetWalk;
	friend class deluge::gui::SlotNameScan;

public:
	PresetFolderReader() = default;
	UIType getUIType() override { return UIType::NONE; }
	void renderOLED(deluge::hid::display::oled_canvas::Canvas& /*canvas*/) override {}
	std::string getCurrentFilePath() override { return {}; }

protected:
	void enterKeyPress() override {}
};

extern PresetFolderReader presetFolderReader;
