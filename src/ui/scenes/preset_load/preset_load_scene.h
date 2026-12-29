#pragma once

/// @file
/// @brief `PresetLoadScene` -- the preset load browser: choose a synth, kit or MIDI preset (or a synth for a kit row),
///        hearing each one as the selection lands on it, and keep one or put back what was there.
///
/// Legacy is `LoadInstrumentPresetUI` over `LoadUI`, `SlotBrowser`, `Browser` and `QwertyUI`. The browsing is the
/// browse core's (`browser::FileBrowse`), with the song's own instruments listed beside the card's files; the keys are
/// always up, with the favourites over them. What is the load browser's own is here: every landing loads the preset it
/// lands on, latest wins; BACK drops a load still out before it goes up a folder or out; Select or LOAD keeps a preset
/// and closes; SYNTH, KIT, MIDI and CV switch type; leaving (BACK at the top, or the mute column) puts back what the
/// visit started from; a long press opens LOAD PRESET with CLONE. Over a clip's view the audition column and the
/// vertical encoder stay the clip's, and only the mute column is greyed.
///
/// The loads are `bind::PresetLoad`'s: the scene hands it the selected entry, and reads back how a load ended. The
/// loader shows a load's error itself. `bind::PresetLoadRow` is the table's index.

#include "base/notify/dirty_set.h"
#include "ui/scenes/bind/ports/card_actions.h"
#include "ui/scenes/bind/ports/lister.h"
#include "ui/scenes/bind/ports/preset_load.h"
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

namespace deluge::ui::scenes::preset_load {

/// @brief The preset load browser's scene kind: `FirstApp + 12` (`registry.h`).
inline constexpr deluge::ui::shell::SceneKind kPresetLoadSceneKind =
    static_cast<deluge::ui::shell::SceneKind>(static_cast<uint8_t>(deluge::ui::shell::SceneKind::FirstApp) + 12);

/// @brief What one load browser is: its title, its row icon, its slots and folder, and the LEDs that blink.
struct PresetLoadDescriptor {
	std::string_view title;                 ///< the screen's title, as legacy spells it
	const gfx::oled::Icon* file_icon;       ///< a file row's icon
	const gfx::oled::Icon* file_icon_edge;  ///< a one-column part drawn after the icon (MIDI's), or null
	std::string_view slot_prefix;           ///< the prefix SHIFT steps whole slots of (`Browser::filePrefix`)
	std::string_view default_dir;           ///< the type's folder, and its favourites' category; a row that loads
	                                        ///< another type takes that type's, as it does its slots and song list
	bind::PresetType type;                  ///< what the row loads
	bind::SongInstruments song_instruments; ///< the song's instruments listed beside the files
	std::array<std::optional<deluge::ui::shell::ButtonId>, 2> blink_leds; ///< the type LEDs that blink
};

/// @return The descriptor of @p row; `Count` or past it answers the synth's.
[[nodiscard]] const PresetLoadDescriptor& descriptor(bind::PresetLoadRow row) noexcept;

class PresetLoadScene final : public deluge::ui::shell::Scene {
public:
	/// @brief Bind the browser to what it was opened over. Called before the push.
	void open(const menu::MenuContext& ctx) { ctx_ = ctx; }
	/// @brief The push did not happen: the browser is not up.
	void cancel_open() { ctx_ = {}; }

	deluge::ui::shell::SceneKind kind() const override { return kPresetLoadSceneKind; }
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
	/// The main pads, and the sidebar only over a view whose own sidebar is not the clip's (the keyboard's), where the
	/// browser draws the clip's (`LoadInstrumentPresetUI::renderSidebar`). The sidebar's pads are this browser's to
	/// answer either way.
	deluge::ui::shell::PadRegions pad_regions() const override {
		return sidebar_.has_value() ? deluge::ui::shell::PadRegions::All : deluge::ui::shell::PadRegions::Main;
	}
	deluge::ui::shell::GridPadClaim grid_pad_claim() const override { return deluge::ui::shell::GridPadClaim::All; }
	bool occludes_grid() const override { return false; }
	/// Over the keyboard the greyout lands at once (`LoadInstrumentPresetUI::opened`'s `skipGreyoutFade`); over any
	/// other view it fades in.
	[[nodiscard]] bool greyout_changes_instantly() const override { return ctx_.root_view == menu::RootView::Keyboard; }
	/// `LoadInstrumentPresetUI` is a plain `UI`: the playhead stops under the browser.
	[[nodiscard]] bool stops_root_animation() const override { return true; }
	/// Until its first folder lands the browser has nothing of its own to show, and the screen beneath shows, as
	/// it did while main's listing blocked.
	bool oled_transparent(deluge::ui::shell::SurfaceRole) const override { return !browse_.shown(); }
	/// `LoadInstrumentPresetUI::getGreyoutColsAndRows`: the mute column over a clip's view, every column otherwise.
	deluge::ui::widgets::grid::GreyoutMask greyout_mask() const override;

	// --- the menus over it ---------------------------------------------------------------------

	/// @brief LOAD PRESET's CLONE: load a copy of the selected preset. The menu stays up until the copy lands, which
	///        closes the browser with it.
	void clone_chosen();
	/// @brief The delete menu's OK, when this browser opened it: the host deletes the selected file.
	void delete_selected();
	/// @brief The card ended the deletion of @p path as @p outcome says: a removed file leaves the list, and the
	///        neighbour is selected. Ignored while closed.
	/// @param path The deleted file's full path.
	/// @param outcome How the deletion ended.
	void file_delete_done(std::string_view path, bind::FileDeleteOutcome outcome);
	/// @return Whether the browser is up.
	[[nodiscard]] bool is_open() const { return ctx_.ports.preset_load != nullptr; }

	// --- for specs ----------------------------------------------------------------------------

	[[nodiscard]] std::string_view entered_text() const { return browse_.entered_text(); }
	[[nodiscard]] int32_t file_index() const { return browse_.file_index(); }
	/// @return The selected entry, or none.
	[[nodiscard]] std::optional<bind::ListingEntry> selected() const { return browse_.selected(); }
	[[nodiscard]] std::string_view current_dir() const { return browse_.current_dir(); }
	[[nodiscard]] bind::PresetLoadRow row() const { return row_; }
	/// @return Whether a listing is out, queued, or landed and not yet applied: the selection is not final until not.
	[[nodiscard]] bool listing_busy() const { return browse_.busy(); }
	/// @return The ticket of the browser's last scroll-load: the load BACK drops while it is still out.
	[[nodiscard]] uint32_t scroll_ticket() const { return scroll_ticket_; }
	/// @brief Land on the file @p path names, as a favourite's recall does: its folder is listed, and the landing loads
	///        it.
	void select_path(std::string path) { browse_.by_path(std::move(path)); }

private:
	[[nodiscard]] const PresetLoadDescriptor& d() const { return descriptor(row_); }
	/// @brief List @p type's opening folder, landing where the visit says
	/// (`LoadInstrumentPresetUI::setupForOutputType`).
	void open_type(bind::PresetType type);
	/// @return The entry selected now, as a load is asked for it; @p direction is the move that landed there.
	[[nodiscard]] bind::LoadTarget target(int8_t direction) const;
	/// @brief Ask for a load of the selected entry (`currentFileChanged`).
	void load_selected(int8_t direction);
	/// @brief Answer the browse core: every landing loads; an opening listing's end is the visit's to know.
	deluge::ui::shell::Result answer(const browser::Browsed& b);
	/// @brief Select's or LOAD's short press (`enterKeyPress`): into a folder, or keep the selected preset.
	deluge::ui::shell::Result enter_key_press();
	/// @brief The long press (`timerCallback`): LOAD PRESET, FILE NOT SAVED, or nothing.
	deluge::ui::shell::Result long_press();
	/// @brief SYNTH, KIT, MIDI or CV (`changeOutputType`).
	deluge::ui::shell::Result change_type(bind::PresetType type);
	/// @brief Leave, putting back what the visit started from (`exitAction`).
	deluge::ui::shell::Result leave();
	/// @brief A press on the favourites row: recall the preset, or with SHIFT set or unset the slot.
	deluge::ui::shell::Result favourite_press(uint8_t position);
	/// @brief A pad in the sidebar: the mute column leaves, the audition column is the clip's (or leaves).
	deluge::ui::shell::Result sidebar_pad(const deluge::ui::shell::UiEvent& event);
	/// @brief Close the browser, and a menu over it, keeping what last landed.
	deluge::ui::shell::Result close();
	[[nodiscard]] deluge::ui::views::grid::KeyboardPads present_keys() const;

	menu::MenuContext ctx_{};
	bind::PresetLoadRow row_ = bind::PresetLoadRow::Synth;
	/// The type the browser loads now: the row's, until a type key switches it.
	bind::PresetType type_ = bind::PresetType::Synth;
	/// The type before a switch whose listing has not landed: a failed one puts it back.
	std::optional<bind::PresetType> type_before_;
	/// The listing out is an opening one (the browser's, or a type switch's): its landing is the visit's to know.
	bool opening_listing_ = false;
	/// The listing, the selection, the folders and the typed name: a member, as `core/file_browse.h` requires.
	browser::FileBrowse browse_;
	browser::FavouritesRow favourites_;
	/// The last scroll-load's ticket: the load BACK drops while it is still out.
	uint32_t scroll_ticket_ = 0;
	bool shift_ = false;

	/// The press of Select or LOAD that a release enters, and when it becomes a long press.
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
	/// The clip's sidebar, over the keyboard; read each grid pass.
	std::optional<bind::ClipSidebar> sidebar_;
};

/// @return The preset load browser.
[[nodiscard]] PresetLoadScene& preset_load_scene();

} // namespace deluge::ui::scenes::preset_load
