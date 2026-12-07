/*
 * Copyright © 2026 Synthstrom Audible Limited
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
#include "gui/l10n/l10n.h"
#include "gui/menu_item/file_selector.h"
#include "gui/menu_item/horizontal_menu.h"
#include "gui/menu_item/selection.h"
#include "gui/menu_item/submenu.h"
#include "gui/ui/sound_editor.h"
#include "gui/views/view.h"
#include "model/clip/instrument_clip.h"
#include "model/drum/drum.h"
#include "model/instrument/kit.h"
#include "model/model_stack.h"
#include "model/song/song.h"
#include "processing/sound/sound.h"
#include "processing/sound/sound_drum.h"
#include "processing/sound/sound_template.h"

namespace deluge::gui {

extern gui::menu_item::Submenu dxMenu;

} // namespace deluge::gui

using deluge::gui::dxMenu;

namespace deluge::gui::menu_item {

/// Sets a sound up for a style of playing (see SoundTemplate). Turning the encoder only picks a template; SELECT
/// applies it, and for Sample then opens the sample browser; BACK leaves without applying. It doesn't look at how the
/// sound is set up: it starts on ADSR and shows the last template chosen while the menu stays open on it.
class SoundTemplateSelection final : public Selection {
public:
	using Selection::Selection;

	deluge::vector<std::string_view> getOptions(OptType optType) override {
		(void)optType;
		using enum l10n::String;
		return {l10n::getView(STRING_FOR_ADSR), l10n::getView(STRING_FOR_TEMPLATE_DRUM), l10n::getView(STRING_FOR_MPE),
		        l10n::getView(STRING_FOR_SAMPLE), l10n::getView(STRING_FOR_DX7)};
	}

	void getColumnLabel(StringBuf& label) override {
		label.append(l10n::get(l10n::String::STRING_FOR_SOUND_TEMPLATE_SHORT));
	}

	// The horizontal menu re-reads every item each time it renders, so keep the template chosen until another item gets
	// the focus or the menu closes
	void readCurrentValue() override {
		if (!isFocused()) {
			setValue(SoundTemplate::ADSR);
		}
	}

	/// Turning the encoder only picks a template; SELECT applies it
	void writeCurrentValue() override {}

	bool usesAffectEntire() override { return true; }
	// Applying a template overwrites a lot, so only the SELECT button does it
	bool columnButtonActsAsSelect() override { return false; }

	MenuItem* selectButtonPress() override {
		auto chosen = getValue<SoundTemplate>();
		apply(chosen);

		if (chosen == SoundTemplate::SAMPLE) {
			return &file0SelectorMenu; // pick the sample, as a new kit row does
		}
		if (chosen == SoundTemplate::DX7) {
			return &dxMenu; // pick a patch, as SELECT on a DX7 oscillator does
		}
		if (soundEditor.getCurrentMenuItem() == this) {
			return nullptr; // back up a level, like other selections
		}
		readValueAgain();
		return NO_NAVIGATION;
	}

	void beginSession(MenuItem* navigatedBackwardFrom) override {
		setValue(SoundTemplate::ADSR);
		Selection::beginSession(navigatedBackwardFrom);
	}
	void parentMenuClosed() override { setValue(SoundTemplate::ADSR); }

private:
	[[nodiscard]] bool isFocused() const {
		return parent != nullptr ? parent->getCurrentItem() == this : soundEditor.getCurrentMenuItem() == this;
	}

	static void apply(SoundTemplate chosen) {
		if (currentUIMode == UI_MODE_HOLDING_AFFECT_ENTIRE_IN_SOUND_EDITOR && soundEditor.editingKitRow()) {
			Kit* kit = getCurrentKit();
			InstrumentClip* clip = getCurrentInstrumentClip();
			for (Drum* thisDrum = kit->firstDrum; thisDrum != nullptr; thisDrum = thisDrum->next) {
				// A kit shared by several clips can have drums with rows only in others, whose parameters this clip
				// doesn't have.
				if (thisDrum->type == DrumType::SOUND && clip->getNoteRowForDrum(thisDrum) != nullptr) {
					auto* soundDrum = static_cast<SoundDrum*>(thisDrum);
					char modelStackMemory[MODEL_STACK_MAX_SIZE];
					soundDrum->applyTemplate(chosen, getModelStackFromSoundDrum(modelStackMemory, soundDrum));
				}
			}
		}
		else {
			char modelStackMemory[MODEL_STACK_MAX_SIZE];
			soundEditor.currentSound->applyTemplate(chosen, soundEditor.getCurrentModelStack(modelStackMemory));
		}

		if (chosen == SoundTemplate::SAMPLE) {
			// Changing oscillator types can leave the editor on another oscillator's (or kit row's) range, so point it
			// at the one the browser will fill
			soundEditor.currentMultiRangeIndex = 0;
			soundEditor.currentMultiRange = soundEditor.currentSound->sources[0].ranges.getElement(0);
		}
		view.setKnobIndicatorLevels();
	}
};

} // namespace deluge::gui::menu_item
