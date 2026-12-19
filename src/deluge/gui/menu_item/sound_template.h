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
#include "hid/display/display.h"
#include "model/clip/instrument_clip.h"
#include "model/drum/drum.h"
#include "model/instrument/kit.h"
#include "model/model_stack.h"
#include "model/song/song.h"
#include "modulation/patch/patch_cable_set.h"
#include "processing/sound/sound.h"
#include "processing/sound/sound_drum.h"
#include "processing/sound/sound_template.h"
#include <array>
#include <span>

namespace deluge::gui {

extern gui::menu_item::Submenu dxMenu;

} // namespace deluge::gui

using deluge::gui::dxMenu;

namespace deluge::gui::menu_item {

/// Sets a sound up for a style of playing (see SoundTemplate). Turning the encoder only picks a template; SELECT
/// applies it, and for Sample then opens the sample browser; BACK leaves without applying. It lists the templates for
/// the sound's synth mode (templatesFor()), and otherwise doesn't look at how the sound is set up: it starts on the
/// list's first and shows the last template chosen while the menu stays open on it.
class SoundTemplateSelection final : public Selection {
public:
	using Selection::Selection;

	deluge::vector<std::string_view> getOptions(OptType optType) override {
		(void)optType;
		deluge::vector<std::string_view> options;
		for (SoundTemplate t : templates()) {
			options.push_back(l10n::getView(name(t)));
		}
		return options;
	}

	void getColumnLabel(StringBuf& label) override {
		label.append(l10n::get(l10n::String::STRING_FOR_SOUND_TEMPLATE_SHORT));
	}

	// The horizontal menu re-reads every item each time it renders, so keep the template chosen until another item gets
	// the focus or the menu closes
	void readCurrentValue() override {
		if (!isFocused()) {
			setValue(0);
		}
	}

	/// Turning the encoder only picks a template; SELECT applies it
	void writeCurrentValue() override {}

	bool usesAffectEntire() override { return true; }
	// Applying a template overwrites a lot, so only the SELECT button does it
	bool columnButtonActsAsSelect() override { return false; }

	MenuItem* selectButtonPress() override {
		SoundTemplate chosen = this->chosen();
		if (!apply(chosen)) {
			// Nothing changed, so there's no sample or patch to pick. NO_NAVIGATION is the menus' marker value.
			return NO_NAVIGATION; // NOLINT(cppcoreguidelines-pro-type-cstyle-cast)
		}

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
		setValue(0);
		Selection::beginSession(navigatedBackwardFrom);
	}
	void parentMenuClosed() override { setValue(0); }

private:
	// The sound's synth mode's templates. With AFFECT ENTIRE held the drums can be in other modes; the list is the one
	// for the drum being edited, and templateFits() refuses nothing a drum's mode would
	static std::span<const SoundTemplate> templates() {
		return soundEditor.currentSound != nullptr ? templatesFor(soundEditor.currentSound->synthMode)
		                                           : templatesFor(SynthMode::SUBTRACTIVE);
	}
	[[nodiscard]] SoundTemplate chosen() {
		auto list = templates();
		auto index = static_cast<size_t>(getValue());
		return index < list.size() ? list[index] : list.front();
	}
	static l10n::String name(SoundTemplate t) {
		using enum l10n::String;
		switch (t) {
		case SoundTemplate::ADSR:
			return STRING_FOR_ADSR;
		case SoundTemplate::DRUM:
		case SoundTemplate::SID_DRUM:
			return STRING_FOR_TEMPLATE_DRUM;
		case SoundTemplate::MPE:
			return STRING_FOR_MPE;
		case SoundTemplate::SAMPLE:
			return STRING_FOR_SAMPLE;
		case SoundTemplate::DX7:
			return STRING_FOR_DX7;
		case SoundTemplate::SID_CHIP:
			return STRING_FOR_TEMPLATE_CHIP;
		case SoundTemplate::SID_ARP:
			return STRING_FOR_TEMPLATE_ARP;
		case SoundTemplate::SID_BASS:
			return STRING_FOR_TEMPLATE_BASS;
		case SoundTemplate::SID_LEAD:
			return STRING_FOR_TEMPLATE_LEAD;
		case SoundTemplate::SID_PWM:
			return STRING_FOR_TEMPLATE_PWM;
		case SoundTemplate::SID_SYNC:
			return STRING_FOR_TEMPLATE_SYNC;
		case SoundTemplate::SID_RING:
			return STRING_FOR_TEMPLATE_RING;
		}
		return STRING_FOR_ADSR;
	}

	[[nodiscard]] bool isFocused() const {
		return parent != nullptr ? parent->getCurrentItem() == this : soundEditor.getCurrentMenuItem() == this;
	}

	// Returns whether it applied the template.
	static bool apply(SoundTemplate chosen) {
		if (currentUIMode == UI_MODE_HOLDING_AFFECT_ENTIRE_IN_SOUND_EDITOR && soundEditor.editingKitRow()) {
			Kit* kit = getCurrentKit();
			InstrumentClip* clip = getCurrentInstrumentClip();
			auto each_sound = [&](auto&& action) {
				for (Drum* drum = kit->firstDrum; drum != nullptr; drum = drum->next) {
					// A kit shared by several clips can have drums with rows only in others, whose parameters this
					// clip doesn't have.
					if (drum->type == DrumType::SOUND && clip->getNoteRowForDrum(drum) != nullptr) {
						auto* sound_drum = static_cast<SoundDrum*>(drum);
						std::array<char, MODEL_STACK_MAX_SIZE> model_stack_memory{};
						if (!action(sound_drum, getModelStackFromSoundDrum(model_stack_memory.data(), sound_drum))) {
							return false;
						}
					}
				}
				return true;
			};
			// Every drum's template must fit before any drum changes, so the kit changes whole or not at all.
			PatchingReservation reservation;
			Error error = Error::NONE;
			if (!each_sound([&](SoundDrum* drum, ModelStackWithThreeMainThings* modelStack) {
				    error = drum->templateFits(chosen, modelStack, reservation);
				    return error == Error::NONE;
			    })) {
				display->displayError(error);
				return false;
			}
			each_sound([&](SoundDrum* drum, ModelStackWithThreeMainThings* modelStack) {
				return drum->applyTemplate(chosen, modelStack);
			});
		}
		else {
			char modelStackMemory[MODEL_STACK_MAX_SIZE];
			if (!soundEditor.currentSound->applyTemplate(chosen, soundEditor.getCurrentModelStack(modelStackMemory))) {
				return false;
			}
		}

		if (chosen == SoundTemplate::SAMPLE) {
			// Changing oscillator types can leave the editor on another oscillator's (or kit row's) range, so point it
			// at the one the browser will fill
			soundEditor.currentMultiRangeIndex = 0;
			soundEditor.currentMultiRange = soundEditor.currentSound->sources[0].ranges.getElement(0);
		}
		view.setKnobIndicatorLevels();
		return true;
	}
};

} // namespace deluge::gui::menu_item
