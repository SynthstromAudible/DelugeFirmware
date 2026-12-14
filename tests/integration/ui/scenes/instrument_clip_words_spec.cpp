/// @file
/// @brief The instrument clip scene's own words against the legacy view's, as main words them: the quantize and
/// humanize popups at every
///        amount and reach, as `appendQuantizeMode` and `commandQuantizeNotes` word them; the nudge and drum name
///        popups as the view writes them.

#include "gui/l10n/l10n.h"
#include "gui/views/instrument_clip_root.h"
#include "hid/display/display.h"
#include "ui/scenes/instrument_clip/words.h"
#include "ui/scenes/services/quantize_gesture.h"
#include "util/etl_string.h"

#include "cppspec.hpp"

#include <cstdint>
#include <cstdlib>
#include <optional>
#include <string>
#include <utility>

#include <etl/string.h>

#include "support/spec_main.h"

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
	deluge::string::appendInt(text, std::abs(amount * 10));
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
				expect(static_cast<int32_t>(start.popup_type)).to_equal(static_cast<int32_t>(PopupType::QUANTIZE));
			}
			for (int8_t amount = -10; amount <= 10; ++amount) {
				const services::QuantizeWords p = services::quantize_words(amount, reach);
				expect(p.text).to_equal(legacy_amount(amount, mode));
				expect(static_cast<int32_t>(p.popup_type)).to_equal(static_cast<int32_t>(PopupType::QUANTIZE));
			}
		}
	});

	it("words a nudge as the legacy view does, one note or several", _ {
		expect(ic::nudge_popup(true, 1).text).to_equal(std::string{"Nudged notes right"});
		expect(ic::nudge_popup(true, -1).text).to_equal(std::string{"Nudged notes left"});
		expect(ic::nudge_popup(false, 12).text).to_equal(std::string{"Note nudge: 12"});
		expect(ic::nudge_popup(false, -5).text).to_equal(std::string{"Note nudge: -5"});
		expect(static_cast<int32_t>(ic::nudge_popup(false, 0).popup_type))
		    .to_equal(static_cast<int32_t>(PopupType::GENERAL));
	});

	it("pops up a drum's name, or NONE for a row with no drum, as drawDrumName does", _ {
		expect(ic::drum_name_popup("KICK").text).to_equal(std::string{"KICK"});
		expect(ic::drum_name_popup(std::nullopt).text).to_equal(std::string{"NONE"});
	});
});
// clang-format on

DELUGE_SPEC(instrument_clip_words_spec, instrument_clip_words)
