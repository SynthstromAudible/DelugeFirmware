/*
 * Copyright © 2024-2025 Owlet Records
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
#include "dsp/compressor/multiband.h"
#include "gui/l10n/l10n.h"
#include "gui/menu_item/decimal.h"
#include "gui/menu_item/selection.h"
#include "gui/menu_item/toggle.h"
#include "gui/ui/sound_editor.h"
#include "hid/buttons.h"
#include "hid/display/display.h"
#include "hid/display/oled.h"
#include "model/drum/drum.h"
#include "model/instrument/kit.h"
#include "model/mod_controllable/mod_controllable_audio.h"
#include "model/song/song.h"
#include "processing/sound/sound_drum.h"
#include "util/d_stringbuf.h"
#include "util/functions.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <string_view>

/// Menu items for the compressor's mode and for DOTT, the multiband compressor (dsp/compressor/multiband.h).
/// DOTT's settings live on its processor rather than in params, so these items read and write it directly. Holding
/// affect-entire on a kit row sets every sound in the kit.

namespace deluge::gui::menu_item::audio_compressor {

using deluge::dsp::MultibandCompressor;

/// Single-band or DOTT. Shown in both modes.
class Mode final : public Selection {
public:
	using Selection::Selection;
	bool usesAffectEntire() override { return true; }
	void readCurrentValue() override { this->setValue(soundEditor.currentModControllable->compressorMode); }
	void writeCurrentValue() override {
		const auto mode = this->getValue<CompressorMode>();
		bool allocated = true;
		if (currentUIMode == UI_MODE_HOLDING_AFFECT_ENTIRE_IN_SOUND_EDITOR && soundEditor.editingKitRow()) {
			for (Drum* drum = getCurrentKit()->firstDrum; drum != nullptr; drum = drum->next) {
				if (drum->type == DrumType::SOUND) {
					allocated &= static_cast<SoundDrum*>(drum)->setCompressorMode(mode);
				}
			}
		}
		else {
			allocated = soundEditor.currentModControllable->setCompressorMode(mode);
		}
		if (!allocated) {
			display->displayError(Error::INSUFFICIENT_RAM);
			readCurrentValue();
		}
	}
	deluge::vector<std::string_view> getOptions(OptType optType) override {
		(void)optType;
		return {l10n::getView(l10n::String::STRING_FOR_COMPRESSOR_SINGLE_BAND),
		        l10n::getView(l10n::String::STRING_FOR_DOTT)};
	}
};

namespace dott {

/// Calls fn(MultibandCompressor&) for the DOTT of each sound being edited: every sound in the kit while affect-entire
/// is held on a kit row, else the current sound, kit, audio clip or song. Allocates DOTT where it has to.
/// @return false if any of them was out of memory
template <typename Fn>
bool forEachTarget(Fn fn) {
	bool allocated = true;
	auto apply = [&](ModControllableAudio* target) {
		MultibandCompressor* comp = target->getOrCreateMultibandCompressor();
		if (comp == nullptr) {
			allocated = false;
			return;
		}
		fn(*comp);
	};
	if (currentUIMode == UI_MODE_HOLDING_AFFECT_ENTIRE_IN_SOUND_EDITOR && soundEditor.editingKitRow()) {
		for (Drum* drum = getCurrentKit()->firstDrum; drum != nullptr; drum = drum->next) {
			if (drum->type == DrumType::SOUND) {
				apply(static_cast<SoundDrum*>(drum));
			}
		}
	}
	else {
		apply(soundEditor.currentModControllable);
	}
	if (!allocated) {
		display->displayError(Error::INSUFFICIENT_RAM);
	}
	return allocated;
}

/// The DOTT being edited. Only DOTT's items call this, and they're only shown in DOTT mode, which has one.
inline MultibandCompressor& current() {
	return *soundEditor.currentModControllable->multibandCompressor;
}

/// A setting's 0 to ONE_Q31 value as a menu value of 0 to kMaxKnobPos
inline int32_t knobToMenu(q31_t knob) {
	return static_cast<int32_t>(std::clamp<int64_t>((static_cast<int64_t>(knob) + (1 << 23)) >> 24, 0, kMaxKnobPos));
}

/// A menu value of 0 to kMaxKnobPos as a 0 to ONE_Q31 setting
inline q31_t menuToKnob(int32_t value) {
	return (value >= kMaxKnobPos) ? ONE_Q31 : lshiftAndSaturate<24>(std::max(value, 0));
}

inline float linearToDB(float linear) {
	return 20.0f * std::log10(std::max(linear, 0.00001f));
}

/// A menu item that only applies in DOTT mode, and disappears in single-band mode
template <typename Base>
class Item : public Base {
public:
	using Base::Base;
	bool isRelevant(ModControllableAudio* modControllable, int32_t /*whichThing*/) const override {
		return modControllable != nullptr && modControllable->multibandCompressorOn();
	}
	[[nodiscard]] bool hideWhenIrrelevant() const override { return true; }
	bool usesAffectEntire() override { return true; }
};

/// A 0 to ONE_Q31 DOTT setting as a knob, 0 to kMaxKnobPos
class Value : public Item<DecimalWithoutScrolling> {
public:
	using Item::Item;
	void readCurrentValue() override { this->setValue(knobToMenu(getKnob(current()))); }
	void writeCurrentValue() override {
		const q31_t knob = menuToKnob(this->getValue());
		forEachTarget([&](MultibandCompressor& comp) { setKnob(comp, knob); });
	}
	[[nodiscard]] int32_t getMaxValue() const override { return kMaxKnobPos; }
	[[nodiscard]] int32_t getNumDecimalPlaces() const override { return 0; }
	[[nodiscard]] RenderingStyle getRenderingStyle() const override { return KNOB; }
	void getColumnLabel(StringBuf& label) override {
		if (columnLabel_ != nullptr) {
			label.append(columnLabel_);
		}
		else {
			Item::getColumnLabel(label);
		}
	}

protected:
	[[nodiscard]] virtual q31_t getKnob(const MultibandCompressor& comp) const = 0;
	virtual void setKnob(MultibandCompressor& comp, q31_t knob) = 0;
	/// A short label for the horizontal menu's column, in place of the name
	void setColumnLabel(char const* label) { columnLabel_ = label; }

private:
	char const* columnLabel_ = nullptr; ///< nullptr for the name
};

/// The crossover splitting DOTT's bands, ordered by CPU cost
class CrossoverType final : public Item<Selection> {
public:
	using Item::Item;
	void readCurrentValue() override { this->setValue(current().getCrossoverType()); }
	void writeCurrentValue() override {
		const auto type = static_cast<uint8_t>(this->getValue());
		forEachTarget([&](MultibandCompressor& comp) { comp.setCrossoverType(type); });
	}
	deluge::vector<std::string_view> getOptions(OptType optType) override {
		using enum l10n::String;
		if (optType == OptType::SHORT) {
			return {
			    l10n::getView(l10n::built_in::seven_segment, STRING_FOR_DOTT_CROSSOVER_AP6),      //<
			    l10n::getView(l10n::built_in::seven_segment, STRING_FOR_DOTT_CROSSOVER_QUIRKY),   //<
			    l10n::getView(l10n::built_in::seven_segment, STRING_FOR_DOTT_CROSSOVER_TWISTED),  //<
			    l10n::getView(l10n::built_in::seven_segment, STRING_FOR_DOTT_CROSSOVER_WEIRD),    //<
			    l10n::getView(l10n::built_in::seven_segment, STRING_FOR_DOTT_CROSSOVER_LR2_FAST), //<
			    l10n::getView(l10n::built_in::seven_segment, STRING_FOR_DOTT_CROSSOVER_LR2),      //<
			    l10n::getView(l10n::built_in::seven_segment, STRING_FOR_DOTT_CROSSOVER_LR4_FAST), //<
			    l10n::getView(l10n::built_in::seven_segment, STRING_FOR_DOTT_CROSSOVER_LR4),      //<
			    l10n::getView(l10n::built_in::seven_segment, STRING_FOR_DOTT_CROSSOVER_INVERTED), //<
			    l10n::getView(l10n::built_in::seven_segment, STRING_FOR_DOTT_CROSSOVER_TWIST3),   //<
			};
		}
		return {
		    l10n::getView(STRING_FOR_DOTT_CROSSOVER_AP6),      //<
		    l10n::getView(STRING_FOR_DOTT_CROSSOVER_QUIRKY),   //<
		    l10n::getView(STRING_FOR_DOTT_CROSSOVER_TWISTED),  //<
		    l10n::getView(STRING_FOR_DOTT_CROSSOVER_WEIRD),    //<
		    l10n::getView(STRING_FOR_DOTT_CROSSOVER_LR2_FAST), //<
		    l10n::getView(STRING_FOR_DOTT_CROSSOVER_LR2),      //<
		    l10n::getView(STRING_FOR_DOTT_CROSSOVER_LR4_FAST), //<
		    l10n::getView(STRING_FOR_DOTT_CROSSOVER_LR4),      //<
		    l10n::getView(STRING_FOR_DOTT_CROSSOVER_INVERTED), //<
		    l10n::getView(STRING_FOR_DOTT_CROSSOVER_TWIST3),   //<
		};
	}
	void getColumnLabel(StringBuf& label) override { label.append("TYPE"); }
};

/// Soft clipping on each band and the output
class SoftClip final : public Item<Toggle> {
public:
	using Item::Item;
	void readCurrentValue() override { this->setValue(current().isSoftClipEnabled()); }
	void writeCurrentValue() override {
		const bool on = this->getValue();
		forEachTarget([&](MultibandCompressor& comp) { comp.setSoftClipEnabled(on); });
	}
	void getColumnLabel(StringBuf& label) override { label.append("CLIP"); }
};

/// The ratio for all bands, moving each band's own ratio with it
class Ratio final : public Value {
public:
	using Value::Value;
	[[nodiscard]] float getDisplayValue() override {
		const float fraction = static_cast<float>(current().getLinkedRatio()) / ONE_Q31f;
		return (fraction >= 0.99f) ? 100.0f : 1.0f / (1.0f - fraction);
	}
	const char* getUnit() override { return " : 1"; }
	[[nodiscard]] int32_t getNumDecimalPlaces() const override { return 1; }

protected:
	[[nodiscard]] q31_t getKnob(const MultibandCompressor& comp) const override { return comp.getLinkedRatio(); }
	void setKnob(MultibandCompressor& comp, q31_t knob) override { comp.setAllRatios(knob); }
};

/// Wet/dry mix
class Blend final : public Value {
public:
	using Value::Value;
	[[nodiscard]] float getDisplayValue() override {
		return static_cast<float>(current().getBlend()) / ONE_Q31f * 100.0f;
	}
	const char* getUnit() override { return " %"; }

protected:
	[[nodiscard]] q31_t getKnob(const MultibandCompressor& comp) const override { return comp.getBlend(); }
	void setKnob(MultibandCompressor& comp, q31_t knob) override { comp.setBlend(knob); }
};

/// Attack for all bands
class Attack final : public Value {
public:
	Attack(l10n::String name, l10n::String title) : Value(name, title) { setColumnLabel("ATK"); }
	[[nodiscard]] float getDisplayValue() override { return current().getBand(0).getAttackMS(); }
	const char* getUnit() override { return "MS"; }
	[[nodiscard]] int32_t getNumDecimalPlaces() const override { return 1; }
	[[nodiscard]] RenderingStyle getRenderingStyle() const override { return ATTACK; }

protected:
	[[nodiscard]] q31_t getKnob(const MultibandCompressor& comp) const override { return comp.getLinkedAttack(); }
	void setKnob(MultibandCompressor& comp, q31_t knob) override { comp.setAllAttacks(knob); }
};

/// Release for all bands
class Release final : public Value {
public:
	Release(l10n::String name, l10n::String title) : Value(name, title) { setColumnLabel("REL"); }
	[[nodiscard]] float getDisplayValue() override { return current().getBand(0).getReleaseMS(); }
	const char* getUnit() override { return "MS"; }
	[[nodiscard]] RenderingStyle getRenderingStyle() const override { return RELEASE; }

protected:
	[[nodiscard]] q31_t getKnob(const MultibandCompressor& comp) const override { return comp.getLinkedRelease(); }
	void setKnob(MultibandCompressor& comp, q31_t knob) override { comp.setAllReleases(knob); }
};

/// Balance of upward and downward compression: below the middle favours upward, above it downward
class UpDownSkew final : public Value {
public:
	UpDownSkew(l10n::String name, l10n::String title) : Value(name, title) { setColumnLabel("SKEW"); }
	[[nodiscard]] float getDisplayValue() override {
		return static_cast<float>(this->getValue()) - (static_cast<float>(kMaxKnobPos) / 2.0f);
	}

protected:
	[[nodiscard]] q31_t getKnob(const MultibandCompressor& comp) const override { return comp.getUpDownSkew(); }
	void setKnob(MultibandCompressor& comp, q31_t knob) override { comp.setUpDownSkew(knob); }
};

/// Crossover between the low and mid bands, 50 Hz to 2 kHz
class LowCrossover final : public Value {
public:
	LowCrossover(l10n::String name, l10n::String title) : Value(name, title) { setColumnLabel("XLOW"); }
	[[nodiscard]] float getDisplayValue() override { return current().getLowCrossoverHz(); }
	const char* getUnit() override { return "HZ"; }

protected:
	[[nodiscard]] q31_t getKnob(const MultibandCompressor& comp) const override { return comp.getLowCrossoverKnob(); }
	void setKnob(MultibandCompressor& comp, q31_t knob) override { comp.setLowCrossoverKnob(knob); }
};

/// Crossover between the mid and high bands, 200 Hz to 8 kHz, and at least 100 Hz above the low one
class HighCrossover final : public Value {
public:
	HighCrossover(l10n::String name, l10n::String title) : Value(name, title) { setColumnLabel("XHIGH"); }
	[[nodiscard]] float getDisplayValue() override { return current().getHighCrossoverHz(); }
	const char* getUnit() override { return "HZ"; }

protected:
	[[nodiscard]] q31_t getKnob(const MultibandCompressor& comp) const override { return comp.getHighCrossoverKnob(); }
	void setKnob(MultibandCompressor& comp, q31_t knob) override { comp.setHighCrossoverKnob(knob); }
};

/// Gain after the bands are recombined: -inf at the bottom, 0 dB in the middle, +16 dB at the top
class OutputGain final : public Value {
public:
	OutputGain(l10n::String name, l10n::String title) : Value(name, title) { setColumnLabel("GAIN"); }
	[[nodiscard]] float getDisplayValue() override { return linearToDB(current().getOutputGainLinear()); }
	const char* getUnit() override { return "DB"; }
	[[nodiscard]] int32_t getNumDecimalPlaces() const override { return 1; }

protected:
	[[nodiscard]] q31_t getKnob(const MultibandCompressor& comp) const override { return comp.getOutputGain(); }
	void setKnob(MultibandCompressor& comp, q31_t knob) override { comp.setOutputGain(knob); }
};

constexpr std::array<char, 3> kBandPrefixes{'L', 'M', 'H'};

/// A setting of one band
template <size_t BAND>
class BandValue : public Value {
public:
	BandValue(l10n::String name, l10n::String title, char const* shortLabel) : Value(name, title) {
		label_[0] = kBandPrefixes[BAND];
		std::string_view(shortLabel).copy(&label_[1], label_.size() - 2);
		setColumnLabel(label_.data());
	}

private:
	std::array<char, 8> label_{};
};

/// A band's level after compression, like OTT's L/M/H faders: -inf at the bottom, 0 dB in the middle, +20 dB at the top
template <size_t BAND>
class BandLevel final : public BandValue<BAND> {
public:
	BandLevel(l10n::String name, l10n::String title) : BandValue<BAND>(name, title, "LVL") {}
	[[nodiscard]] float getDisplayValue() override {
		return linearToDB(current().getBand(BAND).getOutputLevelLinear());
	}
	const char* getUnit() override { return "DB"; }
	[[nodiscard]] int32_t getNumDecimalPlaces() const override { return 1; }

protected:
	[[nodiscard]] q31_t getKnob(const MultibandCompressor& comp) const override {
		return comp.getBand(BAND).getOutputLevel();
	}
	void setKnob(MultibandCompressor& comp, q31_t knob) override { comp.getBand(BAND).setOutputLevel(knob); }
};

/// A band's downward threshold. The compressor threshold moves all three together; this sets one against the others.
template <size_t BAND>
class BandThreshold final : public BandValue<BAND> {
public:
	BandThreshold(l10n::String name, l10n::String title) : BandValue<BAND>(name, title, "THR") {}
	[[nodiscard]] float getDisplayValue() override { return current().getBand(BAND).getThresholdForDisplay(); }
	const char* getUnit() override { return "DB"; }
	[[nodiscard]] RenderingStyle getRenderingStyle() const override { return BAR; }

protected:
	[[nodiscard]] q31_t getKnob(const MultibandCompressor& comp) const override {
		return comp.getBand(BAND).getThresholdDown();
	}
	void setKnob(MultibandCompressor& comp, q31_t knob) override { comp.getBand(BAND).setThresholdDown(knob); }
};

/// A band's ratio, upward and downward
template <size_t BAND>
class BandRatio final : public BandValue<BAND> {
public:
	BandRatio(l10n::String name, l10n::String title) : BandValue<BAND>(name, title, "RAT") {}
	[[nodiscard]] float getDisplayValue() override { return current().getBand(BAND).getRatioForDisplay(); }
	const char* getUnit() override { return " : 1"; }
	[[nodiscard]] int32_t getNumDecimalPlaces() const override { return 1; }

protected:
	[[nodiscard]] q31_t getKnob(const MultibandCompressor& comp) const override {
		return comp.getBand(BAND).getRatioDown();
	}
	void setKnob(MultibandCompressor& comp, q31_t knob) override {
		comp.getBand(BAND).setRatioDown(knob);
		comp.getBand(BAND).setRatioUp(knob);
	}
};

/// The gap between a band's downward and upward thresholds, where it's left alone
template <size_t BAND>
class BandBandwidth final : public BandValue<BAND> {
public:
	BandBandwidth(l10n::String name, l10n::String title) : BandValue<BAND>(name, title, "BW") {}
	[[nodiscard]] float getDisplayValue() override { return current().getBand(BAND).getBandwidthForDisplay(); }
	const char* getUnit() override { return "DB"; }
	[[nodiscard]] int32_t getNumDecimalPlaces() const override { return 1; }

protected:
	[[nodiscard]] q31_t getKnob(const MultibandCompressor& comp) const override {
		return comp.getBand(BAND).getBandwidth();
	}
	void setKnob(MultibandCompressor& comp, q31_t knob) override { comp.getBand(BAND).setBandwidth(knob); }
};

/// A knob of 8 named zones, each sweeping a different set of DOTT's inner settings, at 1024 steps.
/// A detent moves 8 steps (16 to a zone), or 1 with shift held. Holding the encoder down while turning it moves a
/// hidden phase offset instead, which reshapes how the zones' oscillations line up.
class ZoneValue : public Item<DecimalWithoutScrolling> {
public:
	using Item::Item;
	static constexpr int32_t kResolution = 1024;
	static constexpr int32_t kNumZones = 8;
	static constexpr int32_t kStepsPerZone = kResolution / kNumZones;
	static constexpr int32_t kCoarseStep = 8;

	void readCurrentValue() override {
		this->setValue(std::min(getKnob(current()) / (ONE_Q31 / kResolution), kResolution));
	}
	void writeCurrentValue() override {
		const int32_t value = this->getValue();
		const q31_t knob = (value >= kResolution) ? ONE_Q31 : value * (ONE_Q31 / kResolution);
		forEachTarget([&](MultibandCompressor& comp) { setKnob(comp, knob); });
	}
	[[nodiscard]] int32_t getMaxValue() const override { return kResolution; }
	[[nodiscard]] int32_t getNumDecimalPlaces() const override { return 0; }
	[[nodiscard]] RenderingStyle getRenderingStyle() const override { return KNOB; }

	void selectEncoderAction(int32_t offset) override {
		if (Buttons::isButtonPressed(hid::button::SELECT_ENC)) {
			Buttons::selectButtonPressUsedUp = true;
			const float phase = std::max(0.0f, getPhaseOffset() + (static_cast<float>(offset) * 0.1f));
			setPhaseOffset(phase);
			DEF_STACK_STRING_BUF(popup, 20);
			popup.append("OFFSET ");
			popup.appendInt(static_cast<int32_t>(std::lround(phase * 10.0f)));
			display->displayPopup(popup.c_str());
			suppressNotification_ = true;
			return;
		}
		const int32_t step = Buttons::isShiftButtonPressed() ? offset : offset * kCoarseStep;
		int32_t value = this->getValue() + step;
		if (wraps()) {
			// Past either end, go round to the other and move the phase offset a whole cycle
			if (value > kResolution) {
				value -= kResolution;
				setPhaseOffset(getPhaseOffset() + 1.0f);
			}
			else if (value < 0) {
				value += kResolution;
				setPhaseOffset(getPhaseOffset() - 1.0f);
			}
		}
		this->setValue(std::clamp(value, 0, kResolution));
		// Skips DecimalWithoutScrolling's, which would step the value again: only writes it and redraws
		Number::selectEncoderAction(offset); // NOLINT(bugprone-parent-virtual-call)
	}

	[[nodiscard]] bool showNotification() const override {
		const bool show = !suppressNotification_;
		suppressNotification_ = false;
		return show;
	}

	void getNotificationValue(StringBuf& valueBuf) override {
		valueBuf.append(getZoneName(zoneIndex()));
		valueBuf.append(" ");
		valueBuf.appendInt(positionInZone() * 100 / kStepsPerZone);
		valueBuf.append("%");
	}

	void renderInHorizontalMenu(const SlotPosition& slot) override {
		using namespace deluge::hid::display;
		OLED::main.drawStringCentered(getZoneName(zoneIndex()), slot.start_x, slot.start_y + kHorizontalMenuSlotYOffset,
		                              kTextSpacingX, kTextSpacingY, slot.width);
		// Position within the zone, as a small bar under its name
		constexpr int32_t k_bar_width = 20;
		constexpr int32_t k_bar_height = 3;
		const int32_t bar_x = slot.start_x + ((slot.width - k_bar_width) / 2);
		const int32_t bar_y = slot.start_y + kHorizontalMenuSlotYOffset + kTextSpacingY + 2;
		OLED::main.drawRectangle(bar_x, bar_y, bar_x + k_bar_width - 1, bar_y + k_bar_height - 1);
		const int32_t fill = positionInZone() * (k_bar_width - 2) / kStepsPerZone;
		if (fill > 0) {
			OLED::main.invertArea(bar_x + 1, fill, bar_y + 1, bar_y + k_bar_height - 2);
		}
	}

protected:
	[[nodiscard]] virtual q31_t getKnob(const MultibandCompressor& comp) const = 0;
	virtual void setKnob(MultibandCompressor& comp, q31_t knob) = 0;
	[[nodiscard]] virtual char const* getZoneName(int32_t zone) const = 0;
	/// Two letters for the 7-segment display
	[[nodiscard]] virtual char const* getShortZoneName(int32_t zone) const = 0;
	[[nodiscard]] virtual float getPhaseOffset() const = 0;
	virtual void setPhaseOffset(float phase) = 0;
	/// Whether turning past either end goes round to the other
	[[nodiscard]] virtual bool wraps() const { return false; }

	void drawPixelsForOled() override {
		using namespace deluge::hid::display;
		OLED::main.drawStringCentred(getZoneName(zoneIndex()), 18 + OLED_MAIN_TOPMOST_PIXEL, kTextHugeSpacingX,
		                             kTextHugeSizeY);
	}

	/// 7-segment: the zone's two letters and the position in it, e.g. "SY50"
	void drawActualValue(bool /*justDidHorizontalScroll*/ = false) override {
		const char* name = getShortZoneName(zoneIndex());
		const int32_t percent = positionInZone() * 99 / kStepsPerZone;
		const std::array<char, 5> buffer{name[0], name[1], static_cast<char>('0' + (percent / 10)),
		                                 static_cast<char>('0' + (percent % 10)), '\0'};
		display->setText(buffer.data());
	}

private:
	[[nodiscard]] int32_t zoneIndex() { return std::min(this->getValue() / kStepsPerZone, kNumZones - 1); }
	[[nodiscard]] int32_t positionInZone() { return this->getValue() - (zoneIndex() * kStepsPerZone); }

	mutable bool suppressNotification_ = false;
};

/// Character: which of DOTT's inner settings (stereo width, knee, detection speed, per-band timing and skew) its knob
/// sweeps, in 8 zones: Width, Timing, Skew, Punch, Air, Rich, OTT and OWLTT
class Character final : public ZoneValue {
public:
	using ZoneValue::ZoneValue;
	void getColumnLabel(StringBuf& label) override { label.append("CHAR"); }

protected:
	[[nodiscard]] q31_t getKnob(const MultibandCompressor& comp) const override { return comp.getCharacter(); }
	void setKnob(MultibandCompressor& comp, q31_t knob) override { comp.setCharacter(knob); }
	[[nodiscard]] char const* getZoneName(int32_t zone) const override {
		static constexpr std::array<char const*, kNumZones> k_names{"Width", "Timing", "Skew", "Punch",
		                                                            "Air",   "Rich",   "OTT",  "OWLTT"};
		return k_names[zone];
	}
	[[nodiscard]] char const* getShortZoneName(int32_t zone) const override {
		static constexpr std::array<char const*, kNumZones> k_names{"WI", "TI", "SK", "PU", "AI", "RI", "OT", "OW"};
		return k_names[zone];
	}
	[[nodiscard]] float getPhaseOffset() const override { return current().getFeelPhaseOffset(); }
	void setPhaseOffset(float phase) override { current().setFeelPhaseOffset(phase); }
};

/// Vibe: how the oscillations Character sweeps line up with each other, in 8 zones: Sync, Spread, Pairs, Cascade,
/// Invert, Pulse, Drift and Twist. Its top half also modulates the Twisted and Twist3 crossovers. It wraps round.
class Vibe final : public ZoneValue {
public:
	using ZoneValue::ZoneValue;

protected:
	[[nodiscard]] q31_t getKnob(const MultibandCompressor& comp) const override { return comp.getVibe(); }
	void setKnob(MultibandCompressor& comp, q31_t knob) override { comp.setVibe(knob); }
	[[nodiscard]] char const* getZoneName(int32_t zone) const override {
		static constexpr std::array<char const*, kNumZones> k_names{"Sync",   "Spread", "Pairs", "Cascade",
		                                                            "Invert", "Pulse",  "Drift", "Twist"};
		return k_names[zone];
	}
	[[nodiscard]] char const* getShortZoneName(int32_t zone) const override {
		static constexpr std::array<char const*, kNumZones> k_names{"SY", "SP", "PA", "CA", "IN", "PU", "DR", "TW"};
		return k_names[zone];
	}
	[[nodiscard]] float getPhaseOffset() const override { return current().getVibePhaseOffset(); }
	void setPhaseOffset(float phase) override { current().setVibePhaseOffset(phase); }
	[[nodiscard]] bool wraps() const override { return true; }
};

} // namespace dott

} // namespace deluge::gui::menu_item::audio_compressor
