#pragma once

/// @file
/// @brief The drums an affect-entire write reaches, per setting, as legacy's loops pick them
/// (`gui/menu_item/**`'s `writeCurrentValue` over `kit->firstDrum`): a Target's fan_out_when.

#include "effects/settings.h"
#include "instruments/classic/words.h"
#include "plugin/types/setting.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>
#include <utility>

namespace deluge::ui::scenes::menu::fan_out {

namespace detail {
inline constexpr std::array<int32_t, 1> kPoly{std::to_underlying(instruments::classic::PolyphonyMode::Poly)};
inline constexpr std::array<int32_t, 1> kFm{std::to_underlying(instruments::classic::SynthMode::Fm)};
inline constexpr std::array<int32_t, 1> kSample{std::to_underlying(instruments::classic::OscType::Sample)};
inline constexpr auto kRingable = [] {
	std::array<int32_t, std::to_underlying(instruments::classic::OscType::Wavetable) + 1> types{};
	for (size_t i = 0; i < types.size(); ++i) {
		types[i] = static_cast<int32_t>(i);
	}
	return types;
}();
/// The stored index of choice @p word of effect row @p path (a filter's Off is not its mode's number).
constexpr int32_t effect_choice(std::string_view path, std::string_view word) {
	const plugin::SettingInfo& row = *plugin::find_setting(effects::kEffectSettings, path);
	for (size_t i = 0; i < row.choices.size(); ++i) {
		if (row.choices[i] == word) {
			return static_cast<int32_t>(i);
		}
	}
	return -1;
}
inline constexpr std::array<int32_t, 1> kLpfOff{effect_choice("lpfMode", "Off")};
inline constexpr std::array<int32_t, 1> kHpfOff{effect_choice("hpfMode", "Off")};
static_assert(kLpfOff[0] >= 0 && kHpfOff[0] >= 0);
} // namespace detail

/// `VoiceCount::writeCurrentValue` (`origin/main:src/deluge/gui/menu_item/voice/polyphony.h`): a polyphonic drum's
/// voice count.
inline constexpr std::array kPolyphonic{plugin::setting_is("polyphonic", detail::kPoly)};
/// `SynthModeSelection::writeCurrentValue` (`origin/main:src/deluge/gui/menu_item/synth_mode.h`): a drum whose two
/// oscillators could both be ring-modulated, whatever the mode written.
inline constexpr std::array kRingable{plugin::setting_is("osc1/type", detail::kRingable),
                                      plugin::setting_is("osc2/type", detail::kRingable)};
/// `Sync::writeCurrentValue` (`origin/main:src/deluge/gui/menu_item/osc/sync.h`): not FM, and neither oscillator a
/// sample.
inline constexpr std::array kOscSync{plugin::setting_is_not("mode", detail::kFm),
                                     plugin::setting_is_not("osc1/type", detail::kSample),
                                     plugin::setting_is_not("osc2/type", detail::kSample)};
/// `Transpose::writeCurrentValue` (`origin/main:src/deluge/gui/menu_item/modulator/transpose.h`),
/// `Destination::writeCurrentValue` (`origin/main:src/deluge/gui/menu_item/modulator/destination.h`): an FM drum.
inline constexpr std::array kFm{plugin::setting_is("mode", detail::kFm)};
/// `FilterRouting::writeCurrentValue` (`origin/main:src/deluge/gui/menu_item/filter_route.h`): both filters on.
inline constexpr std::array kBothFilters{plugin::setting_is_not("lpfMode", detail::kLpfOff),
                                         plugin::setting_is_not("hpfMode", detail::kHpfOff)};

} // namespace deluge::ui::scenes::menu::fan_out
