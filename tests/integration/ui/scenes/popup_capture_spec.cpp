/// @file
/// @brief `spec::PopupCapture`: one event list for the two ways a popup reaches the screen, and what the user sees
///        alike whichever way it took.

#include "definitions_cxx.hpp"
#include "gui/l10n/l10n.h"
#include "support/popup_capture.h"

#include "base/notify/notice_queue.h"
#include "gui/l10n/strings.h"
#include "gui/ui/notify_drain.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "ui/shell/scene.h"

#include "cppspec.hpp"
#include "support/spec_main.h"

namespace {

using deluge::ui::scenes::spec::PopupCapture;
using deluge::ui::scenes::spec::PopupEvent;

/// @brief Empty the notice queue, which the capture watches but does not drain.
void drain_notices() {
	deluge::base::notify::Notice discard;
	while (deluge::base::notify::notices().pop(discard)) {}
}

/// @brief A scene's answer holding one `Popup` action for @p id.
deluge::ui::shell::Result popup_result(deluge::l10n::String id) {
	deluge::ui::shell::Result r;
	(void)r.actions.try_push_back(deluge::ui::shell::Action{.kind = deluge::ui::shell::Action::Kind::Popup,
	                                                        .popup_string = static_cast<uint16_t>(id)});
	return r;
}

} // namespace

// clang-format off
describe popup_capture_spec_body("spec::PopupCapture", $ {
	it("records a notice and a scene's Popup action as the same thing seen", _ {
		drain_notices();
		const std::string text = deluge::l10n::get(deluge::l10n::String::STRING_FOR_CLIP_LENGTH_ADJUSTED);
		PopupCapture capture;
		deluge::base::notify::notice_string(
		    static_cast<uint16_t>(deluge::l10n::String::STRING_FOR_CLIP_LENGTH_ADJUSTED));
		capture.take(popup_result(deluge::l10n::String::STRING_FOR_CLIP_LENGTH_ADJUSTED));
		const std::string seen = "popup: " + text;
		expect(capture.seen()).to_equal(std::vector<std::string>{seen, seen});
		expect(capture.events().size()).to_equal(size_t{2});
		expect(capture.events()[0].route).to_equal(PopupEvent::Route::NOTICE);
		expect(capture.events()[1].route).to_equal(PopupEvent::Route::ACTION);
		drain_notices();
	});

	it("sees a persistent text notice as a popup that stays", _ {
		drain_notices();
		PopupCapture capture;
		deluge::base::notify::Notice n{.kind = deluge::base::notify::Notice::Kind::Text, .persistent = true};
		std::string{"16TH-NOTES"}.copy(n.text, sizeof(n.text) - 1);
		(void)deluge::base::notify::notices().push(n);
		expect(capture.seen_text()).to_equal(std::string{"persistent: 16TH-NOTES\n"});
		drain_notices();
	});

	it("sees a banner, an error, a cancel and the working animation as the user does", _ {
		drain_notices();
		PopupCapture capture;
		deluge::base::notify::notice_notification("LPF MODE", "12DB");
		deluge::base::notify::notice_error_code(static_cast<int16_t>(Error::SD_CARD));
		deluge::base::notify::notice_kind(deluge::base::notify::Notice::Kind::CancelPopup);
		deluge::base::notify::notice_text("LOADING", deluge::base::notify::Notice::Kind::Working);
		expect(capture.seen())
		    .to_equal(std::vector<std::string>{"notification: LPF MODE\n12DB",
		                                       "error: " + std::to_string(static_cast<int32_t>(Error::SD_CARD)),
		                                       "cancel: ", "working: LOADING"});
		drain_notices();
	});

	it("records a notice once, when it is pushed, not again when it is drained", _ {
		drain_notices();
		PopupCapture capture;
		deluge::base::notify::notice_text("SAVED");
		deluge::base::notify::notice_notification("LPF MODE", "12DB");
		drain_notifications();
		expect(capture.seen()).to_equal(std::vector<std::string>{"popup: SAVED", "notification: LPF MODE\n12DB"});
	});

	it("records nothing when quiet", _ {
		drain_notices();
		{
			PopupCapture quiet{PopupCapture::Mode::QUIET};
			deluge::base::notify::notice_text("ANY");
			expect(quiet.events().empty()).to_equal(true);
		}
		drain_notices();
	});

	it("hands the notices back to an outer capture when an inner one goes", _ {
		drain_notices();
		PopupCapture outer;
		{
			PopupCapture inner;
			deluge::base::notify::notice_text("INNER");
			expect(inner.seen()).to_equal(std::vector<std::string>{"popup: INNER"});
		}
		deluge::base::notify::notice_text("OUTER");
		expect(outer.seen()).to_equal(std::vector<std::string>{"popup: OUTER"});
		drain_notices();
	});
});
// clang-format on

DELUGE_SPEC(popup_capture_spec, popup_capture_spec_body)
