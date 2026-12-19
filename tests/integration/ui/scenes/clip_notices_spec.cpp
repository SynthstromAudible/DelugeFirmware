/// @file
/// @brief What a clip screen's arms say, through the scenes' presenter: what CLEAR cleared, the CC a gold knob's
///        selection landed on, and a pattern browser refused.

#include "ui/scenes/bind/ports/clip_screen.h"
#include "ui/scenes/services/clip_notices.h"

#include "support/popup_capture.h"

#include <string>
#include <vector>

#include "cppspec.hpp"
#include "support/spec_main.h"

namespace bind = deluge::ui::scenes::bind;
namespace services = deluge::ui::scenes::services;

namespace {

/// @return What @p say says.
template <typename Say>
std::vector<std::string> said(Say say) {
	deluge::ui::scenes::spec::PopupCapture capture;
	say();
	return capture.seen();
}

} // namespace

// clang-format off
describe clip_notices("scenes::services clip_notices, the popups a clip screen's arms raise", $ {
	it("names what CLEAR cleared", _ {
		expect(said([] { services::show_clip_cleared(bind::ClearedWhat::Notes); }))
		    .to_equal(std::vector<std::string>{"popup: Notes cleared"});
		expect(said([] { services::show_clip_cleared(bind::ClearedWhat::Everything); }))
		    .to_equal(std::vector<std::string>{"popup: Clip cleared"});
	});

	it("names the CC a selection landed on, marks it automated, and says when none unused is left", _ {
		expect(said([] { services::show_midi_cc(bind::MidiCcName{.name = "CC 74"}); }))
		    .to_equal(std::vector<std::string>{"persistent: CC 74"});
		expect(said([] { services::show_midi_cc(bind::MidiCcName{.name = "CC 74", .automated = true}); }))
		    .to_equal(std::vector<std::string>{"persistent: CC 74\n(automated)"});
		expect(said([] { services::show_midi_cc(std::unexpected{bind::MidiCcRefusal::NoneUnused}); }))
		    .to_equal(std::vector<std::string>{"popup: No further unused MIDI params"});
		expect(said([] { services::show_midi_cc(std::nullopt); })).to_equal(std::vector<std::string>{});
	});

	it("keeps an automated CC's long name to the popup's thirty characters", _ {
		const std::vector<std::string> seen = said(
		    [] { services::show_midi_cc(bind::MidiCcName{.name = "Filter cutoff frequency", .automated = true}); });
		expect(seen).to_equal(std::vector<std::string>{"persistent: Filter cutoff frequency\n(autom"});
	});

	it("says a kit with no drum selected refused its pattern browser, and nothing for one that opened", _ {
		expect(said([] { services::show_pattern_refusal(std::unexpected{bind::PatternRefusal::NoDrum}); }))
		    .to_equal(std::vector<std::string>{"popup: No Drum Selected.."});
		expect(said([] { services::show_pattern_refusal(true); })).to_equal(std::vector<std::string>{});
	});
});
// clang-format on

DELUGE_SPEC(clip_notices_spec, clip_notices)
