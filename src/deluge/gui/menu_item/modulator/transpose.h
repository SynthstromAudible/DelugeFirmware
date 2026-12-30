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
#include "gui/menu_item/formatted_title.h"
#include "gui/menu_item/paired_sound.h"
#include "gui/menu_item/source/transpose.h"
#include "model/instrument/kit.h"
#include "model/model_stack.h"
#include "model/song/song.h"
#include "processing/sound/sound.h"
#include "processing/sound/sound_drum.h"
#include "processing/sound/synth_mode_traits.h"

namespace deluge::gui::menu_item::modulator {

/// In SynthMode::VIRTUAL_ANALOG and PHYSICAL this is the modulator's ratio (Sound::analogWarpRatios): its pitch as a
/// ratio of its target's, in hundredths. Turning steps by halves, and below 1/2 by subharmonics (steppedWarpRatio()),
/// unless a finer or coarser digit is picked
class Transpose final : public source::Transpose, public FormattedTitle {
public:
	Transpose(l10n::String name, l10n::String title_format_str, int32_t newP, uint8_t source_id)
	    : source::Transpose(name, newP, source_id), FormattedTitle(title_format_str, source_id + 1),
	      ratio_title_(l10n::String::STRING_FOR_MOD_RATIO_MENU_TITLE, source_id + 1) {}

	[[nodiscard]] std::string_view getName() const override {
		return editingPairedSound() ? l10n::getView(l10n::String::STRING_FOR_RATIO) : source::Transpose::getName();
	}
	[[nodiscard]] std::string_view getTitle() const override {
		return editingPairedSound() ? ratio_title_.title() : FormattedTitle::title();
	}

	[[nodiscard]] int32_t getMinValue() const override {
		return editingPairedSound() ? 1 : source::Transpose::getMinValue();
	}
	[[nodiscard]] int32_t getMaxValue() const override {
		return editingPairedSound() ? kMaxWarpRatio : source::Transpose::getMaxValue();
	}

	void selectEncoderAction(int32_t offset) override {
		if (editingPairedSound() && getNumberEditSize() == kWarpRatioStep) {
			this->setValue(steppedWarpRatio(this->getValue(), offset));
			offset = 0; // it's moved
		}
		source::Transpose::selectEncoderAction(offset);
	}

	void renderInHorizontalMenu(const SlotPosition& slot) override {
		if (subharmonic() == 0) {
			source::Transpose::renderInHorizontalMenu(slot);
			return;
		}
		DEF_STACK_STRING_BUF(fraction, 10);
		getNotificationValue(fraction);
		hid::display::OLED::main.drawStringCentered(fraction.data(), slot.start_x,
		                                            slot.start_y + kHorizontalMenuSlotYOffset, kTextSpacingX,
		                                            kTextSpacingY, slot.width);
	}
	void getNotificationValue(StringBuf& valueBuf) override {
		if (subharmonic() == 0) {
			source::Transpose::getNotificationValue(valueBuf);
			return;
		}
		valueBuf.append("1/");
		valueBuf.appendInt(subharmonic());
	}

	void readCurrentValue() override {
		const Sound& sound = *soundEditor.currentSound;
		if (editingPairedSound()) {
			this->setValue(warpRatioHundredths(sound.analogWarpRatios[source_id_], sound.modulatorTranspose[source_id_],
			                                   sound.modulatorCents[source_id_]));
			return;
		}
		this->setValue(
		    computeCurrentValueForTranspose(sound.modulatorTranspose[source_id_], sound.modulatorCents[source_id_]));
	}

	bool usesAffectEntire() override { return true; }
	void writeCurrentValue() override {
		if (editingPairedSound()) {
			writeRatio(this->getValue());
			return;
		}
		int32_t transpose, cents;
		computeFinalValuesForTranspose(this->getValue(), &transpose, &cents);

		// If affect-entire button held, do whole kit
		if (currentUIMode == UI_MODE_HOLDING_AFFECT_ENTIRE_IN_SOUND_EDITOR && soundEditor.editingKitRow()) {

			Kit* kit = getCurrentKit();

			for (Drum* thisDrum = kit->firstDrum; thisDrum != nullptr; thisDrum = thisDrum->next) {
				if (thisDrum->type == DrumType::SOUND) {
					auto* soundDrum = static_cast<SoundDrum*>(thisDrum);

					// Every drum with modulators, whether or not its warp reads its ratio now (isRelevant()): it's
					// there for when its type does
					if (synth_mode::hasModulators(soundDrum->synthMode)) {
						char modelStackMemoryForSoundDrum[MODEL_STACK_MAX_SIZE];
						ModelStackWithSoundFlags* modelStackForSoundDrum =
						    getModelStackFromSoundDrum(modelStackMemoryForSoundDrum, soundDrum)->addSoundFlags();

						soundDrum->setModulatorTranspose(source_id_, transpose, modelStackForSoundDrum);
						soundDrum->setModulatorCents(source_id_, cents, modelStackForSoundDrum);
					}
				}
			}
		}
		// Or, the normal case of just one sound
		else {
			char modelStackMemory[MODEL_STACK_MAX_SIZE];
			ModelStackWithSoundFlags* modelStack = soundEditor.getCurrentModelStack(modelStackMemory)->addSoundFlags();

			soundEditor.currentSound->setModulatorTranspose(source_id_, transpose, modelStack);
			soundEditor.currentSound->setModulatorCents(source_id_, cents, modelStack);
		}
	}

	bool isRelevant(ModControllableAudio* modControllable, int32_t whichThing) const override {
		Sound* sound = static_cast<Sound*>(modControllable);
		// In the warper modes, only while the modulator's warp reads it
		return modulatorControlApplies(sound->synthMode, sound->analogWarpTypes[source_id_], WarperControl::RATIO);
	}

protected:
	void drawPixelsForOled() override {
		// A subharmonic as a fraction, but for while another digit is picked: then its digits, for the cursor
		if (subharmonic() == 0 || soundEditor.numberEditPos != getDefaultEditPos()) {
			source::Transpose::drawPixelsForOled();
			return;
		}
		DEF_STACK_STRING_BUF(fraction, 10);
		getNotificationValue(fraction);
		hid::display::OLED::main.drawStringCentred(fraction.data(), 20, kTextHugeSpacingX, kTextHugeSizeY);
	}

	/// The digit turning changes: a whole ratio's becomes a half's
	int32_t getNumberEditSize() override {
		const int32_t size = source::Transpose::getNumberEditSize();
		return editingPairedSound() && size == 2 * kWarpRatioStep ? kWarpRatioStep : size;
	}

private:
	/// The subharmonic the ratio's at, n for 1/n, or 0
	int32_t subharmonic() { return editingPairedSound() ? subharmonicOf(this->getValue()) : 0; }

	/// Sets the ratio: the kit's paired-source sounds' too if affect-entire is held
	void writeRatio(int32_t ratio) {
		if (currentUIMode == UI_MODE_HOLDING_AFFECT_ENTIRE_IN_SOUND_EDITOR && soundEditor.editingKitRow()) {
			for (Drum* drum = getCurrentKit()->firstDrum; drum != nullptr; drum = drum->next) {
				if (drum->type == DrumType::SOUND) {
					auto* soundDrum = static_cast<SoundDrum*>(drum);
					if (synth_mode::hasPairedSources(soundDrum->synthMode)) {
						soundDrum->analogWarpRatios[source_id_] = ratio;
					}
				}
			}
		}
		else {
			soundEditor.currentSound->analogWarpRatios[source_id_] = ratio;
		}
	}

	FormattedTitle ratio_title_;
};

} // namespace deluge::gui::menu_item::modulator
