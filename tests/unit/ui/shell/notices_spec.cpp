#include "ui/shell/notices.h"
#include "ui/shell/scene_stack.h"
#include "ui/widgets/grid/frame.h"
#include "ui/widgets/oled/text.h"
#include "unit/ui/gfx/support/golden.h"
#include "unit/ui/widgets/support/frames.h"

#include "cppspec.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <optional>
#include <span>
#include <string>
#include <string_view>

#include "support/printers/rgb_printer.h"
#include "support/printers/scene_printer.h"
#include "support/spec_main.h"
using namespace deluge::ui::shell;
using deluge::base::notify::Notice;
using deluge::base::notify::NoticeQueue;

namespace {

/// @brief A `notify::Notice` with \p text and \p popup_type copied into its own 48-byte buffer,
///        of kind \p kind.
Notice make_notice(Notice::Kind kind, std::string_view text = {}, uint8_t popup_type = 0, int16_t error_code = 0,
                   bool persistent = false) {
	Notice n{};
	n.kind = kind;
	n.popup_type = popup_type;
	n.error_code = error_code;
	n.persistent = persistent;
	const size_t len = std::min(text.size(), sizeof(n.text) - 1);
	std::memcpy(n.text, text.data(), len);
	n.text[len] = '\0';
	return n;
}

/// Legacy's `Error::NONE`/`Error::ABORTED_BY_USER`, mirrored numerically on the same terms as
/// `notices.cpp`'s own `kErrorNone`/`kErrorAbortedByUser` (see that file's citation of
/// `Error` in `definitions_cxx.hpp`) -- kept as a separate copy here rather than reused from
/// `notices.cpp`'s anonymous namespace, so the spec pins the *values* `Notices::drain` is
/// contractually bound to suppress, not merely whatever constant the implementation happens to
/// define.
constexpr int16_t kErrorNone = 0;
constexpr int16_t kErrorAbortedByUser = 19;

/// @brief A board profile with fixed `text`/`error_text` lookups, so `Notices::drain` has
///        something to resolve string/error ids through without reaching into l10n or `Error`.
BoardProfile fixed_lookup_profile() {
	static constexpr auto text_fn = +[](uint16_t) -> std::string_view { return "STRING"; };
	static constexpr auto error_fn = +[](int16_t) -> std::string_view { return "ERROR TEXT"; };
	BoardProfile p{};
	p.text = text_fn;
	p.error_text = error_fn;
	return p;
}

/// @brief A trivial application-shaped scene, standing in for "some scene the application
///        legitimately pushed" wherever a test needs one above a live notice -- registered at
///        `SceneKind::FirstApp`, a kind this Rig otherwise never uses.
///
/// `SceneKind::Console` is not neutral for this: it has its own expiry-driven `remove()`, so a
/// `tick()` call excises a stand-in `Console` that was never `append()`-ed to (no active lines)
/// exactly as eagerly as a real one that expired, which is correct for a real console strip and
/// wrong for a scene standing in for something else entirely.
///
/// It registers under `FirstApp`: the point of this scene is that an *application* pushed
/// it, and `FirstApp` is the first kind an application may register.
class OtherScene final : public Scene {
public:
	SceneKind kind() const override { return SceneKind::FirstApp; }
	Result handle(const UiEvent&, const UiContext&) override { return Result::unhandled(); }
};

/// @brief The kind of a second neutral application scene, for a base beneath the overlays.
constexpr SceneKind kBaseKind = static_cast<SceneKind>(static_cast<uint8_t>(SceneKind::FirstApp) + 1);

/// @brief A second neutral stand-in, which no notice raises or removes.
class BaseScene final : public Scene {
public:
	SceneKind kind() const override { return kBaseKind; }
	Result handle(const UiEvent&, const UiContext&) override { return Result::unhandled(); }
};

/// @brief The kind of an application's own popup in the one slot, as the knob value popup is.
constexpr SceneKind kSlotKind = static_cast<SceneKind>(static_cast<uint8_t>(SceneKind::FirstApp) + 2);

/// @brief An application's popup in the one popup slot, which its owner pushes itself.
class SlotScene final : public Scene {
public:
	SceneKind kind() const override { return kSlotKind; }
	bool in_popup_slot() const override { return true; }
	bool input_transparent() const override { return true; }
	Result handle(const UiEvent&, const UiContext&) override { return Result::unhandled(); }
};

/// @brief Whether @p stack holds a scene of @p kind.
bool stacked(const SceneStack& stack, SceneKind kind) {
	return std::ranges::any_of(stack.scenes(), [kind](const Scene* scene) { return scene->kind() == kind; });
}

/// @brief A registry, stack, the three overlay scenes, a neutral stand-in scene and a `Notices`
///        wired over them, with no `Shell`. A real
///        `notify::NoticeQueue`, constructed directly rather than via the process-global
///        `notices()`, is a separate member each spec pushes into and hands to `drain()`.
struct Rig {
	BoardProfile profile;
	PopupScene popup;
	ConsoleScene console;
	WorkingScene working;
	NotificationScene notification;
	OtherScene other;
	BaseScene base;
	SlotScene slot;
	/// Indices 1=Popup, 2=Console, 3=Working (Null is 0, unused) and `FirstApp` for the stand-in.
	/// Full length rather than "just the slots used": `FirstApp` is 16, and a shorter array made
	/// the stand-in's registration an out-of-bounds write the moment it moved off `Boot`.
	std::array<Scene*, deluge::ui::shell::kMaxSceneKinds> table{};
	SceneRegistry reg{};
	SceneStack stack{reg};
	Notices notices{stack, profile, popup, console, working, notification};
	NoticeQueue queue;

	/// @param p The board profile `Notices` resolves ids through; the default has both lookups
	///          wired, and `BoardProfile{}` is the null-lookup board every shipping profile is
	///          today.
	explicit Rig(BoardProfile p = fixed_lookup_profile()) : profile(p) {
		table[static_cast<size_t>(SceneKind::Popup)] = &popup;
		table[static_cast<size_t>(SceneKind::Console)] = &console;
		table[static_cast<size_t>(SceneKind::Working)] = &working;
		table[static_cast<size_t>(SceneKind::Notification)] = &notification;
		table[static_cast<size_t>(SceneKind::FirstApp)] = &other;
		table[static_cast<size_t>(kBaseKind)] = &base;
		table[static_cast<size_t>(kSlotKind)] = &slot;
		reg.by_kind = std::span<Scene* const>{table};
	}

	Rig(const Rig&) = delete;
	Rig& operator=(const Rig&) = delete;
};

/// @brief A `Notice::Kind::Notification` carrying @p title and @p value, built by hand in the
///        "<title>\0<value>\0" layout `Notice::value_at` documents -- not through
///        `notify::notice_notification`, so these examples pin what `Notices::drain` reads, not
///        whatever the helper happens to write.
Notice make_notification(std::string_view title, std::string_view value) {
	Notice n{};
	n.kind = Notice::Kind::Notification;
	std::memcpy(n.text, title.data(), title.size());
	n.text[title.size()] = '\0';
	n.value_at = static_cast<uint8_t>(title.size() + 1);
	std::memcpy(n.text + n.value_at, value.data(), value.size());
	n.text[n.value_at + value.size()] = '\0';
	return n;
}

/// @brief Records every call a `NotificationSink` receives.
struct SinkSpy {
	static inline int shows = 0;
	static inline int cancels = 0;
	static inline int popup_cancels = 0;
	static inline int working_removals = 0;
	static inline std::string title;
	static inline std::string value;
	static void show(const char* t, const char* v) {
		shows++;
		title = t;
		value = v;
	}
	static void cancel() { cancels++; }
	static void cancel_popup() { popup_cancels++; }
	static void remove_working() { working_removals++; }
};

/// @brief Installs `SinkSpy` for one example's scope, and always takes it back down.
struct InstalledSink {
	NotificationSink sink{.show = &SinkSpy::show,
	                      .cancel = &SinkSpy::cancel,
	                      .cancel_popup = &SinkSpy::cancel_popup,
	                      .remove_working = &SinkSpy::remove_working};
	InstalledSink() {
		SinkSpy::shows = 0;
		SinkSpy::cancels = 0;
		SinkSpy::popup_cancels = 0;
		SinkSpy::working_removals = 0;
		SinkSpy::title.clear();
		SinkSpy::value.clear();
		set_notification_sink(&sink);
	}
	~InstalledSink() { set_notification_sink(nullptr); }
	InstalledSink(const InstalledSink&) = delete;
	InstalledSink& operator=(const InstalledSink&) = delete;
};

/// @return Whether a scene of kind @p kind is anywhere on @p r's stack.
bool stacked(Rig& r, SceneKind kind) {
	for (Scene* scene : r.stack.scenes()) {
		if (scene->kind() == kind) {
			return true;
		}
	}
	return false;
}

} // namespace

// clang-format off
describe shell_notices("shell::Notices", $ {
	it("a Text notice pushes the popup scene with the text and a General timeout", _ {
		Rig r;
		(void)r.queue.push(make_notice(Notice::Kind::Text, "SAVED"));

		r.notices.drain(r.queue, 0);

		expect(r.stack.top().kind()).to_equal(SceneKind::Popup);
		expect(std::string(r.notices.last_popup_text())).to_equal(std::string("SAVED"));

		// Not yet expired one ms before the deadline.
		r.notices.tick(r.notices.timeout_for(1) - 1, 0);
		expect(r.stack.top().kind()).to_equal(SceneKind::Popup);

		r.notices.tick(r.notices.timeout_for(1) + 1, 0);
		expect(r.stack.top().kind()).not_().to_equal(SceneKind::Popup);
	});

	it("a second notice replaces the popup's text without pushing twice", _ {
		Rig r;
		(void)r.queue.push(make_notice(Notice::Kind::Text, "FIRST"));
		r.notices.drain(r.queue, 0);
		expect(r.stack.depth()).to_equal(size_t(1));

		(void)r.queue.push(make_notice(Notice::Kind::Text, "SECOND"));
		r.notices.drain(r.queue, 10);

		expect(r.stack.depth()).to_equal(size_t(1)); // still just the one popup, not pushed twice
		expect(r.stack.top().kind()).to_equal(SceneKind::Popup);
		expect(std::string(r.notices.last_popup_text())).to_equal(std::string("SECOND"));
	});

	it("Error uses error_text and popup_type 0 maps to General", _ {
		Rig r;
		(void)r.queue.push(make_notice(Notice::Kind::Error, {}, /*popup_type=*/0, /*error_code=*/7));

		r.notices.drain(r.queue, 0);

		expect(r.stack.top().kind()).to_equal(SceneKind::Popup);
		expect(std::string(r.notices.last_popup_text())).to_equal(std::string("ERROR TEXT"));

		// Popup_type 0 mapped to General (Framed): rendering shows a border, unlike Notification.
		deluge::ui::test::Rig48 general;
		r.popup.render_oled(SurfaceRole::Main, general.frame);
		deluge::ui::test::Rig48 notification;
		r.popup.show("ERROR TEXT", /*popup_type=*/10, 0, r.notices.timeout_for(10));
		r.popup.render_oled(SurfaceRole::Main, notification.frame);
		expect(general.pbm()).not_().to_equal(notification.pbm());
	});

	it("Error suppresses NONE and ABORTED_BY_USER, exactly as OLED::displayError does", _ {
		// `OLED::displayError` (`oled.cpp`): `switch (error) { case Error::NONE: case Error::ABORTED_BY_USER:
		// return; ... }` -- displayPopup is never reached for either code.
		Rig r;
		(void)r.queue.push(make_notice(Notice::Kind::Error, {}, /*popup_type=*/0, kErrorNone));
		r.notices.drain(r.queue, 0);
		expect(r.stack.depth()).to_equal(size_t(0));

		(void)r.queue.push(make_notice(Notice::Kind::Error, {}, /*popup_type=*/0, kErrorAbortedByUser));
		r.notices.drain(r.queue, 0);
		expect(r.stack.depth()).to_equal(size_t(0));

		// A code that is neither still shows, through the same profile.error_text lookup.
		(void)r.queue.push(make_notice(Notice::Kind::Error, {}, /*popup_type=*/0, /*error_code=*/7));
		r.notices.drain(r.queue, 0);
		expect(r.stack.top().kind()).to_equal(SceneKind::Popup);
		expect(std::string(r.notices.last_popup_text())).to_equal(std::string("ERROR TEXT"));
	});

	it("a persistent text notice stays; a later notice replaces it and re-arms the timeout", _ {
		// Legacy's persistent popup (`OLED::popupText` with `persistent`, `oled.cpp`) never sets TimerName::DISPLAY,
		// so it never expires on its own.
		Rig r;
		(void)r.queue.push(make_notice(Notice::Kind::Text, "WARNING", 0, 0, true));
		r.notices.drain(r.queue, 0);
		expect(r.stack.top().kind()).to_equal(SceneKind::Popup);
		expect(std::string(r.notices.last_popup_text())).to_equal(std::string("WARNING"));

		// Stays up across a tick far past the ordinary (non-persistent) timeout.
		r.notices.tick(r.notices.timeout_for(1) * 100, 0);
		expect(r.stack.top().kind()).to_equal(SceneKind::Popup);
		expect(std::string(r.notices.last_popup_text())).to_equal(std::string("WARNING"));

		// A later, non-persistent notice replaces it and re-arms the ordinary timeout -- no
		// special "cancel persistence" step, exactly as legacy's OLED::popupText unconditionally
		// re-decides persistence on every call (`oled.cpp`).
		(void)r.queue.push(make_notice(Notice::Kind::Text, "SAVED"));
		r.notices.drain(r.queue, r.notices.timeout_for(1) * 100);
		expect(r.stack.depth()).to_equal(size_t(1)); // still just the one popup
		expect(std::string(r.notices.last_popup_text())).to_equal(std::string("SAVED"));

		const uint32_t now = r.notices.timeout_for(1) * 100;
		r.notices.tick(now + r.notices.timeout_for(1) + 1, 0);
		expect(r.stack.top().kind()).not_().to_equal(SceneKind::Popup); // expires now that it isn't persistent
	});

	it("CancelPopup ends a still-persistent popup too", _ {
		Rig r;
		(void)r.queue.push(make_notice(Notice::Kind::Text, "WARNING", 0, 0, true));
		r.notices.drain(r.queue, 0);
		r.notices.tick(1'000'000, 0); // would never expire on its own
		expect(r.stack.top().kind()).to_equal(SceneKind::Popup);

		(void)r.queue.push(make_notice(Notice::Kind::CancelPopup));
		r.notices.drain(r.queue, 1'000'000);
		expect(r.stack.top().kind()).not_().to_equal(SceneKind::Popup);
	});

	it("a null text/error lookup shows the id as digits, not an empty box", _ {
		// `deluge_profile()` -- the real board -- leaves both hooks null until the l10n table and its
		// wiring exist, so this is the shipping path, not a corner. An empty string
		// here would draw a correctly framed, correctly sized, completely blank popup: an SD write
		// failure would be unreportable.
		Rig r{BoardProfile{}};
		Notice text = make_notice(Notice::Kind::Text);
		text.string_id = 42;
		(void)r.queue.push(text);
		r.notices.drain(r.queue, 0);
		expect(r.stack.top().kind()).to_equal(SceneKind::Popup);
		expect(std::string(r.notices.last_popup_text())).to_equal(std::string("42"));

		(void)r.queue.push(make_notice(Notice::Kind::Error, {}, /*popup_type=*/0, /*error_code=*/7));
		r.notices.drain(r.queue, 0);
		expect(std::string(r.notices.last_popup_text())).to_equal(std::string("7"));

		// A negative error code keeps its sign rather than wrapping through the unsigned path.
		(void)r.queue.push(make_notice(Notice::Kind::Error, {}, /*popup_type=*/0, /*error_code=*/-273));
		r.notices.drain(r.queue, 0);
		expect(std::string(r.notices.last_popup_text())).to_equal(std::string("-273"));
	});

	it("the popup and console lifetimes survive the uint32 clock wrap", _ {
		// 256 ms before the millisecond clock wraps: every deadline armed here lands on the far
		// side of it, and an absolute `now_ms >= deadline` compare reads those wrapped (tiny)
		// deadlines as long past -- the popup flashes and vanishes on the next tick, and a console
		// line is skipped on its very first render.
		constexpr uint32_t kNearWrap = 0xFFFFFF00u;
		Rig r;
		(void)r.queue.push(make_notice(Notice::Kind::Text, "SAVED"));
		r.notices.drain(r.queue, kNearWrap);
		expect(r.stack.top().kind()).to_equal(SceneKind::Popup);

		// Ten milliseconds later -- across the wrap, well inside the 800 ms lifetime.
		r.notices.tick(static_cast<uint32_t>(kNearWrap + 10), 0);
		expect(r.stack.top().kind()).to_equal(SceneKind::Popup);
		// One millisecond short of the deadline, still up.
		r.notices.tick(static_cast<uint32_t>(kNearWrap + r.notices.timeout_for(1) - 1), 0);
		expect(r.stack.top().kind()).to_equal(SceneKind::Popup);
		// And it does still expire once the wrapped deadline is genuinely past.
		r.notices.tick(static_cast<uint32_t>(kNearWrap + r.notices.timeout_for(1) + 1), 0);
		expect(r.stack.top().kind()).not_().to_equal(SceneKind::Popup);

		// The console line appended just before the wrap draws on the tick after it.
		(void)r.queue.push(make_notice(Notice::Kind::Console, "HELLO"));
		r.notices.drain(r.queue, kNearWrap);
		deluge::ui::test::Rig48 across_the_wrap;
		across_the_wrap.begin_tick(static_cast<uint32_t>(kNearWrap + 10));
		r.console.render_oled(SurfaceRole::Main, across_the_wrap.frame);
		expect(across_the_wrap.pbm()).not_().to_equal(deluge::ui::test::Rig48{}.pbm());
	});

	it("an expired popup is removed in place, not the scenes beneath it", _ {
		// An application `Push` over a live popup goes in beneath it (the popup layer stays on top) -- that scene must
		// survive the popup's own expiry, and so must the base under both.
		Rig r;
		expect(r.stack.push(SceneId{kBaseKind})).to_be_true();
		expect(r.stack.depth()).to_equal(size_t(1));

		(void)r.queue.push(make_notice(Notice::Kind::Text, "SAVED"));
		r.notices.drain(r.queue, 0);
		expect(r.stack.depth()).to_equal(size_t(2));
		expect(r.stack.top().kind()).to_equal(SceneKind::Popup);

		// An application scene, pushed while the popup is live: it goes in beneath the popup. `FirstApp`, not
		// `Console`: `Console` has its own expiry-driven removal, so a `Console` pushed here with no active lines
		// would be removed by the very `tick()` below this test means to check ONLY pops the expired popup.
		expect(r.stack.push(SceneId{SceneKind::FirstApp})).to_be_true();
		expect(r.stack.depth()).to_equal(size_t(3));
		expect(r.stack.top().kind()).to_equal(SceneKind::Popup);      // the popup layer stays on top
		expect(r.stack.id_at(1)).to_equal(SceneId{SceneKind::FirstApp}); // the app scene beneath it

		r.notices.tick(r.notices.timeout_for(1) + 1, 0);
		expect(r.stack.depth()).to_equal(size_t(2));                  // only the popup is gone
		expect(r.stack.top().kind()).to_equal(SceneKind::FirstApp); // the app scene is now on top
		expect(r.stack.id_at(0)).to_equal(SceneId{kBaseKind});     // and the base survived
	});

	it("a second Text notice while a scene sits beneath the live popup updates it in place", _ {
		Rig r;
		(void)r.queue.push(make_notice(Notice::Kind::Text, "FIRST"));
		r.notices.drain(r.queue, 0);
		expect(r.stack.depth()).to_equal(size_t(1));

		// An application scene pushed while the popup is live, which goes in beneath it. `FirstApp`, not `Console`
		// -- same reason as the test just above.
		expect(r.stack.push(SceneId{SceneKind::FirstApp})).to_be_true();
		expect(r.stack.depth()).to_equal(size_t(2));
		expect(r.stack.top().kind()).to_equal(SceneKind::Popup);

		// `show_popup_with_timeout` must find the popup by scanning the whole stack -- otherwise this pushes a second
		// `SceneKind::Popup` entry pointing at the same `PopupScene` instance.
		(void)r.queue.push(make_notice(Notice::Kind::Text, "SECOND"));
		r.notices.drain(r.queue, 10);

		expect(r.stack.depth()).to_equal(size_t(2));                      // unchanged: no duplicate push
		expect(r.stack.id_at(0)).to_equal(SceneId{SceneKind::FirstApp}); // the scene beneath is undisturbed
		expect(std::string(r.notices.last_popup_text())).to_equal(std::string("SECOND")); // updated in place
	});

	it("a popup re-targeted in place asks for a repaint, once", _ {
		// Legacy's `popupText` redraws on every call. A re-target changes no stack, so the shell's stack-change repaint
		// cannot see it; `Notices` says so instead.
		Rig r;
		(void)r.queue.push(make_notice(Notice::Kind::Text, "FIRST"));
		r.notices.drain(r.queue, 0);
		expect(r.notices.take_popup_retargeted()).to_be_false(); // the push changed the stack
		(void)r.queue.push(make_notice(Notice::Kind::Text, "SECOND"));
		r.notices.drain(r.queue, 10);
		expect(r.notices.take_popup_retargeted()).to_be_true();
		expect(r.notices.take_popup_retargeted()).to_be_false();
	});

	it("a popup is drawn over what the scene beneath shows on the OLED, as legacy's is composited", _ {
		// `OLED::sendMainImage` (`hid/display/oled.cpp`) draws a popup onto the image the UI beneath left, so
		// around the popup's window the screen still shows that UI. Transparent on Main is what makes the shell's
		// walk draw the scene beneath first.
		Rig r;
		expect(r.popup.oled_transparent(SurfaceRole::Main)).to_be_true();
	});

	it("every notice scene is a passive grid overlay that never takes input", _ {
		Rig r;
		// The shell picks the grid base as the topmost scene that is *not* a grid overlay and
		// clears the grid before drawing it, so a notice that claimed to be the base -- having no
		// `render_grid` of its own -- would leave the pads black. Legacy's popups, console lines
		// and working animation are OLED-only (`OLED::sendMainImage`, `oled.cpp`): the
		// pads keep showing the view underneath.
		Scene* const all[] = {&r.popup, &r.console, &r.working, &r.notification};
		for (Scene* scene : all) {
			expect(scene->is_grid_overlay()).to_be_true();
			expect(scene->occludes_grid()).to_be_false();
			expect(scene->input_transparent()).to_be_true();
			// Composites nothing, so dims nothing: legacy popups have no grid effect at all.
			// None of them paints a pad: `render_grid` is the base `Scene`'s do-nothing default.
			deluge::ui::gfx::grid::PadGrid grid{{16, 2, 8}};
			grid.set(3, 3, RGB{9, 9, 9});
			deluge::ui::widgets::core::InputSnapshot snap{};
			deluge::ui::widgets::core::RepaintGate gate;
			deluge::ui::widgets::core::FrameContext ctx{snap, gate};
			deluge::ui::widgets::grid::GridFrame frame = deluge::ui::widgets::grid::root_grid_frame(grid, ctx);
			scene->render_grid(frame);
			expect(grid.at(3, 3)).to_equal(RGB{9, 9, 9});
		}
	});

	it("Console appends and never occludes; Working arms and ClearWorking pops it", _ {
		Rig r;
		expect(r.console.oled_transparent(SurfaceRole::Main)).to_be_true();

		deluge::ui::test::Rig48 before;
		r.console.render_oled(SurfaceRole::Main, before.frame);
		(void)r.queue.push(make_notice(Notice::Kind::Console, "HELLO"));
		r.notices.drain(r.queue, 0);
		deluge::ui::test::Rig48 after;
		r.console.render_oled(SurfaceRole::Main, after.frame);
		expect(before.pbm()).not_().to_equal(after.pbm()); // the appended line actually drew something

		(void)r.queue.push(make_notice(Notice::Kind::Working, "Loading"));
		r.notices.drain(r.queue, 0);
		expect(r.stack.top().kind()).to_equal(SceneKind::Working);
		expect(r.working.armed()).to_be_true();

		(void)r.queue.push(make_notice(Notice::Kind::ClearWorking));
		r.notices.drain(r.queue, 0);
		expect(r.working.armed()).to_be_false();
		expect(r.stack.top().kind()).to_equal(SceneKind::Working); // drain() clears, doesn't pop

		r.notices.tick(0, 0);
		expect(r.stack.top().kind()).not_().to_equal(SceneKind::Working); // tick() is what pops it
	});

	it("a console line's glyphs are not clipped -- E and F must not render identically", _ {
		// `E` and `F` differ ONLY in their bottom bar, so they are the cheapest shape probe: a set-pixel COUNT
		// assertion cannot tell a clipped `E` from a clipped `F`, but a full-frame comparison can.
		ConsoleScene e;
		e.append("E", 0, 0);
		deluge::ui::test::Rig48 e_frame;
		e.render_oled(SurfaceRole::Main, e_frame.frame);

		ConsoleScene f;
		f.append("F", 0, 0);
		deluge::ui::test::Rig48 f_frame;
		f.render_oled(SurfaceRole::Main, f_frame.frame);

		expect(e_frame.pbm()).not_().to_equal(f_frame.pbm());

		// And directly: the one item sits at the panel's foot in legacy's box -- its sides at x 4 and 124 down to the
		// last row, a top line over it -- with `E`'s bottom bar on the text's seventh row.
		const int32_t top = 48 - 8 - 1; // `setupConsole`: one line is 8 rows, one row clear of the bottom
		expect(e_frame.lit(4, 47)).to_be_true();
		expect(e_frame.lit(124, 47)).to_be_true();
		expect(e_frame.lit(64, top - 1)).to_be_true();
		bool bar = false;
		for (int32_t x = 8; x < 14; x++) {
			bar = bar || e_frame.lit(x, top + 7);
		}
		expect(bar).to_be_true();
	});

	it("a Notification with no sink pushes the banner: top-pinned, transparent, input-transparent, "
	   "drawn with ui::widgets::oled::notification", _ {
		expect(notification_sink()).to_be_null();
		Rig r;
		(void)r.queue.push(make_notification("Probability", "100%"));
		r.notices.drain(r.queue, 0);

		expect(r.stack.depth()).to_equal(size_t(1));
		expect(r.stack.top().kind()).to_equal(SceneKind::Notification);
		expect(std::string(r.notification.title())).to_equal(std::string("Probability"));
		expect(std::string(r.notification.value())).to_equal(std::string("100%"));
		expect(std::string(notice_kind_name(Notice::Kind::Notification))).to_equal(std::string("Notification"));
		expect(std::string(notice_kind_name(Notice::Kind::CancelNotification)))
		    .to_equal(std::string("CancelNotification"));

		// Main composites the popup over the running UI's image (`OLED::sendMainImage` in `oled.cpp`) and routes
		// it no input.
		expect(r.notification.oled_transparent(SurfaceRole::Main)).to_be_true();
		expect(r.notification.input_transparent()).to_be_true();

		// Drawn with the widget that ports `OLED::displayNotification`, and nothing else.
		deluge::ui::test::Rig48 banner;
		r.notification.render_oled(SurfaceRole::Main, banner.frame);
		deluge::ui::test::Rig48 widget;
		deluge::ui::widgets::oled::notification(widget.frame, "Probability", "100%");
		deluge::ui::test::Rig48 blank;
		expect(banner.pbm()).not_().to_equal(blank.pbm());
		expect(banner.pbm()).to_equal(widget.pbm());

		// Top-pinned: legacy's band is `OLED_MAIN_TOPMOST_PIXEL` to `+ kTextSpacingY + 1`
		// (`OLED::displayNotification` in `oled.cpp`), so nothing below that band is lit.
		const int32_t top = banner.frame.origin.y;
		const int32_t end_y = deluge::ui::widgets::oled::text_height_for(banner.frame.style.row_font) + 1;
		bool lit_below = false;
		for (int32_t y = top + end_y + 1; y < top + banner.frame.bounds().h; y++) {
			for (int32_t x = 0; x < banner.frame.bounds().w; x++) {
				lit_below = lit_below || banner.lit(x, y);
			}
		}
		expect(lit_below).to_be_false();
	});

	it("the banner lives legacy's 2000 ms DISPLAY timer, then tick() removes it", _ {
		// `uiTimerManager.setTimer(TimerName::DISPLAY, 2000)` (`oled.cpp`); its expiry runs
		// `OLED::timerRoutine` -> `removePopup()` (`hid/display/oled.cpp`, dispatched by `gui/ui_timer_manager.cpp`).
		Rig r;
		(void)r.queue.push(make_notification("Probability", "100%"));
		r.notices.drain(r.queue, 100);
		expect(NotificationScene::kNotificationMs).to_equal(uint32_t{2000});

		r.notices.tick(100 + NotificationScene::kNotificationMs - 1, 0);
		expect(stacked(r, SceneKind::Notification)).to_be_true();
		r.notices.tick(100 + NotificationScene::kNotificationMs, 0);
		expect(stacked(r, SceneKind::Notification)).to_be_false();
		expect(r.stack.depth()).to_equal(size_t(0));
	});

	it("a banner raised while the working animation runs outlives its 2000 ms until ClearWorking "
	   "takes it down", _ {
		// `OLED::timerRoutine` (`oled.cpp`): while a working animation runs, the `DISPLAY`
		// timer's expiry animates instead of calling `removePopup()`, and the banner stays until
		// `removeWorkingAnimation` takes a `NOTIFICATION` popup down.
		Rig r;
		(void)r.queue.push(make_notice(Notice::Kind::Working, "Loading"));
		(void)r.queue.push(make_notification("Probability", "100%"));
		r.notices.drain(r.queue, 0);
		expect(r.working.armed()).to_be_true();

		r.notices.tick(NotificationScene::kNotificationMs + 500, 0);
		expect(stacked(r, SceneKind::Notification)).to_be_true(); // held past 2000 ms

		(void)r.queue.push(make_notice(Notice::Kind::ClearWorking));
		r.notices.drain(r.queue, NotificationScene::kNotificationMs + 600);
		r.notices.tick(NotificationScene::kNotificationMs + 600, 0);
		expect(r.working.armed()).to_be_false();
		expect(stacked(r, SceneKind::Notification)).to_be_false();
	});

	it("asks for a wake at the popup's expiry, measured from the last tick, and none once it is down", _ {
		Rig r;
		expect(r.notices.next_timer().has_value()).to_be_false();
		(void)r.queue.push(make_notice(Notice::Kind::Text, "SAVED"));
		r.notices.drain(r.queue, 100);
		r.notices.tick(300, 0);
		expect(r.notices.next_timer().has_value()).to_be_true();
		expect(*r.notices.next_timer()).to_equal(r.notices.timeout_for(1) - 200);

		r.notices.tick(100 + r.notices.timeout_for(1), 0);
		expect(r.notices.next_timer().has_value()).to_be_false();
	});

	it("a console's new line goes below the others, and the oldest goes when a fifth arrives", _ {
		// `setupConsole`: each item is 8 rows (one line of 7, plus one), stacked down from the first; one that would
		// pass the panel's foot lifts them all at once, and at `MAX_NUM_CONSOLE_ITEMS` the oldest is dropped.
		ConsoleScene console;
		console.append("A", 0, 0);
		console.append("B", 0, 0);
		deluge::ui::test::Rig48 two;
		console.render_oled(SurfaceRole::Main, two.frame);
		expect(two.lit(64, 39 - 9 - 1)).to_be_true(); // the top line over the first item, lifted one item
		expect(two.lit(64, 47 - 9)).to_be_false();    // no line between items
		for (const char* more : {"C", "D", "E"}) {
			console.append(more, 0, 0);
		}
		expect(console.showing()).to_be_true();
		deluge::ui::test::Rig48 five;
		console.render_oled(SurfaceRole::Main, five.frame);
		// Four items of 9 rows (8 and the line between them) end on the last row: the top line is at 47 - 4 * 9 + 1.
		expect(five.lit(64, 47 - 4 * 9 + 1 - 1)).to_be_true();
		expect(five.lit(2, 30)).to_be_false(); // outside the strip's sides
	});

	it("the console's timer is its next animation step, and it goes once its item has shrunk away", _ {
		// On legacy's sample clock (`floor(ms * 44.1)`): appended at 100 ms (4410), its first step is 264 samples
		// later; then it waits out its 52000-sample life (to 56410), and shrinks a row a step for its nine rows,
		// gone at 56410 + 8 * 264 = 58522 samples, which is 1327.03 ms.
		Rig r;
		(void)r.queue.push(make_notice(Notice::Kind::Console, "UNDO"));
		r.notices.drain(r.queue, 100);
		expect(*r.console.next_timer()).to_equal(uint32_t(6));
		r.notices.tick(106, 0);
		expect(stacked(r, SceneKind::Console)).to_be_true();
		expect(*r.console.next_timer()).to_equal(uint32_t(1174));

		r.notices.tick(1327, 0);
		expect(stacked(r, SceneKind::Console)).to_be_true();
		r.notices.tick(1328, 0);
		expect(stacked(r, SceneKind::Console)).to_be_false();
		expect(r.console.next_timer().has_value()).to_be_false();
	});

	it("the console's timer runs while the working animation runs, which holds no console line", _ {
		Rig r;
		(void)r.queue.push(make_notice(Notice::Kind::Working, "Loading"));
		(void)r.queue.push(make_notice(Notice::Kind::Console, "UNDO"));
		r.notices.drain(r.queue, 0);
		r.notices.tick(0, 0);
		expect(r.working.armed()).to_be_true();
		expect(*r.console.next_timer()).to_equal(uint32_t(6));
		// Gone at 52000 + 8 * 264 = 54112 samples, which is 1227.03 ms.
		r.notices.tick(1228, 0);
		expect(stacked(r, SceneKind::Console)).to_be_false();
	});

	it("asks for no wake while the working animation holds a popup past its expiry", _ {
		// The held popup's remaining time is 0, which would pin the shell's wake to every tick.
		Rig r;
		(void)r.queue.push(make_notice(Notice::Kind::Working, "Loading"));
		(void)r.queue.push(make_notice(Notice::Kind::Text, "SAVED"));
		r.notices.drain(r.queue, 0);
		r.notices.tick(r.notices.timeout_for(1) + 500, 0);
		expect(stacked(r, SceneKind::Popup)).to_be_true();
		expect(r.notices.next_timer().has_value()).to_be_false();
	});

	it("a popup raised while the working animation runs outlives its timeout until the animation ends", _ {
		// `OLED::timerRoutine` (`oled.cpp`): while a working animation runs, the `DISPLAY` timer animates
		// instead of calling `removePopup()`.
		Rig r;
		(void)r.queue.push(make_notice(Notice::Kind::Working, "Loading"));
		(void)r.queue.push(make_notice(Notice::Kind::Text, "SAVED"));
		r.notices.drain(r.queue, 0);
		expect(r.working.armed()).to_be_true();

		r.notices.tick(r.notices.timeout_for(1) + 500, 0);
		expect(stacked(r, SceneKind::Popup)).to_be_true(); // held past its timeout

		(void)r.queue.push(make_notice(Notice::Kind::ClearWorking));
		r.notices.drain(r.queue, r.notices.timeout_for(1) + 600);
		r.notices.tick(r.notices.timeout_for(1) + 600, 0);
		expect(stacked(r, SceneKind::Popup)).to_be_false();
	});

	it("a second Notification replaces the banner and restarts its 2000 ms", _ {
		// One popup slot: `setupPopup` overwrites it (`oled.cpp`) and `setTimer` re-arms
		// `DISPLAY` (`OLED::displayNotification`).
		Rig r;
		(void)r.queue.push(make_notification("Probability", "100%"));
		r.notices.drain(r.queue, 0);
		(void)r.queue.push(make_notification("Iterance", "OFF"));
		r.notices.drain(r.queue, 1500);

		expect(r.stack.depth()).to_equal(size_t(1)); // replaced, not pushed twice
		expect(std::string(r.notification.title())).to_equal(std::string("Iterance"));
		expect(std::string(r.notification.value())).to_equal(std::string("OFF"));

		r.notices.tick(2000, 0); // the first banner's deadline no longer counts
		expect(stacked(r, SceneKind::Notification)).to_be_true();
		r.notices.tick(1500 + NotificationScene::kNotificationMs - 1, 0);
		expect(stacked(r, SceneKind::Notification)).to_be_true();

		// A title-only replacement leaves no stale value behind.
		(void)r.queue.push(make_notification("Fill", ""));
		r.notices.drain(r.queue, 3000);
		expect(std::string(r.notification.title())).to_equal(std::string("Fill"));
		expect(std::string(r.notification.value())).to_equal(std::string(""));

		r.notices.tick(3000 + NotificationScene::kNotificationMs, 0);
		expect(stacked(r, SceneKind::Notification)).to_be_false();
	});

	it("with a sink installed, a Notification calls it once with (title, value) and pushes nothing", _ {
		Rig r;
		InstalledSink installed;
		(void)r.queue.push(make_notification("Probability", "100%"));
		r.notices.drain(r.queue, 0);

		expect(SinkSpy::shows).to_equal(1);
		expect(SinkSpy::title).to_equal(std::string("Probability"));
		expect(SinkSpy::value).to_equal(std::string("100%"));
		expect(SinkSpy::cancels).to_equal(0);
		expect(r.stack.depth()).to_equal(size_t(0));
	});

	it("CancelNotification with no sink removes only the banner: a popup, a Console line and a scene "
	   "above all stay", _ {
		// Main's cancel is guarded on the slot holding a NOTIFICATION (`HorizontalMenu::switchVisiblePage`,
		// `switchHorizontalMenu` and `endSession` in `origin/main:src/deluge/gui/menu_item/horizontal_menu.cpp`), and
		// `removePopup` never touches the console (`oled.cpp`).
		Rig r;
		(void)r.queue.push(make_notice(Notice::Kind::Text, "SAVED"));
		r.notices.drain(r.queue, 0);
		(void)r.queue.push(make_notice(Notice::Kind::CancelNotification));
		r.notices.drain(r.queue, 5);
		expect(stacked(r, SceneKind::Popup)).to_be_true(); // no NOTIFICATION up: nothing to cancel

		Rig q;
		(void)q.queue.push(make_notice(Notice::Kind::Console, "UNRELATED"));
		(void)q.queue.push(make_notification("Probability", "100%"));
		q.notices.drain(q.queue, 0);
		expect(q.stack.push(SceneId{SceneKind::FirstApp})).to_be_true();
		expect(q.stack.depth()).to_equal(size_t(3));

		(void)q.queue.push(make_notice(Notice::Kind::CancelNotification));
		q.notices.drain(q.queue, 10);
		expect(stacked(q, SceneKind::Notification)).to_be_false();
		expect(stacked(q, SceneKind::Console)).to_be_true();
		expect(stacked(q, SceneKind::FirstApp)).to_be_true();
		expect(q.stack.depth()).to_equal(size_t(2));
	});

	it("CancelNotification with a sink calls the sink's cancel once and touches no scene", _ {
		Rig r;
		(void)r.queue.push(make_notice(Notice::Kind::Console, "UNRELATED"));
		r.notices.drain(r.queue, 0);
		InstalledSink installed;
		(void)r.queue.push(make_notice(Notice::Kind::CancelNotification));
		r.notices.drain(r.queue, 10);

		expect(SinkSpy::cancels).to_equal(1);
		expect(SinkSpy::shows).to_equal(0);
		expect(r.stack.depth()).to_equal(size_t(1));
		expect(r.stack.top().kind()).to_equal(SceneKind::Console);
	});

	it("CancelPopup and ClearWorking with a sink also reach legacy's slot, and still take down the shell's scenes", _ {
		// A popup or working animation legacy drew before the guest owned the queue is still in legacy's slot; the
		// cancel for it may be popped here.
		Rig r;
		InstalledSink installed;
		(void)r.queue.push(make_notice(Notice::Kind::Text, "SAVED"));
		r.notices.drain(r.queue, 0);
		expect(stacked(r, SceneKind::Popup)).to_be_true();

		(void)r.queue.push(make_notice(Notice::Kind::CancelPopup));
		r.notices.drain(r.queue, 10);
		expect(SinkSpy::popup_cancels).to_equal(1);
		expect(stacked(r, SceneKind::Popup)).to_be_false();

		(void)r.queue.push(make_notice(Notice::Kind::ClearWorking));
		r.notices.drain(r.queue, 20);
		expect(SinkSpy::working_removals).to_equal(1);
		expect(SinkSpy::cancels).to_equal(0);
		expect(SinkSpy::shows).to_equal(0);
	});

	it("the banner shares legacy's one popup slot: a popup replaces it, it replaces a popup, and "
	   "CancelPopup and ClearWorking take it down", _ {
		{ // `popupText` -> `setupPopup` overwrites the slot (`oled.cpp`).
			Rig r;
			(void)r.queue.push(make_notification("Probability", "100%"));
			(void)r.queue.push(make_notice(Notice::Kind::Text, "SAVED"));
			r.notices.drain(r.queue, 0);
			expect(stacked(r, SceneKind::Notification)).to_be_false();
			expect(stacked(r, SceneKind::Popup)).to_be_true();
		}
		{ // `displayNotification` -> `setupPopup` overwrites it the other way (`oled.cpp`).
			Rig r;
			(void)r.queue.push(make_notice(Notice::Kind::Text, "SAVED"));
			(void)r.queue.push(make_notification("Probability", "100%"));
			r.notices.drain(r.queue, 0);
			expect(stacked(r, SceneKind::Popup)).to_be_false();
			expect(stacked(r, SceneKind::Notification)).to_be_true();
		}
		{ // `cancelPopup` -> `removePopup` has no type test (`oled.h`, `oled.cpp`).
			Rig r;
			(void)r.queue.push(make_notification("Probability", "100%"));
			(void)r.queue.push(make_notice(Notice::Kind::CancelPopup));
			r.notices.drain(r.queue, 0);
			expect(stacked(r, SceneKind::Notification)).to_be_false();
		}
		{ // `removeWorkingAnimation` removes a NOTIFICATION popup (`oled.cpp`).
			Rig r;
			(void)r.queue.push(make_notice(Notice::Kind::Working, "Loading"));
			(void)r.queue.push(make_notification("Probability", "100%"));
			(void)r.queue.push(make_notice(Notice::Kind::ClearWorking));
			r.notices.drain(r.queue, 0);
			expect(stacked(r, SceneKind::Notification)).to_be_false();
		}
	});

	it("CancelPopup pops only a popup", _ {
		Rig r;
		// Nothing on the stack yet: CancelPopup is a no-op.
		(void)r.queue.push(make_notice(Notice::Kind::CancelPopup));
		r.notices.drain(r.queue, 0);
		expect(r.stack.depth()).to_equal(size_t(0));

		// Working on top, not a popup: still a no-op.
		(void)r.queue.push(make_notice(Notice::Kind::Working, "Loading"));
		r.notices.drain(r.queue, 0);
		expect(r.stack.depth()).to_equal(size_t(1));
		(void)r.queue.push(make_notice(Notice::Kind::CancelPopup));
		r.notices.drain(r.queue, 0);
		expect(r.stack.depth()).to_equal(size_t(1));
		expect(r.stack.top().kind()).to_equal(SceneKind::Working);

		// Now push a popup on top of it and cancel that.
		(void)r.queue.push(make_notice(Notice::Kind::Text, "SAVED"));
		r.notices.drain(r.queue, 0);
		expect(r.stack.depth()).to_equal(size_t(2));
		expect(r.stack.top().kind()).to_equal(SceneKind::Popup);
		(void)r.queue.push(make_notice(Notice::Kind::CancelPopup));
		r.notices.drain(r.queue, 0);
		expect(r.stack.depth()).to_equal(size_t(1));
		expect(r.stack.top().kind()).to_equal(SceneKind::Working);
	});

	it("draws a popup tall enough to reach above the visible rows there, as legacy's does", _ {
		// Three lines put the window's top border on canvas row 4, above the 48-row panel's `visible_top` (5).
		// `main` draws it there (`flows-card/c11-kit-long-press`, snapshot `popup`): legacy's popup draws on the whole canvas.
		deluge::ui::test::Rig48 rig;
		PopupScene popup;
		popup.show("CAN ONLY IMPORT WHOLE FOLDER INTO BRAND-NEW KIT", /*popup_type=*/1, 0, 800);
		popup.render_oled(SurfaceRole::Main, rig.frame);
		expect(rig.lit(10, 4)).to_be_true();
	});

	it("renders the popup goldens at both geometries", _ {
		using deluge::ui::gfx::oled::Size;

		// "SAVED" is five monospaced Apple7 characters: 30px wide, one 9px line -- the same
		// content size tests/unit/ui/widgets/popup_spec.cpp pins its own border assertions against.
		const Size content{30, 9};

		deluge::ui::test::Rig48 saved48;
		PopupScene popup48;
		popup48.show("SAVED", /*popup_type=*/1, 0, 800);
		popup48.render_oled(SurfaceRole::Main, saved48.frame);

		// Real content, asserted before trusting the golden: the Framed border sits exactly
		// where deluge::ui::widgets::oled::popup_rect_for computes it (mirrors popup_spec.cpp's own technique),
		// and the canvas is not blank -- so a blind re-record over a broken render (wrong style,
		// missing text, an empty canvas) cannot pass silently.
		const auto box48 = deluge::ui::widgets::oled::popup_rect_for(saved48.frame, content);
		const int32_t top48 = saved48.frame.origin.y;
		expect(saved48.lit(box48.x, top48 + box48.y + 1)).to_be_true();         // left edge
		expect(saved48.lit(box48.x + box48.w, top48 + box48.y + 1)).to_be_true(); // right edge
		expect(saved48.lit(box48.x + 1, top48 + box48.y)).to_be_true();         // top edge
		expect(saved48.lit(box48.x + 1, top48 + box48.y + box48.h)).to_be_true(); // bottom edge
		expect(saved48.lit(box48.x, top48 + box48.y)).to_be_false();            // corner (SMALL rounding)
		expect(saved48.pbm()).not_().to_equal(deluge::ui::test::Rig48{}.pbm());  // not blank
		expect_golden(self, "shell/popup_saved_48.pbm", saved48.pbm());

		deluge::ui::test::Rig64 saved64;
		PopupScene popup64;
		popup64.show("SAVED", /*popup_type=*/1, 0, 800);
		popup64.render_oled(SurfaceRole::Main, saved64.frame);

		const auto box64 = deluge::ui::widgets::oled::popup_rect_for(saved64.frame, content);
		const int32_t top64 = saved64.frame.origin.y;
		expect(saved64.lit(box64.x, top64 + box64.y + 1)).to_be_true();
		expect(saved64.lit(box64.x + box64.w, top64 + box64.y + 1)).to_be_true();
		expect(saved64.lit(box64.x + 1, top64 + box64.y)).to_be_true();
		expect(saved64.lit(box64.x + 1, top64 + box64.y + box64.h)).to_be_true();
		expect(saved64.lit(box64.x, top64 + box64.y)).to_be_false();
		expect(saved64.pbm()).not_().to_equal(deluge::ui::test::Rig64{}.pbm());
		expect_golden(self, "shell/popup_saved_64.pbm", saved64.pbm());

		// role != Main is a no-op.
		deluge::ui::test::Rig48 untouched;
		popup48.render_oled(SurfaceRole::Aux, untouched.frame);
		expect(untouched.pbm()).to_equal(deluge::ui::test::Rig48{}.pbm());
	});

	it("reports the stacked popup with the time it has left, and nothing once it has expired", _ {
		Rig r;
		r.notices.show_popup("SAVED", kPopupTypeGeneral, 1000);
		const std::optional<Notices::ShownPopup> shown = r.notices.shown_popup(1300);
		expect(shown.has_value()).to_be_true();
		expect(shown.has_value() ? shown->text : std::string{}).to_equal(std::string{"SAVED"});
		expect(shown.has_value() && shown->remaining_ms.has_value() ? *shown->remaining_ms : 0U).to_equal(500U);
		expect(r.notices.shown_popup(1800).has_value()).to_be_false();
	});

	it("reports nothing when no popup is stacked", _ {
		Rig r;
		expect(r.notices.shown_popup(0).has_value()).to_be_false();
	});

	it("ends a popup's token when the popup times out", _ {
		Rig r;
		const deluge::base::notify::PopupToken tempo = deluge::base::notify::notice_popup("120 BPM", 0, false);
		r.notices.drain(deluge::base::notify::notices(), 0);
		r.notices.tick(1, 0);
		expect(deluge::base::notify::popup_up(tempo)).to_equal(true);
		r.notices.tick(r.notices.timeout_for(1) + 1, 0);
		expect(stacked(r.stack, SceneKind::Popup)).to_equal(false);
		expect(deluge::base::notify::popup_up(tempo)).to_equal(false);
	});

	it("keeps only the newest popup in the one slot: an application's popup pushed over a popup takes it", _ {
		Rig r;
		r.stack.push(SceneId{kBaseKind});
		const deluge::base::notify::PopupToken tempo = deluge::base::notify::notice_popup("120 BPM", 0, true);
		r.notices.drain(deluge::base::notify::notices(), 0);
		r.stack.push(SceneId{kSlotKind});
		r.notices.tick(1, 0);
		expect(stacked(r.stack, SceneKind::Popup)).to_equal(false);
		expect(stacked(r.stack, kSlotKind)).to_equal(true);
		expect(deluge::base::notify::popup_up(tempo)).to_equal(false);
	});

	it("gives the slot to a popup, a banner or a cancel raised after an application's popup", _ {
		for (const Notice n : {make_notice(Notice::Kind::Text, "SAVED"), make_notification("LPF", "12"),
		                       make_notice(Notice::Kind::CancelPopup)}) {
			Rig r;
			r.stack.push(SceneId{kBaseKind});
			r.stack.push(SceneId{kSlotKind});
			(void)r.queue.push(n);
			r.notices.drain(r.queue, 0);
			r.notices.tick(1, 0);
			expect(stacked(r.stack, kSlotKind)).to_equal(false);
			expect(r.stack.top().kind()).to_equal(n.kind == Notice::Kind::Text           ? SceneKind::Popup
			                                      : n.kind == Notice::Kind::Notification ? SceneKind::Notification
			                                                                             : kBaseKind);
		}
	});
});
// clang-format on

DELUGE_SPEC(notices_spec, shell_notices)
