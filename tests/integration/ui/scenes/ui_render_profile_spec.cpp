/// @file
/// @brief The graphics routine's two passes as profile spans on the `ui` channel: a pass that draws is one span, a
///        pass with nothing asked of it is none.
///
/// In the scenes spec because it runs the real `gui/ui/ui.cpp`, which this executable links through `deluge_app`.

#include "gui/ui/ui.h"

#include <string>
#include <vector>

#include "cppspec.hpp"
#include "support/spec_main.h"

import std;
import deluge.base.log;

/// @brief The graphics routine's pad and OLED steps (`gui/ui/ui.cpp`, no header).
void doAnyPendingGridRendering();
void doAnyPendingOLEDRendering();

namespace {

namespace log = deluge::log;
namespace site = deluge::site;

/// @brief The `ui` channel at trace for one example's scope, so its spans are recorded; back at debug after.
struct UiTraced {
	UiTraced() { log::set_level_from("ui=trace"); }
	~UiTraced() { log::set_level_from("ui=debug"); }
	UiTraced(const UiTraced&) = delete;
	UiTraced& operator=(const UiTraced&) = delete;
	UiTraced(UiTraced&&) = delete;
	UiTraced& operator=(UiTraced&&) = delete;
};

/// @brief Each span record's text on the `ui` channel, in order: a span's begin is its name, its end "".
std::vector<std::string> ui_spans(const log::Capture& logs) {
	std::vector<std::string> spans;
	for (const log::Record& r : logs.records()) {
		if (r.kind() == site::Kind::Span && r.channel() == "ui") {
			spans.push_back(r.text());
		}
	}
	return spans;
}

} // namespace

// clang-format off
describe ui_render_profile_spec_body("the graphics routine's passes, as spans on the ui channel", $ {

	before_each([] {
		clearPendingUIRendering();
		doAnyPendingOLEDRendering(); // settles any request an earlier example left
	});

	it("spans the OLED pass a UI asked for", _ {
		const UiTraced traced;
		renderUIsForOled();
		const log::Capture logs;
		doAnyPendingOLEDRendering();
		expect(ui_spans(logs)).to_equal(std::vector<std::string>{"oled", ""});
	});

	it("records no OLED span when nothing asked for a render", _ {
		const UiTraced traced;
		const log::Capture logs;
		doAnyPendingOLEDRendering();
		expect(ui_spans(logs)).to_equal(std::vector<std::string>{});
	});

	it("spans the pad pass rows asked for", _ {
		const UiTraced traced;
		renderingNeededRegardlessOfUI();
		const log::Capture logs;
		doAnyPendingGridRendering();
		expect(ui_spans(logs)).to_equal(std::vector<std::string>{"grid", ""});
	});

	it("records no pad span when no row asked for a render", _ {
		const UiTraced traced;
		const log::Capture logs;
		doAnyPendingGridRendering();
		expect(ui_spans(logs)).to_equal(std::vector<std::string>{});
	});

	it("records nothing while the ui channel is at its default level", _ {
		renderUIsForOled();
		renderingNeededRegardlessOfUI();
		const log::Capture logs;
		doAnyPendingGridRendering();
		doAnyPendingOLEDRendering();
		expect(ui_spans(logs)).to_equal(std::vector<std::string>{});
	});
});
// clang-format on

DELUGE_SPEC(ui_render_profile_spec, ui_render_profile_spec_body)
