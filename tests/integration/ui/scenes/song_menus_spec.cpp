/// @file
/// @brief `gui::ui::openSongMenu` and the stem export's finished fact: the song menus open in a new guest, over the
///        open guest in place of a context menu already up, and DONE opens from the UI's drain however the export
///        ends.

#include "definitions_cxx.hpp"
#include "gui/l10n/language.h"
#include "gui/l10n/strings.h"
#include "gui/ui/root_ui.h"
#include "support/printers/pitch_class_set_printer.h"
#include "support/root_input.h"
#include "support/scale_presets.h"
#include "support/song_fixture.h"

#include "base/notify/dirty_set.h"
#include "gui/l10n/l10n.h"
#include "gui/ui/notify_drain.h"
#include "gui/ui/shell_guest_surfaces.h"
#include "gui/ui/shell_host_ui.h"
#include "gui/ui/song_menus.h"
#include "gui/ui/ui.h"
#include "model/action/action_logger.h"
#include "model/song/song.h"
#include "processing/stem_export/stem_export.h"
#include "support/popup_capture.h"
#include "ui/scenes/context_menu/context_menu_scene.h"
#include "ui/scenes/root_kinds.h"
#include "ui/shell/profile.h"
#include "ui/shell/scene.h"
#include "ui/widgets/oled/popup.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>

#include "ports/song_actions.h"
#include "ui/scenes/bind/ports/song_actions.h"
#include <span>

#include "cppspec.hpp"
#include "support/spec_main.h"

import deluge.music.core;
import deluge.ui.gfx.oled.geometry;

namespace {

namespace cm = deluge::ui::scenes::context_menu;
using deluge::gui::ui::openSongMenu;
using deluge::gui::ui::SongMenu;

/// @brief A song current over the session view, and no UI left open afterwards.
struct Over {
	deluge::ui::scenes::spec::SongFixture song = deluge::ui::scenes::spec::make_synth_song();
	Song* const saved = currentSong;
	Over() {
		deluge::l10n::chosenLanguage = &deluge::l10n::built_in::english;
		deluge::ui::scenes::spec::make_current(song.song);
		nullifyUIs();
		seat_root(deluge::ui::scenes::root_kind::kSession);
		(void)deluge::base::notify::dirty().drain(deluge::base::notify::DirtyConsumer::Legacy);
	}
	~Over() {
		nullifyUIs();
		deluge::ui::scenes::spec::make_current(saved);
	}
	Over(const Over&) = delete;
	Over& operator=(const Over&) = delete;
};

/// @return How many context menus the guest's stack holds.
std::size_t context_menus() {
	std::size_t n = 0;
	for (const deluge::ui::shell::Scene* s : shellHostUI.shell().stack().scenes()) {
		n += s->kind() == cm::kContextMenuSceneKind ? 1 : 0;
	}
	return n;
}

/// @return Whether the guest is up with the context menu on top showing @p id.
bool showing(cm::DescriptorId id) {
	return isUIOpen(&shellHostUI) && shellHostUI.shell().stack().depth() > 0
	       && shellHostUI.shell().stack().input_top().kind() == cm::kContextMenuSceneKind
	       && cm::context_menu_scene().descriptor_id() == id;
}

} // namespace

// clang-format off
describe song_menus_body("gui::ui::openSongMenu", $ {
	it("stops the export on the cancel window's OK, and closes as legacy's menu did, saving no settings", _ {
		Over over;
		deluge::ui::scenes::spec::PopupCapture popups;
		expect(openSongMenu(SongMenu::CancelStemExport)).to_be_true();
		deluge::ui::test::root_input::tick();
		deluge::ui::test::root_input::button(deluge::ui::shell::ButtonId::SelectEnc, true);
		deluge::ui::test::root_input::button(deluge::ui::shell::ButtonId::SelectEnc, false);
		deluge::ui::test::root_input::tick();
		expect(isUIOpen(&shellHostUI)).to_be_false();
		drain_notifications();
		expect(popups.last_popup()).to_equal(std::string{deluge::l10n::get(deluge::l10n::String::STRING_FOR_STOP_EXPORT_STEMS)});
		expect(popups.count(deluge::ui::scenes::spec::PopupEvent::Kind::WORKING)).to_equal(std::size_t{0});
	});

	it("answers that a context menu is up while one is, and not after", _ {
		{
			Over over;
			expect(deluge::gui::ui::contextMenuIsUp()).to_be_false();
			expect(openSongMenu(SongMenu::CancelStemExport)).to_be_true();
			expect(deluge::gui::ui::contextMenuIsUp()).to_be_true();
		}
		expect(deluge::gui::ui::contextMenuIsUp()).to_be_false();
	});

	it("queues CLEAR SONG?'s OK for the drain rather than clearing inside the guest's tick", _ {
		Over over;
		Song* const before = currentSong;
		deluge::ports::song_actions().clear_song();
		expect(deluge::ports::songActionsPending()).to_be_true();
		expect(currentSong == before).to_equal(true);
		deluge::ports::forgetPendingSongActions(); // the fixture owns this song
	});

	it("ticks the guest at once while an offline export runs, so the cancel window takes its OK", _ {
		Over over;
		stemExport.processStarted = true;
		stemExport.renderOffline = true;
		expect(openSongMenu(SongMenu::CancelStemExport)).to_be_true();
		// No timerCallback: the UI timers stand still while the export waits on the card.
		deluge::ui::test::root_input::button(deluge::ui::shell::ButtonId::SelectEnc, true);
		deluge::ui::test::root_input::button(deluge::ui::shell::ButtonId::SelectEnc, false);
		expect(isUIOpen(&shellHostUI)).to_be_false();
		stemExport.processStarted = false;
		stemExport.renderOffline = false;
	});

	it("copies only the footprint's pixels over the page beneath, across page and panel edges", _ {
		constexpr int32_t kW = 16;
		constexpr int32_t kH = 16;
		std::array<uint8_t, kW * kH / 8> src{};
		std::array<uint8_t, kW * kH / 8> dest{};
		src.fill(0xFF);
		// Rows 6..9 (they cross the page boundary at 8), columns 14..17 (clipped at the panel's right edge, 16).
		deluge::gui::ui::copyOledPage(src, dest, kW, kH, deluge::ui::gfx::oled::Rect{14, 6, 4, 4});
		int32_t lit = 0;
		bool outside = false;
		for (int32_t y = 0; y < kH; y++) {
			for (int32_t x = 0; x < kW; x++) {
				const bool on = (dest[static_cast<std::size_t>((y >> 3) * kW + x)] >> (y & 7) & 1) != 0;
				lit += on ? 1 : 0;
				outside = outside || (on && (x < 14 || y < 6 || y > 9));
			}
		}
		expect(lit).to_equal(8);
		expect(outside).to_be_false();
		deluge::gui::ui::copyOledPage(src, dest, kW, kH, std::nullopt);
		expect(dest == src).to_equal(true);
	});

	it("changes the scale from the SCALE list as one undo step, which undoes", _ {
		Over over;
		actionLogger.deleteAllLogs();
		const deluge::music::PitchClassSet before = currentSong->project.scale.key.mode;
		expect(openSongMenu(SongMenu::SelectScale)).to_be_true();
		expect(showing(cm::DescriptorId::SelectScale)).to_be_true();
		// The list's accept, with the menu still up over the view
		deluge::ports::song_actions().select_scale(deluge::test::preset("blues"));
		expect(currentSong->project.scale.key.mode).to_equal(deluge::test::preset_steps("blues"));
		expect(actionLogger.firstAction[BEFORE] != nullptr).to_equal(true);
		nullifyUIs();
		seat_root(deluge::ui::scenes::root_kind::kSession);
		actionLogger.revert(BEFORE, false, false);
		expect(currentSong->project.scale.key.mode).to_equal(before);
		actionLogger.deleteAllLogs();
	});

	it("opens a song menu in a new guest over the view", _ {
		Over over;
		expect(openSongMenu(SongMenu::ClearSong)).to_be_true();
		expect(showing(cm::DescriptorId::ClearSong)).to_be_true();
		expect(context_menus()).to_equal(std::size_t{1});
	});

	it("lets the view beneath show around the window, as legacy's transparent context menu does", _ {
		Over over;
		expect(openSongMenu(SongMenu::ClearSong)).to_be_true();
		// The window covers only its own rectangle: the shell draws the view's root scene beneath around it.
		const deluge::ui::gfx::oled::Size panel{128, 48};
		expect(cm::context_menu_scene().oled_footprint(deluge::ui::shell::SurfaceRole::Main, panel) ==
		       std::optional{deluge::ui::widgets::oled::option_window_rect(panel)})
		    .to_equal(true);
	});

	it("opens DONE from the drain once the global controls ask, when the export finishes with no window up", _ {
		Over over;
		deluge::base::notify::raise(deluge::base::notify::Dirty::StemExportFinished);
		// The global controls take the fact on the shell's tick and ask for DONE, which the next drain opens.
		drain_notifications();
		deluge::ui::test::root_input::tick();
		drain_notifications();
		expect(showing(cm::DescriptorId::DoneStemExport)).to_be_true();
	});

	it("puts DONE in the cancel window's place when the export finishes under it", _ {
		Over over;
		expect(openSongMenu(SongMenu::CancelStemExport)).to_be_true();
		expect(showing(cm::DescriptorId::CancelStemExport)).to_be_true();
		deluge::base::notify::raise(deluge::base::notify::Dirty::StemExportFinished);
		// The global controls take the fact on the shell's tick and ask for DONE, which the next drain opens.
		drain_notifications();
		deluge::ui::test::root_input::tick();
		drain_notifications();
		expect(showing(cm::DescriptorId::DoneStemExport)).to_be_true();
		expect(context_menus()).to_equal(std::size_t{1});
	});
});
// clang-format on

DELUGE_SPEC(song_menus_spec, song_menus_body)
