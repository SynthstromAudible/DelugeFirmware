/// @file
/// @brief The guest's bridge under the song menu's two mode windows: the view beneath takes the main grid, the first
///        sidebar column and both scroll encoders as it is (`GridPadClaim::AuditionOnly`,
///        `Scene::passes_scroll_to_root`), and the audition column is the window's.

#include "app/hosts.h"
#include "gui/l10n/language.h"
#include "support/root_input.h"
#include "support/song_fixture.h"

#include "app/guest.h"
#include "gui/ui/song_menus.h"
#include "model/song/song.h"
#include "ui/scenes/context_menu/context_menu_scene.h" // IWYU pragma: keep — declares namespace deluge::ui::scenes::context_menu, which the cm alias names

#include <cstdint>

#include "ui/scenes/root_kinds.h"

#include "cppspec.hpp"
#include "support/spec_main.h"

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
		deluge::app::take_down_uis();
		deluge::app::change_root(deluge::ui::scenes::root_kind::kSession);
	}
	~Over() {
		deluge::app::take_down_uis();
		deluge::ui::scenes::spec::make_current(saved);
	}
	Over(const Over&) = delete;
	Over& operator=(const Over&) = delete;
};

} // namespace

// clang-format off
describe context_menu_bridge_body("the guest's bridge under a song mode window", $ {
	for (const SongMenu menu : {SongMenu::MidiLearnMode, SongMenu::SongMacros}) {
		it("hands the first sidebar column and the vertical scroll to the view beneath, and stays open", _ {
			Over over;
			expect(openSongMenu(menu)).to_be_true();
			deluge::ui::test::root_input::tick();
			// The song's one clip's status pad, on the row the scroll puts it: the session toggles the clip, playback
			// being off.
			const int32_t scroll = currentSong->persistentView.songViewYScroll;
			const int32_t row = -scroll;
			const bool was_active = over.song.clip->activeIfNoSolo;
			deluge::ui::test::root_input::pad(16, row, 64);
			deluge::ui::test::root_input::pad(16, row, 0);
			expect(over.song.clip->activeIfNoSolo).to_equal(!was_active);
			// The scroll stands at its floor, the clip on the top row: a turn up moves it.
			deluge::ui::test::root_input::vertical(1);
			expect(currentSong->persistentView.songViewYScroll).not_().to_equal(scroll);
			expect(deluge::app::guest().is_open()).to_be_true();
		});

		it("keeps the audition column, whose press closes the window", _ {
			Over over;
			expect(openSongMenu(menu)).to_be_true();
			deluge::ui::test::root_input::tick();
			deluge::ui::test::root_input::pad(17, 3, 64);
			deluge::ui::test::root_input::tick();
			expect(deluge::app::guest().is_open()).to_be_false();
		});
	}
});
// clang-format on

DELUGE_SPEC(context_menu_bridge_spec, context_menu_bridge_body)
