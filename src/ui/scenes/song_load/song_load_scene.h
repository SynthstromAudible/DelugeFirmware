#pragma once

/// @file
/// @brief `SongLoadScene` -- the song browser: choose a song, see its preview pads, and load it.
///
/// Legacy is `LoadSongUI` over `LoadUI`, `SlotBrowser`, `Browser` and `QwertyUI`. The browsing is the browse core's
/// (`browser::FileBrowse`); what is the song browser's own is here: the root's pads sliding down out of view as it
/// opens and back up as it leaves, each song's preview sliding in from the side as the selection moves onto it, the
/// keyboard a pad press or KEYBOARD brings up, and Select or LOAD beginning the load on the press.
///
/// The load is `bind::SongLoad`'s. While it stages the song the browser stays up, takes nothing but BACK, which drops
/// the load, and comes back to browsing if the stage fails (its error shown). Once the loader has begun, it takes
/// every UI down, this one with it; the rest of the load has no browser.

#include "base/notify/dirty_set.h"
#include "ui/scenes/bind/ports/card_actions.h"
#include "ui/scenes/browser/core/favourites_row.h"
#include "ui/scenes/browser/core/file_browse.h"
#include "ui/scenes/menu/context.h"
#include "ui/shell/profile.h"
#include "ui/shell/scene.h"
#include "ui/widgets/core/input.h"
#include "ui/widgets/core/led_frame.h"
#include "ui/widgets/core/response.h"
#include "ui/widgets/core/state.h"
#include "ui/widgets/grid/frame.h"
#include "ui/widgets/grid/keyboard.h"
#include "ui/widgets/grid/scroll_transition.h"
#include "ui/widgets/grid/vertical_transition.h"

#include "ui/views/grid/keyboard.h"
#include "ui/widgets/oled/frame.h"

import std.compat;

import deluge.ui.gfx.grid.pad_grid;

namespace deluge::ui::scenes::song_load {

/// @brief The song browser's scene kind: `FirstApp + 11` (`registry.h`).
inline constexpr deluge::ui::shell::SceneKind kSongLoadSceneKind =
    static_cast<deluge::ui::shell::SceneKind>(static_cast<uint8_t>(deluge::ui::shell::SceneKind::FirstApp) + 11);

class SongLoadScene final : public deluge::ui::shell::Scene {
public:
	/// @brief What the browser is doing.
	enum class State : uint8_t {
		Opening,  ///< the root's pads slide down out of view
		Browsing, ///< choosing a song
		Staging,  ///< the chosen song is being read: only BACK, which drops it
		Leaving,  ///< the root's pads slide back up; the browser closes when they are in
	};

	/// @brief Bind the browser to what it was opened over. Called before the push.
	void open(const menu::MenuContext& ctx) { ctx_ = ctx; }
	/// @brief The push did not happen: the browser is not up.
	void cancel_open() { ctx_ = {}; }

	deluge::ui::shell::SceneKind kind() const override { return kSongLoadSceneKind; }
	void render_oled(deluge::ui::shell::SurfaceRole role, deluge::ui::widgets::oled::OledFrame& frame) override;
	void render_grid(deluge::ui::widgets::grid::GridFrame& frame) override;
	deluge::ui::shell::Result after_render() override;
	deluge::ui::shell::Result handle(const deluge::ui::shell::UiEvent& event,
	                                 const deluge::ui::shell::UiContext& ctx) override;
	bool on_enter(const deluge::ui::shell::SceneId& id) override;
	void on_exit() override;
	/// @brief A favourites bank finished loading (`Dirty::FavouritesBank`): the row shows it, its flash starting over.
	void on_model_changed(const base::notify::DirtySet& dirty) override;
	std::optional<uint32_t> next_timer() const override;
	/// The listing is moved on every tick, drawn or not: a browser something covers still lands its folder and lets
	/// input go.
	void tick(uint32_t /*dt_ms*/) override { browse_.advance(); }
	/// While its folder lists, input waits for it (`Scene::defers_input`).
	[[nodiscard]] bool defers_input() const override { return browse_.waiting(); }
	void leds(deluge::ui::widgets::core::LedFrame& frame) override;
	bool is_grid_overlay() const override { return true; }
	deluge::ui::shell::PadRegions pad_regions() const override { return deluge::ui::shell::PadRegions::All; }
	bool occludes_grid() const override { return false; }
	/// `LoadSongUI` is a plain `UI`: the playhead stops under the browser.
	bool stops_root_animation() const override { return true; }
	/// Until its first folder lands the browser has nothing of its own to show, and the screen beneath shows, as
	/// it did while main's listing blocked.
	bool oled_transparent(deluge::ui::shell::SurfaceRole) const override { return !browse_.shown(); }

	// --- for specs ----------------------------------------------------------------------------

	[[nodiscard]] std::string_view entered_text() const { return browse_.entered_text(); }
	[[nodiscard]] int32_t file_index() const { return browse_.file_index(); }
	[[nodiscard]] std::string_view current_dir() const { return browse_.current_dir(); }
	[[nodiscard]] State state() const { return state_; }
	[[nodiscard]] bool keys_visible() const { return keys_visible_; }
	/// @return Whether a horizontal slide (a move's, or a preview's coming in) is running.
	[[nodiscard]] bool sliding() const { return horizontal_.active; }
	[[nodiscard]] bool is_open() const { return ctx_.ports.song_load != nullptr; }
	/// @brief The delete menu's OK, when this browser opened it: the host deletes the selected file.
	void delete_selected();
	/// @brief The card ended the deletion of @p path as @p outcome says: a removed file leaves the list and the
	/// neighbour
	///        is selected, the preview left as it is (`Browser::currentFileDeleted`'s `currentFileChanged(0)`). Ignored
	///        while closed.
	/// @param path The deleted file's full path.
	/// @param outcome How the deletion ended.
	void file_delete_done(std::string_view path, bind::FileDeleteOutcome outcome);

private:
	/// @brief Answer the browse core: close on a failed listing; preview the song a listing or a move lands on.
	deluge::ui::shell::Result answer(const browser::Browsed& b);
	/// @brief Ask for the selected song's preview (none for a folder or no selection); a move slides the pads out the
	///        way it went while the preview is read (`LoadSongUI::currentFileChanged`).
	void preview_selected(int8_t direction);
	/// @brief Select's or LOAD's press: into a folder, or begin loading the song.
	deluge::ui::shell::Result enter_key_press();
	/// @brief A press on the favourites row: recall the song, or with SHIFT set or unset the slot.
	deluge::ui::shell::Result favourite_press(uint8_t position);
	/// @brief Leave: the root's pads slide back up (`LoadSongUI::exitAction`), then the browser closes.
	void leave();
	static deluge::ui::shell::Result close();
	[[nodiscard]] bool scrolling() const { return vertical_.active || horizontal_.active; }
	[[nodiscard]] deluge::ui::views::grid::KeyboardPads present_keys() const;

	menu::MenuContext ctx_{};
	browser::FileBrowse browse_;
	/// The favourites over the keys, in the `SONG` category (`LoadSongUI::opened`).
	browser::FavouritesRow favourites_;
	State state_ = State::Browsing;

	/// What the pads show of the browser's own: the preview, or the keys.
	gfx::grid::PadGrid preview_{gfx::grid::kDelugeGrid};
	bool keys_visible_ = false;        ///< `qwertyVisible`: a pad types rather than reveals
	bool keys_always_visible_ = false; ///< `qwertyAlwaysVisible`, KEYBOARD's toggle
	/// `qwertyCurrentlyDrawnOnscreen`: the keys are on the pads. They stay when KEYBOARD hides them (legacy draws them
	/// only on the way in) until a move's preview replaces them.
	bool keys_drawn_ = false;
	/// A favourite's recall is listing its folder: the arrival slides the preview in.
	bool recall_pending_ = false;
	bool keyboard_led_touched_ = false;
	std::optional<int8_t> preview_slide_; ///< a move's direction, owed a slide in once its preview is read

	widgets::grid::VerticalTransition vertical_{};
	widgets::grid::ScrollTransition horizontal_{};
	bool vertical_due_ = false;                   ///< the opening (or leaving) slide starts on the next grid pass
	std::optional<gfx::grid::PadGrid> last_pads_; ///< what the browser's pads showed, for the slides to start from

	deluge::ui::widgets::grid::KeyboardLayoutKind layout_ = deluge::ui::widgets::grid::KeyboardLayoutKind{};
	deluge::ui::widgets::grid::TextKeyboardState kb_{};
	deluge::ui::widgets::core::Response resp_{};
	std::optional<deluge::ui::widgets::core::PadEvent> reveal_press_;
	bool grid_pass_ = false;
	std::optional<uint32_t> backspace_due_ms_;
	deluge::ui::widgets::core::Blink cursor_blink_{};
	deluge::ui::widgets::core::ScrollText row_scroll_{};
	uint32_t last_render_ms_ = 0;
	bool back_blink_restart_ = true;
	bool shift_ = false;
};

/// @return The one song browser.
[[nodiscard]] SongLoadScene& song_load_scene();

} // namespace deluge::ui::scenes::song_load
