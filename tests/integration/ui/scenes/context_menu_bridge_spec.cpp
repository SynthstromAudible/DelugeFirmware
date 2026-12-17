/// @file
/// @brief The guest's bridge under the song menu's two mode windows: the view beneath takes the main grid, the first
///        sidebar column and both scroll encoders as it is (`GridPadClaim::AuditionOnly`,
///        `Scene::passes_scroll_to_root`), and the audition column is the window's.

#include "definitions_cxx.hpp"
#include "gui/l10n/language.h"
#include "support/song_fixture.h"

#include "gui/ui/root_ui.h"
#include "gui/ui/shell_host_ui.h"
#include "gui/ui/song_menus.h"
#include "gui/ui/ui.h"
#include "hid/display/oled_canvas/canvas.h"
#include "model/song/song.h"
#include "ui/scenes/context_menu/context_menu_scene.h" // IWYU pragma: keep — declares namespace deluge::ui::scenes::context_menu, which the cm alias names

#include <cstdint>
#include <format>
#include <string>
#include <vector>

#include "cppspec.hpp"
#include "support/spec_main.h"

namespace {

namespace cm = deluge::ui::scenes::context_menu;
using deluge::gui::ui::openSongMenu;
using deluge::gui::ui::SongMenu;

/// @brief A view beneath that records what it is handed, and through which hook.
class RecordingRoot final : public RootUI {
public:
	std::vector<std::string> calls;
	ActionResult padPassedBeneath(int32_t x, int32_t y, int32_t velocity) override {
		calls.push_back(std::format("pad({},{},{})", x, y, velocity));
		return ActionResult::DEALT_WITH;
	}
	ActionResult scrollPassedBeneath(bool horizontal, int32_t offset) override {
		calls.push_back(std::format("{}({})", horizontal ? "h" : "v", offset));
		return ActionResult::DEALT_WITH;
	}
	ActionResult padAction(int32_t x, int32_t y, int32_t velocity) override {
		calls.push_back(std::format("direct pad({},{},{})", x, y, velocity));
		return ActionResult::DEALT_WITH;
	}
	void renderOLED(deluge::hid::display::oled_canvas::Canvas& /*canvas*/) override {}
	UIType getUIType() override { return UIType::NONE; }
};

/// @brief A song current over the recording view, and no UI left open afterwards.
struct Over {
	deluge::ui::scenes::spec::SongFixture song = deluge::ui::scenes::spec::make_synth_song();
	Song* const saved = currentSong;
	RecordingRoot root;
	Over() {
		deluge::l10n::chosenLanguage = &deluge::l10n::built_in::english;
		deluge::ui::scenes::spec::make_current(song.song);
		nullifyUIs();
		setRootUILowLevel(&root);
	}
	~Over() {
		nullifyUIs();
		deluge::ui::scenes::spec::make_current(saved);
	}
	Over(const Over&) = delete;
	Over& operator=(const Over&) = delete;
};

} // namespace

// clang-format off
describe context_menu_bridge_body("the guest's bridge under a song mode window", $ {
	for (const SongMenu menu : {SongMenu::MidiLearnMode, SongMenu::SongMacros}) {
		it("hands the grid, the first sidebar column and both scroll encoders to the view beneath", _ {
			Over over;
			expect(openSongMenu(menu)).to_be_true();
			(void)shellHostUI.timerCallback();
			(void)shellHostUI.padAction(0, 0, 64);
			(void)shellHostUI.padAction(0, 0, 0);
			(void)shellHostUI.padAction(16, 3, 64);
			(void)shellHostUI.horizontalEncoderAction(1);
			(void)shellHostUI.verticalEncoderAction(-1);
			expect(over.root.calls)
			    .to_equal(std::vector<std::string>{"pad(0,0,64)", "pad(0,0,0)", "pad(16,3,64)", "h(1)", "v(-1)"});
			expect(isUIOpen(&shellHostUI)).to_be_true();
		});

		it("keeps the audition column, whose press closes the window", _ {
			Over over;
			expect(openSongMenu(menu)).to_be_true();
			(void)shellHostUI.timerCallback();
			(void)shellHostUI.padAction(17, 3, 64);
			(void)shellHostUI.timerCallback();
			expect(over.root.calls.empty()).to_be_true();
			expect(isUIOpen(&shellHostUI)).to_be_false();
		});
	}
});
// clang-format on

DELUGE_SPEC(context_menu_bridge_spec, context_menu_bridge_body)
