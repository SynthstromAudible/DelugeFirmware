#include "base/notify/notice_queue.h"
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <initializer_list>
#include <string>

#include "cppspec.hpp"
#include "support/spec_main.h"

using namespace deluge::base::notify;

// clang-format off
describe notice_queue("notify::NoticeQueue", $ {
	it("pops in push order", _ {
		NoticeQueue q;
		Notice a{}; a.kind = Notice::Kind::Console; std::strcpy(a.text, "Undo");
		Notice b{}; b.kind = Notice::Kind::Error; b.error_code = 42;
		expect(q.push(a)).to_be_true();
		expect(q.push(b)).to_be_true();
		Notice out{};
		expect(q.pop(out)).to_be_true();
		expect(std::string(out.text)).to_equal("Undo");
		expect(q.pop(out)).to_be_true();
		expect(int(out.error_code)).to_equal(42);
		expect(q.pop(out)).to_be_false();
	});

	it("overwrites the oldest when full and says so", _ {
		NoticeQueue q;
		for (size_t i = 0; i < kNoticeCapacity; i++) {
			Notice n{}; n.error_code = int16_t(i);
			expect(q.push(n)).to_be_true();
		}
		Notice last{}; last.error_code = 99;
		expect(q.push(last)).to_be_false();
		Notice out{};
		expect(q.pop(out)).to_be_true();
		expect(int(out.error_code)).to_equal(1);        // 0 was overwritten
		expect(q.size()).to_equal(kNoticeCapacity - 1);
	});

	it("round-trips a text that exactly fills the buffer", _ {
		// Drain first: the global queue is process-wide and shared with every other spec in
		// this driver binary, so a prior example that called a notice_*() free function could
		// leave entries behind. This example only cares about the notice it pushes itself.
		Notice drained{};
		while (notices().pop(drained)) {}
		// 47 characters: the most Notice::text can hold alongside its NUL.
		const char* longest = "Transpose Interval: 12 Semitones, unclipped :-)";
		expect(std::strlen(longest)).to_equal(sizeof(Notice::text) - 1);
		notice_text(longest, Notice::Kind::Text, 3);
		Notice out{};
		expect(notices().pop(out)).to_be_true();
		expect(std::string(out.text)).to_equal(std::string(longest));
		expect(int(out.popup_type)).to_equal(3);
	});

	it("counts a drop when the global queue overflows behind a notice_* helper", _ {
		// The notice_*() helpers cannot return a failure -- their callers are model code with
		// nowhere to put it -- so they count it instead. dropped_notices() is a process-wide
		// counter that never resets, so this measures the delta, not the absolute value.
		Notice drained{};
		while (notices().pop(drained)) {}
		const uint32_t before = dropped_notices();

		// Exactly fills the ring: no drop yet.
		for (size_t i = 0; i < kNoticeCapacity; i++) {
			notice_error_code(int16_t(i));
		}
		expect(dropped_notices()).to_equal(before);

		// One past capacity overwrites the oldest, and the helper counts it.
		notice_error_code(99);
		expect(dropped_notices()).to_equal(before + 1);

		// The overwrite really happened: the oldest (0) is gone and the queue still holds
		// kNoticeCapacity - 1 entries plus the newcomer.
		Notice out{};
		expect(notices().pop(out)).to_be_true();
		expect(int(out.error_code)).to_equal(1);
		while (notices().pop(drained)) {}
	});

	it("copies and truncates text with a NUL", _ {
		Notice drained{};
		while (notices().pop(drained)) {}
		// 60 characters, i.e. past the 47 Notice::text can hold.
		notice_text("THIS PRESET NAME IS VERY MUCH LONGER THAN FORTY-SEVEN CHARS.", Notice::Kind::Text, 3);
		Notice out{};
		expect(notices().pop(out)).to_be_true();
		expect(std::strlen(out.text)).to_equal(sizeof(Notice::text) - 1);
		expect(std::string(out.text)).to_equal("THIS PRESET NAME IS VERY MUCH LONGER THAN FORTY");
		expect(int(out.popup_type)).to_equal(3);
	});

	it("notice_notification carries legacy's (title, value) pair, each half NUL-terminated", _ {
		// `HorizontalMenu::displayNotification`'s call, `display->displayNotification(
		// menuItem->getName(), notificationValueBuf.data())` (`horizontal_menu.cpp:342`).
		Notice drained{};
		while (notices().pop(drained)) {}
		notice_notification("Probability", "100%");
		Notice out{};
		expect(notices().pop(out)).to_be_true();
		expect(out.kind).to_equal(Notice::Kind::Notification);
		expect(std::string(out.notification_title())).to_equal("Probability");
		expect(std::string(out.notification_value())).to_equal("100%");
		expect(int(out.popup_type)).to_equal(0);
		expect(notices().pop(out)).to_be_false(); // one notice, not a title notice and a value notice
	});

	it("notice_notification with an empty value is a title-only notification", _ {
		Notice drained{};
		while (notices().pop(drained)) {}
		notice_notification("Probability", "");
		Notice out{};
		expect(notices().pop(out)).to_be_true();
		expect(std::string(out.notification_title())).to_equal("Probability");
		expect(std::string(out.notification_value())).to_equal("");
	});

	it("notice_notification gives the value priority when the pair does not fit, as legacy's "
	   "truncation loop does", _ {
		// `OLED::displayNotification` shortens `titleBuf` until the value fits beside it and never
		// shortens the value (`hid/display/oled.cpp:760-766`).
		Notice drained{};
		while (notices().pop(drained)) {}
		const std::string title(40, 'T');
		const std::string value(20, 'V');
		notice_notification(title, value);
		Notice out{};
		expect(notices().pop(out)).to_be_true();
		expect(std::string(out.notification_value())).to_equal(value);
		// 48 bytes: the title, its NUL, the 20-byte value and its NUL.
		expect(std::string(out.notification_title())).to_equal(std::string(sizeof(Notice::text) - 2 - 20, 'T'));
	});

	it("answers a popup's owner whether its popup is still up, until anything else takes the slot", _ {
		Notice out{};
		const auto drain = [&] { while (notices().pop(out)) {} };
		const PopupToken tempo = notice_popup("120 BPM", 0, false);
		expect(tempo).not_().to_equal(PopupToken{0});
		expect(popup_up(tempo)).to_equal(true);
		expect(notices().pop(out)).to_equal(true);
		expect(out.token).to_equal(tempo);
		expect(out.persistent).to_equal(false);
		drain();

		// A console line and the working animation are not the popup slot.
		notice_text("Undo", Notice::Kind::Console);
		notice_kind(Notice::Kind::Working);
		expect(popup_up(tempo)).to_equal(true);
		drain();

		// Another owner's popup takes the slot; the shell ending the first changes nothing for it.
		const PopupToken swing = notice_popup("SWING 50", 0, true);
		expect(swing).not_().to_equal(tempo);
		expect(popup_up(tempo)).to_equal(false);
		expect(popup_up(swing)).to_equal(true);
		popup_gone(tempo);
		expect(popup_up(swing)).to_equal(true);
		popup_gone(swing);
		expect(popup_up(swing)).to_equal(false);
		drain();

		// An anonymous popup, an error, a notification and a cancel each take the slot from the owner.
		for (const auto take : std::initializer_list<void (*)()>{
		         [] { notice_text("COPIED"); }, [] { notice_error_code(3); },
		         [] { notice_notification("LPF", "12"); }, [] { notice_kind(Notice::Kind::CancelPopup); }}) {
			const PopupToken mine = notice_popup("MINE", 0, false);
			take();
			expect(popup_up(mine)).to_equal(false);
			drain();
		}

		// A popup a scene shows itself takes the slot too.
		const PopupToken last = notice_popup("LAST", 0, false);
		popup_slot_taken();
		expect(popup_up(last)).to_equal(false);
		expect(popup_up(PopupToken{0})).to_equal(false);
		drain();
	});

	it("leaves the slot alone for a notice pushed to a queue of its own", _ {
		const PopupToken mine = notice_popup("MINE", 0, false);
		NoticeQueue q;
		Notice n{}; n.kind = Notice::Kind::Text;
		expect(q.push(n)).to_equal(true);
		expect(popup_up(mine)).to_equal(true);
		Notice out{};
		while (notices().pop(out)) {}
		popup_gone(mine);
	});

	it("says a working animation is up from its raise until a clear, drained or not", _ {
		Notice out{};
		while (notices().pop(out)) {}
		notice_kind(Notice::Kind::ClearWorking);
		expect(working_up()).to_equal(false);
		notice_text("Loading", Notice::Kind::Working);
		expect(working_up()).to_equal(true);
		while (notices().pop(out)) {}
		expect(working_up()).to_equal(true);
		notice_kind(Notice::Kind::ClearWorking);
		expect(working_up()).to_equal(false);
		while (notices().pop(out)) {}
	});

	it("counts each working raise, and nothing else, so a feature can tell whether another raised it since", _ {
		Notice out{};
		const uint32_t before = working_raises();
		notice_text("Loading", Notice::Kind::Working);
		expect(working_raises()).to_equal(before + 1);
		notice_kind(Notice::Kind::ClearWorking);
		notice_text("SAVED");
		expect(working_raises()).to_equal(before + 1);
		notice_text("Working", Notice::Kind::Working);
		expect(working_raises()).to_equal(before + 2);
		notice_kind(Notice::Kind::ClearWorking);
		while (notices().pop(out)) {}
	});
});

DELUGE_SPEC(notice_queue_spec, notice_queue)
