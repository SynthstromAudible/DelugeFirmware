/// @file
/// @brief The application's notices: the shell is their one consumer, and draws them in its own scenes.
///
/// The host's `drain_notifications` (`ports/notify_drain.cpp`) leaves the notice queue alone; the shell's
/// `Notices::drain`
/// (`Shell::tick`) pops it and draws every kind itself.
///
/// This lives in the scenes spec rather than `tests/unit/app/guest/` because that suite does not build
/// `notify_drain.cpp` (`tests/trees/host/CMakeLists.txt` compiles only `notify_drain_mapping.cpp`), while
/// this executable links the real `deluge_app`.

#include "app/composition.h"
#include "app/guest.h"
#include "app/hosts.h"
#include "app/root_view.h"
#include "app/ui_host.h"
#include "base/notify/dirty_set.h"
#include "base/notify/notice_queue.h"
#include "ports/notify_drain.h"
#include "processing/engines/audio_engine.h"
#include "support/root_input.h"
#include "ui/scenes/instrument_clip/instrument_clip_scene.h" // IWYU pragma: keep — defines InstrumentClipScene, whose members the spec reaches through the root scene
#include "ui/scenes/menu/context.h"
#include "ui/scenes/registry.h"
#include "ui/scenes/root_kinds.h"

#include "support/global_guest_menu.h"
#include "support/mocks/fake_surfaces.h"
#include "support/song_fixture.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>

#include "cppspec.hpp"
#include "support/matchers/contract_matchers.h"
#include "support/spec_main.h"
import deluge.ui.shell.notices;
import deluge.ui.shell.profiles.deluge;
import deluge.ui.shell.router;
import deluge.ui.shell.scene;
import deluge.ui.shell.shell;

using deluge::test::matchers::calling;

namespace {

using deluge::base::notify::Notice;
/// @brief Empties the notice queue and the dirty facts, so one example starts from nothing another raised.
struct CleanNotices {
	CleanNotices() {
		Notice discard;
		while (deluge::base::notify::notices().pop(discard)) {}
		(void)deluge::base::notify::dirty().drain();
	}
};

/// @brief A `Shell` over the fake surfaces with the application's registry, as the other scenes
///        specs build it.
struct ShellRig {
	deluge::ui::shell::SceneRegistry reg = deluge::ui::scenes::scene_registry();
	uitest::FakeSurfaceSet fake{deluge::ui::shell::kDelugeBoard, deluge::ui::shell::deluge_profile()};
	deluge::ui::shell::Shell shell{fake, deluge::ui::shell::deluge_profile(), reg, deluge::ui::shell::Services{},
	                               deluge::ui::shell::ShellConfig{}};
	ShellRig() = default;
	ShellRig(const ShellRig&) = delete;
	ShellRig& operator=(const ShellRig&) = delete;
	~ShellRig() {
		while (shell.stack().depth() > 0) {
			shell.stack().pop(deluge::ui::shell::SceneKind::Null);
		}
	}
};

/// @brief Takes every UI down as the shell pops a notice, as a song load would from inside the guest's tick, for one
///        example's scope.
struct TeardownOnPop {
	static void observe(const Notice&, deluge::base::notify::NoticeTurn turn) {
		if (turn == deluge::base::notify::NoticeTurn::Popped) {
			deluge::app::take_down_uis();
		}
	}
	TeardownOnPop() { deluge::base::notify::set_notice_observer(&observe); }
	~TeardownOnPop() { deluge::base::notify::set_notice_observer(nullptr); }
	TeardownOnPop(const TeardownOnPop&) = delete;
	TeardownOnPop& operator=(const TeardownOnPop&) = delete;
};

} // namespace

// clang-format off
describe app_notices_spec_body("the application's notices, drawn by the shell alone", $ {
	it("a notification is the shell's banner, and its cancel takes it down", _ {
		CleanNotices clean;
		ShellRig r;

		deluge::base::notify::notice_notification("Probability", "100%");
		r.shell.tick(0);
		expect(deluge::base::notify::notices().size()).to_equal(size_t{0});
		expect(r.shell.state_lines()).to_contain("scene Notification");

		deluge::base::notify::notice_kind(Notice::Kind::CancelNotification);
		r.shell.tick(10);
		expect(r.shell.state_lines()).not_().to_contain("scene Notification");
	});

	it("a replacement banner reaches the panel on the tick that drains it, with no input", _ {
		// A replacement is a redraw as well as a rewrite, so the new title is on the panel at once.
		Notice discard;
		while (deluge::base::notify::notices().pop(discard)) {}
		ShellRig r;
		r.shell.tick(0);
		const std::string blank = r.fake.pbm(0);

		deluge::base::notify::notice_notification("Probability", "100%");
		r.shell.tick(5);
		expect(r.shell.state_lines()).to_contain("scene Notification");
		const std::string first = r.fake.pbm(0);
		expect(first).not_().to_equal(blank); // the first banner really reached the panel

		deluge::base::notify::notice_notification("Iterance", "OFF");
		r.shell.tick(10); // quiet: no pad, button or encoder, only the drain
		expect(r.fake.pbm(0)).not_().to_equal(first);
	});

	it("with the guest current, legacy's drain leaves a Text notice for the shell", _ {
		// One consumer, as main has: while the guest is the current UI the shell shows notices, so legacy's drain must
		// not pop them first.
		CleanNotices clean;
		deluge::ui::scenes::spec::UiStackGuard ui_guard;
		deluge::ui::scenes::spec::GlobalGuestGuard guest_guard;
		deluge::ui::scenes::spec::SongFixture fx = deluge::ui::scenes::spec::make_synth_song();
		expect(deluge::ui::scenes::spec::open_note_mode_over_clip_view(fx, deluge::ui::scenes::menu::MenuContext::Root::Song))
		    .to_be_true();
		expect(deluge::app::guest().is_open()).to_be_true();

		deluge::base::notify::notice_text("SAVED");
		drain_notifications();
		expect(deluge::base::notify::notices().size()).to_equal(size_t{1});

		deluge::ui::test::root_input::tick(); // the guest owns the queue while current, and pops it
		expect(deluge::base::notify::notices().size()).to_equal(size_t{0});
	});

	it("legacy's drain asks the shell to draw no pads: the shell takes the facts that redraw them itself", _ {
		using deluge::base::notify::Dirty;
		using deluge::base::notify::DirtyConsumer;
		(void)deluge::base::notify::dirty().drain();
		deluge::base::notify::raise(Dirty::GridMain);
		deluge::base::notify::raise(Dirty::GridSidebar);
		deluge::base::notify::raise(Dirty::ClipContent);
		(void)deluge::base::notify::dirty().drain(DirtyConsumer::Shell); // the shell's tick took its own
		drain_notifications();
		constexpr uint32_t kGrid = (1u << std::to_underlying(Dirty::GridMain)) | (1u << std::to_underlying(Dirty::GridSidebar));
		expect(deluge::base::notify::dirty().pending_bits(DirtyConsumer::Shell) & kGrid).to_equal(0u);
	});

	it("a popup the shell shows outlives the guest's close, over the root, with the time it had left", _ {
		// A browser that cannot list closes, and the menu under it goes up and out; `main`'s refused browser leaves its
		// editor the same way, and its error popup outlives both, because legacy has one display. The root view shares
		// the guest's shell, so the popup stays on it, timed from its raise.
		CleanNotices clean;
		deluge::ui::scenes::spec::UiStackGuard ui_guard;
		deluge::ui::scenes::spec::GlobalGuestGuard guest_guard;
		deluge::ui::scenes::spec::SongFixture fx = deluge::ui::scenes::spec::make_synth_song();
		expect(deluge::ui::scenes::spec::open_note_mode_over_clip_view(fx, deluge::ui::scenes::menu::MenuContext::Root::Song))
		    .to_be_true();
		// The clip view seated beneath the guest as the shell's root, as opening an editor from it leaves it.
		deluge::app::open_root_view_beneath(deluge::ui::scenes::root_kind::kInstrumentClip);
		const uint32_t saved_timer = AudioEngine::audioSampleTimer;

		deluge::base::notify::notice_text("SD CARD ERROR");
		deluge::ui::test::root_input::tick(); // the guest's shell pops it into its own popup
		const uint32_t shown_at = deluge::app::ui_host().now_ms();

		// 300 ms on, the menu leaves and nothing that takes input is left, so the guest's next tick closes it.
		AudioEngine::audioSampleTimer += 300 * 44;
		expect(deluge::app::application().shell().stack().remove(deluge::ui::scenes::menu_scene().kind())).to_be_true();
		deluge::ui::test::root_input::tick();
		expect(deluge::app::guest().is_open()).to_be_false();
		const std::optional<deluge::ui::shell::Notices::ShownPopup> shown =
		    deluge::app::application().shell().notices().shown_popup(deluge::app::ui_host().now_ms());
		expect(shown.has_value()).to_be_true();
		if (shown) {
			expect(shown->text).to_equal(std::string{"SD CARD ERROR"});
			// 800 ms (`Notices::timeout_for`) less what it already showed: the 300 and the ticks' milliseconds.
			const uint32_t showed = deluge::app::ui_host().now_ms() - shown_at;
			expect(showed).to_be_greater_than(300u);
			expect(shown->remaining_ms).to_equal(std::optional<uint32_t>{800 - showed});
		}

		AudioEngine::audioSampleTimer = saved_timer;
	});

	it("violates when every UI is taken down from inside the guest's own tick", _ {
		// The teardown resets the stack, which a tick is walking: it runs only between ticks.
		deluge::ui::scenes::spec::UiStackGuard ui_guard;
		deluge::ui::scenes::spec::GlobalGuestGuard guest_guard;
		deluge::ui::scenes::spec::SongFixture fx = deluge::ui::scenes::spec::make_synth_song();
		expect(deluge::ui::scenes::spec::open_note_mode_over_clip_view(fx, deluge::ui::scenes::menu::MenuContext::Root::Song))
		    .to_be_true();
		TeardownOnPop teardown;
		deluge::base::notify::notice_notification("TITLE", "VALUE");
		to_violate_contract(expect(calling([] { deluge::app::guest().tick(); })), "SHT1");
	});

	it("takes every UI down between ticks, as a song load does", _ {
		deluge::ui::scenes::spec::UiStackGuard ui_guard;
		deluge::ui::scenes::spec::GlobalGuestGuard guest_guard;
		deluge::ui::scenes::spec::SongFixture fx = deluge::ui::scenes::spec::make_synth_song();
		expect(deluge::ui::scenes::spec::open_note_mode_over_clip_view(fx, deluge::ui::scenes::menu::MenuContext::Root::Song))
		    .to_be_true();
		to_violate_contract(expect(calling([] { deluge::app::take_down_uis(); })).not_());
		expect(deluge::app::guest().is_open()).to_be_false();
	});
});
DELUGE_SPEC(app_notices_spec, app_notices_spec_body)
