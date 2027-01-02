/// @file
/// @brief `context_menu::present_window`: a descriptor and its selection, as the window the view draws.

#include "ui/scenes/context_menu/context_menu_scene.h"
#include "ui/scenes/context_menu/present_window.h"
#include "ui/scenes/menu/context.h"

#include <array>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "cppspec.hpp"
#include "support/spec_main.h"

import deluge.ui.l10n;
import deluge.ui.widgets.oled.popup;

namespace {

namespace cm = deluge::ui::scenes::context_menu;
using deluge::ui::l10n::TextId;

std::string text_string(TextId s) {
	return std::string{deluge::ui::l10n::c_str(s)};
}

std::vector<std::string> words(std::span<const std::string_view> options) {
	return {options.begin(), options.end()};
}

} // namespace

// clang-format off
describe context_menu_present_body("scenes::context_menu::present_window", $ {

	it("resolves the heading and the options into words, with no footer for a menu that has none", _ {
		const cm::Descriptor& d = cm::descriptor(cm::DescriptorId::ResetAll);
		cm::WindowText storage{};
		constexpr std::array<uint8_t, 1> available{0};
		const auto w = cm::present_window(d, deluge::ui::scenes::menu::MenuContext{}, available, {}, storage);
		expect(std::string{w.heading}).to_equal(text_string(TextId::AreYouSureQmark));
		expect(words(w.options)).to_equal(std::vector<std::string>{text_string(TextId::Ok)});
		expect(w.footer.has_value()).to_be_false();
	});

	it("shows only the available options, in order, and passes the selection through", _ {
		const cm::Descriptor& d = cm::descriptor(cm::DescriptorId::SampleBrowserSynth);
		cm::WindowText storage{};
		constexpr std::array<uint8_t, 2> available{0, 3};
		const auto w = cm::present_window(d, deluge::ui::scenes::menu::MenuContext{}, available,
		                                  cm::Selection{.option = 1, .scroll = 1}, storage);
		expect(words(w.options))
		    .to_equal(std::vector<std::string>{text_string(TextId::Multisamples), text_string(TextId::Wavetable)});
		expect(static_cast<int>(w.selected)).to_equal(1);
		expect(static_cast<int>(w.first)).to_equal(1);
	});

	it("asks the descriptor's footer, which answers none off an audio clip", _ {
		const cm::Descriptor& d = cm::descriptor(cm::DescriptorId::AudioSource);
		cm::WindowText storage{};
		constexpr std::array<uint8_t, 1> available{0};
		const auto w = cm::present_window(d, deluge::ui::scenes::menu::MenuContext{}, available, {}, storage);
		expect(w.footer.has_value()).to_be_false();
		expect(std::string{w.heading}).to_equal(text_string(TextId::AudioSource));
	});

	it("draws the macros' footer plain, as ConfigureSongMacros does, and the input selector's pointed", _ {
		// `ConfigureSongMacros::renderOLED` draws the selected macro's kind from x 22 with no arrow;
		// `AudioInputSelector::renderOLED` points an L arrow at the track's name from x 35.
		constexpr std::array<uint8_t, 1> available{0};
		cm::WindowText storage{};
		const auto macros = cm::present_window(cm::descriptor(cm::DescriptorId::SongMacros),
		                                       deluge::ui::scenes::menu::MenuContext{}, available, {}, storage);
		expect(static_cast<int>(macros.footer_style))
		    .to_equal(static_cast<int>(deluge::ui::widgets::oled::OptionFooter::Plain));
		cm::WindowText source_storage{};
		const auto source = cm::present_window(cm::descriptor(cm::DescriptorId::AudioSource),
		                                       deluge::ui::scenes::menu::MenuContext{}, available, {}, source_storage);
		expect(static_cast<int>(source.footer_style))
		    .to_equal(static_cast<int>(deluge::ui::widgets::oled::OptionFooter::Pointed));
	});
});
// clang-format on

DELUGE_SPEC(context_menu_present_spec, context_menu_present_body)
