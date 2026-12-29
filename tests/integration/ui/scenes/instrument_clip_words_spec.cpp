/// @file
/// @brief The instrument clip scene's own words against the legacy view's, as main words them: the quantize and
/// humanize popups at every
///        amount and reach, as `appendQuantizeMode` and `commandQuantizeNotes` word them; the nudge and drum name
///        popups as the view writes them.

#include "base/notify/popup_type.h"
#include "gui/l10n/l10n.h"
#include "gui/l10n/strings.h"
#include "ui/scenes/instrument_clip/words.h"
#include "ui/scenes/services/quantize_gesture.h"

#include <cstdint>
#include <cstdlib>
#include <string>
#include <utility>

#include <etl/string.h>

#include "cppspec.hpp"
#include "support/spec_main.h"

import deluge.base.text.number_format;

namespace ic = deluge::ui::scenes::instrument_clip;
namespace services = deluge::ui::scenes::services;

namespace {

/// @brief The reaches legacy worded a quantize for: one with the pressed rows, and one over the whole clip.
enum class LegacyMode : uint8_t { Quantize, QuantizeAll };

/// @brief `commandStartQuantize`'s popup text, as legacy's `appendQuantizeMode` worded it.
std::string legacy_start(int8_t direction, LegacyMode mode) {
	using deluge::l10n::String;
	const String s = mode == LegacyMode::Quantize
	                     ? (direction >= 0 ? String::STRING_FOR_QUANTIZE : String::STRING_FOR_HUMANIZE)
	                     : (direction >= 0 ? String::STRING_FOR_QUANTIZE_ALL : String::STRING_FOR_HUMANIZE_ALL);
	return std::string{deluge::l10n::get(s)};
}

/// @brief `commandQuantizeNotes`'s popup text at @p amount.
std::string legacy_amount(int8_t amount, LegacyMode mode) {
	etl::string<24> text;
	text.append(legacy_start(amount, mode).c_str());
	text.append(" ");
	std::array<char, 12> digits{};
	text.append(deluge::base::text::format_int(digits, std::abs(amount * 10)).data());
	text.append("%");
	return std::string{text.c_str()};
}

} // namespace

// clang-format off
describe instrument_clip_words("ui/scenes/instrument_clip words", $ {
	it("words a quantize as it starts and at every amount, either reach, as the legacy view does", _ {
		for (const auto& [mode, reach] : {std::pair{LegacyMode::Quantize, services::QuantizeReach::Held},
		                                  std::pair{LegacyMode::QuantizeAll, services::QuantizeReach::All}}) {
			for (int8_t direction : {int8_t{-1}, int8_t{1}}) {
				const services::QuantizeWords start = services::quantize_start_words(direction, reach);
				expect(start.text).to_equal(legacy_start(direction, mode));
				expect(static_cast<int32_t>(start.popup_type)).to_equal(static_cast<int32_t>(deluge::base::notify::PopupType::Quantize));
			}
			for (int8_t amount = -10; amount <= 10; ++amount) {
				const services::QuantizeWords p = services::quantize_words(amount, reach);
				expect(p.text).to_equal(legacy_amount(amount, mode));
				expect(static_cast<int32_t>(p.popup_type)).to_equal(static_cast<int32_t>(deluge::base::notify::PopupType::Quantize));
			}
		}
	});

	it("words a nudge as the legacy view does, one note or several", _ {
		expect(ic::nudge_popup(true, 1).text).to_equal(std::string{"Nudged notes right"});
		expect(ic::nudge_popup(true, -1).text).to_equal(std::string{"Nudged notes left"});
		expect(ic::nudge_popup(false, 12).text).to_equal(std::string{"Note nudge: 12"});
		expect(ic::nudge_popup(false, -5).text).to_equal(std::string{"Note nudge: -5"});
		expect(static_cast<int32_t>(ic::nudge_popup(false, 0).popup_type))
		    .to_equal(static_cast<int32_t>(deluge::base::notify::PopupType::General));
	});
});
// clang-format on

DELUGE_SPEC(instrument_clip_words_spec, instrument_clip_words)
