#pragma once

#include "gui/menu_item/decimal.h"
#include "storage/flash_storage.h"

namespace deluge::gui::menu_item {

class EncoderMultiplier final : public Decimal {
public:
	EncoderMultiplier(l10n::String name, uint16_t& setting, uint16_t maximum)
	    : Decimal(name), setting_(&setting), maximum_(maximum) {}

	void readCurrentValue() override { setValue(*setting_); }
	void writeCurrentValue() override { *setting_ = getValue(); }

protected:
	[[nodiscard]] int32_t getMinValue() const override { return FlashStorage::kMinEncoderMultiplier; }
	[[nodiscard]] int32_t getMaxValue() const override { return maximum_; }
	[[nodiscard]] int32_t getNumDecimalPlaces() const override { return 2; }
	[[nodiscard]] int32_t getDefaultEditPos() const override { return 1; } // Start on tenths.

private:
	uint16_t* setting_;
	uint16_t maximum_;
};

} // namespace deluge::gui::menu_item
