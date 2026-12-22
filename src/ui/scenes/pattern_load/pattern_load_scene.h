#pragma once

/// @file
/// @brief `PatternLoadScene` -- the pattern load browser: choose a pattern file to paste into the current clip, hearing
///        it first with PLAY, and keep it or put the clip back.
///
/// Legacy is `LoadPatternUI` over `LoadUI`, `SlotBrowser`, `Browser` and `QwertyUI`. The browsing is the browse core's
/// (`browser::FileBrowse`); the keys are always up, with the favourites over them. What is the pattern browser's own is
/// here: the open previews the pattern the listing lands on; a turn previews nothing (without overwriting it undoes the
/// last paste); PLAY previews the selected pattern and sounds it; Select or LOAD pastes it and closes, the paste
/// landing after; BACK in the pattern folder, or a sidebar pad, undoes the visit and closes. The paste mode, chosen
/// with LOAD + X, shows its popup as the browser opens.
///
/// The reads and the undo actions are `bind::PatternLoad`'s; the loader shows a read's error itself.
/// `bind::PatternRow` is the table's index.

#include "base/notify/dirty_set.h"
#include "ui/scenes/bind/ports/card_actions.h"
#include "ui/scenes/bind/ports/pattern_load.h"
#include "ui/scenes/browser/core/favourites_row.h"
#include "ui/scenes/browser/core/file_browse.h"
#include "ui/scenes/menu/context.h"
#include "ui/shell/profile.h"
#include "ui/shell/scene.h"
#include "ui/widgets/core/led_frame.h"
#include "ui/widgets/core/response.h"
#include "ui/widgets/core/state.h"
#include "ui/widgets/grid/effects.h"
#include "ui/widgets/grid/frame.h"
#include "ui/widgets/grid/keyboard.h"
#include "ui/widgets/oled/frame.h"

#include "ui/views/grid/keyboard.h"

import std.compat;

import deluge.ui.gfx.oled.canvas;

namespace deluge::ui::scenes::pattern_load {

/// @brief The pattern load browser's scene kind: `FirstApp + 13` (`registry.h`).
inline constexpr deluge::ui::shell::SceneKind kPatternLoadSceneKind =
    static_cast<deluge::ui::shell::SceneKind>(static_cast<uint8_t>(deluge::ui::shell::SceneKind::FirstApp) + 13);

/// @brief What one pattern load browser is: its title, its row icon and its folder.
struct PatternLoadDescriptor {
	std::string_view title;                ///< the screen's title, as legacy spells it
	const gfx::oled::Icon* file_icon;      ///< a file row's icon
	const gfx::oled::Icon* file_icon_edge; ///< a one-column part drawn after the icon, or null
	std::string_view default_dir;          ///< the row's folder, the top BACK leaves from, and its favourites' category
};

/// @return The descriptor of @p row; `Count` or past it answers the melodic one's.
[[nodiscard]] const PatternLoadDescriptor& descriptor(bind::PatternRow row) noexcept;

class PatternLoadScene final : public deluge::ui::shell::Scene {
public:
	/// @brief Bind the browser to what it was opened over. Called before the push.
	void open(const menu::MenuContext& ctx) { ctx_ = ctx; }
	/// @brief The push did not happen: the browser is not up.
	void cancel_open() { ctx_ = {}; }

	deluge::ui::shell::SceneKind kind() const override { return kPatternLoadSceneKind; }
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
	/// The main pads: the sidebar is the clip view's, drawn beneath under the greyout; its pads are this browser's to
	/// answer.
	deluge::ui::shell::PadRegions pad_regions() const override { return deluge::ui::shell::PadRegions::Main; }
	deluge::ui::shell::GridPadClaim grid_pad_claim() const override { return deluge::ui::shell::GridPadClaim::All; }
	bool occludes_grid() const override { return false; }
	/// `LoadPatternUI` is a plain `UI`: the playhead stops under the browser.
	bool stops_root_animation() const override { return true; }
	/// Until its first folder lands the browser has nothing of its own to show, and the screen beneath shows, as
	/// it did while main's listing blocked.
	bool oled_transparent(deluge::ui::shell::SurfaceRole) const override { return !browse_.shown(); }
	/// `LoadPatternUI::getGreyoutColsAndRows` with the keys up: the sidebar alone.
	deluge::ui::widgets::grid::GreyoutMask greyout_mask() const override {
		return browse_.shown() ? deluge::ui::widgets::grid::GreyoutMask{.cols = 0b11, .rows = 0}
		                       : deluge::ui::widgets::grid::GreyoutMask{};
	}

	/// @brief The delete menu's OK, when this browser opened it: the host deletes the selected file.
	void delete_selected();
	/// @brief The card ended the deletion of @p path as @p outcome says: a removed file leaves the list, the neighbour
	/// is
	///        selected and the loader told the selection moved. Ignored while closed.
	/// @param path The deleted file's full path.
	/// @param outcome How the deletion ended.
	void file_delete_done(std::string_view path, bind::FileDeleteOutcome outcome);
	/// @return Whether the browser is up.
	[[nodiscard]] bool is_open() const { return ctx_.ports.pattern_load != nullptr; }

	// --- for specs ----------------------------------------------------------------------------

	[[nodiscard]] std::string_view entered_text() const { return browse_.entered_text(); }
	[[nodiscard]] int32_t file_index() const { return browse_.file_index(); }
	[[nodiscard]] std::string_view current_dir() const { return browse_.current_dir(); }
	[[nodiscard]] bind::PatternRow row() const { return row_; }
	/// @return Whether a listing is out, queued, or landed and not yet applied: the selection is not final until not.
	[[nodiscard]] bool listing_busy() const { return browse_.busy(); }

private:
	[[nodiscard]] const PatternLoadDescriptor& d() const { return descriptor(row_); }
	/// @return The selected file's path, or none on a folder or nothing.
	[[nodiscard]] std::optional<std::string> selected_file() const;
	/// @brief Answer the browse core: the opening landing previews, a move tells the loader.
	deluge::ui::shell::Result answer(const browser::Browsed& b);
	/// @brief Select's or LOAD's short press (`enterKeyPress`): into a folder, or paste the pattern and close.
	deluge::ui::shell::Result enter_key_press();
	/// @brief PLAY: a press previews the selected pattern; press and release sound it.
	deluge::ui::shell::Result play(bool on);
	/// @brief Undo the visit and close (BACK in the pattern folder, or a sidebar pad).
	deluge::ui::shell::Result leave();
	/// @brief A press on the favourites row: recall the pattern, or with SHIFT set or unset the slot.
	deluge::ui::shell::Result favourite_press(uint8_t position);
	/// @brief Close the browser, and a menu over it: a preview still out is dropped, a paste lands.
	deluge::ui::shell::Result close();
	[[nodiscard]] deluge::ui::views::grid::KeyboardPads present_keys() const;

	menu::MenuContext ctx_{};
	bind::PatternRow row_ = bind::PatternRow::Melodic;
	/// The listing out is the opening one: its landing is previewed.
	bool opening_listing_ = false;
	/// The listing, the selection, the folders and the typed name: a member, as `core/file_browse.h` requires.
	browser::FileBrowse browse_;
	browser::FavouritesRow favourites_;
	bool shift_ = false;
	/// A delete moved the selection since the last tick: the next one redraws.
	bool deleted_repaint_ = false;

	/// The press of Select or LOAD that a release enters, and when its long press is.
	std::optional<deluge::ui::shell::ButtonId> holding_;
	std::optional<uint32_t> hold_deadline_ms_;

	deluge::ui::widgets::grid::KeyboardLayoutKind layout_ = deluge::ui::widgets::grid::KeyboardLayoutKind{};
	deluge::ui::widgets::grid::TextKeyboardState kb_{};
	deluge::ui::widgets::core::Response resp_{};
	bool grid_pass_ = false;
	std::optional<uint32_t> backspace_due_ms_;
	deluge::ui::widgets::core::Blink cursor_blink_{};
	deluge::ui::widgets::core::ScrollText row_scroll_{};
	bool back_blink_restart_ = true;
	uint32_t last_render_ms_ = 0;
};

/// @return The pattern load browser.
[[nodiscard]] PatternLoadScene& pattern_load_scene();

} // namespace deluge::ui::scenes::pattern_load
