#pragma once

/// @file
/// @brief `SaveScene` -- the save browser: choose a folder and a name, and save the song under it.
///
/// Legacy is `SaveSongUI` over `SaveUI`, `SlotBrowser`, `Browser` and `QwertyUI`. The browsing (listing, selection,
/// folders, typing) is the browse core's (`browser::FileBrowse`), with typed names kept when they match nothing: a save
/// names a new file. What is the save browser's own is here: the name it offers on opening (the next free variation of
/// the song's name, `browser/naming.h`), SAVE and Select's short press saving and long press opening the options
/// (COLLECT MEDIA, CREATE FOLDER, DELETE), Shift+SAVE's delete, and the save's own course -- the input is refused while
/// it runs, a taken name asks to overwrite (`OverwriteFile`), a saved song closes the browser.
///
/// The work is `bind::SongSave`'s: the scene hands it a folder, a name and two flags, and reads back how the save
/// ended. `SaveTarget` is the table's index, so the preset, kit-row and pattern saves become rows rather than scenes.

#include "ui/scenes/bind/ports/card_actions.h"
#include "ui/scenes/bind/ports/lister.h"
#include "ui/scenes/bind/ports/song_save.h"
#include "ui/scenes/browser/core/file_browse.h"
#include "ui/scenes/browser/naming.h"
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
#include "ui/widgets/oled/text_edit.h"

#include "ui/views/grid/keyboard.h"

import std.compat;

import deluge.ui.gfx.oled.canvas;

namespace deluge::ui::scenes::save {

/// @brief The save browser's scene kind: `FirstApp + 10` (`registry.h`).
inline constexpr deluge::ui::shell::SceneKind kSaveSceneKind =
    static_cast<deluge::ui::shell::SceneKind>(static_cast<uint8_t>(deluge::ui::shell::SceneKind::FirstApp) + 10);

/// @brief What a save browser saves; `SceneId::arg` selects one.
enum class SaveTarget : uint16_t {
	Song = 0,       ///< the song (`SaveSongUI`)
	Synth,          ///< the current synth's preset (`SaveInstrumentPresetUI`)
	Kit,            ///< the current kit's preset
	MidiPreset,     ///< the current MIDI instrument's preset
	KitRow,         ///< a kit row's sound, as a synth preset (`SaveKitRowUI`)
	MelodicPattern, ///< the clip's notes (`SavePatternUI`)
	KitPattern,     ///< a kit clip's notes, every row (`SavePatternUI` under affect-entire)
	DrumPattern,    ///< the selected drum's row (`SavePatternUI` without affect-entire)
	MidiDevice,     ///< a MIDI track's device definition (`SaveMidiDeviceDefinitionUI`)
	Count,
};

/// @brief What one save browser is: its title, its row icon, and how it names a new file.
struct SaveDescriptor {
	std::string_view title;                ///< the screen's title, as legacy spells it
	const gfx::oled::Icon* file_icon;      ///< a file row's icon
	const gfx::oled::Icon* file_icon_edge; ///< a one-column part drawn after the icon (MIDI's), or null
	std::string_view slot_prefix;          ///< the prefix a slot name starts with ("SONG", "SYNT")
	std::string_view default_dir; ///< where the browser opens with no folder of its own, and is made if missing
	/// Blinks with BACK and SAVE: SESSION for the song, a preset's type; none for a pattern or a definition.
	std::optional<deluge::ui::shell::ButtonId> blink_led;
	bool view_leds_off; ///< the view LEDs go off while the browser is up (the song save)
	bool collect_media; ///< COLLECT MEDIA is among the options (the song save)
	/// The text starts as what is saved's own name, with no entry selected, whether or not its file is in the folder
	/// (a preset). Otherwise the browser lands on the song's file and offers its next free variation.
	bool keeps_name;
	bool uses_preset_port; ///< saved through `preset_save`, not `song_save`
	bool load_is_main;     ///< LOAD saves as Select does (a pattern, a definition)
	/// BACK in the default folder closes rather than going up a folder (a pattern, a definition).
	bool back_closes_in_default_dir;
};

/// @return The descriptor of @p target; `Count` or past it answers the song's.
[[nodiscard]] const SaveDescriptor& descriptor(SaveTarget target) noexcept;

/// @brief The save options' arms, in the menu's order.
enum class SaveOption : uint8_t {
	CollectMedia, ///< save, collecting the song's media into its own folder
	CreateFolder, ///< make a folder of the typed name and go into it
	Delete,       ///< delete the selected file
};

class SaveScene final : public deluge::ui::shell::Scene {
public:
	/// @brief What the browser is doing.
	enum class State : uint8_t {
		Browsing, ///< choosing a folder and a name
		Saving,   ///< a save runs: every input is refused until it ends
	};

	/// @brief How long Select or SAVE is held before it is a long press (`LONG_PRESS_DURATION`).
	static constexpr uint32_t kLongPressMs = 400;

	/// @brief Bind the browser to what it was opened over. Called before the push.
	void open(const menu::MenuContext& ctx) { ctx_ = ctx; }
	/// @brief The push did not happen: the browser is not up.
	void cancel_open() { ctx_ = {}; }

	deluge::ui::shell::SceneKind kind() const override { return kSaveSceneKind; }
	void render_oled(deluge::ui::shell::SurfaceRole role, deluge::ui::widgets::oled::OledFrame& frame) override;
	void render_grid(deluge::ui::widgets::grid::GridFrame& frame) override;
	deluge::ui::shell::Result after_render() override;
	deluge::ui::shell::Result handle(const deluge::ui::shell::UiEvent& event,
	                                 const deluge::ui::shell::UiContext& ctx) override;
	bool on_enter(const deluge::ui::shell::SceneId& id) override;
	void on_exit() override;
	std::optional<uint32_t> next_timer() const override;
	/// The listing is moved on every tick, drawn or not: a browser something covers still lands its folder and lets
	/// input go.
	void tick(uint32_t /*dt_ms*/) override { browse_.advance(); }
	/// While its folder lists, or a folder it asked for is being made, input waits for it (`Scene::defers_input`).
	[[nodiscard]] bool defers_input() const override { return browse_.waiting() || folder_being_made_.has_value(); }
	void leds(deluge::ui::widgets::core::LedFrame& frame) override;
	bool is_grid_overlay() const override { return true; }
	/// The sidebar too: `SaveUI::opened` clears it, and the browser leaves it dark.
	deluge::ui::shell::PadRegions pad_regions() const override { return deluge::ui::shell::PadRegions::All; }
	bool occludes_grid() const override { return false; }
	/// `SaveSongUI` is a plain `UI`: the playhead stops under the browser.
	bool stops_root_animation() const override { return true; }
	/// Until its first folder lands the browser has nothing of its own to show, and the screen beneath shows, as
	/// it did while main's listing blocked.
	bool oled_transparent(deluge::ui::shell::SurfaceRole) const override { return !browse_.shown(); }
	/// No greyout of its own (`SaveUI` leaves `getGreyoutColsAndRows` to the UI beneath): over the sound menu the
	/// menu's stands, over a view the view's.
	deluge::ui::widgets::grid::GreyoutMask greyout_mask() const override { return {}; }

	// --- the menus over it ---------------------------------------------------------------------

	/// @brief OVERWRITE's OK: save again over the taken name, as the save that found it asked.
	/// @return Whether the save started; a refused one closes the menu (`ContextMenu::buttonAction`'s `getOut`).
	[[nodiscard]] bool overwrite_confirmed();
	/// @brief One of the options' arms. COLLECT MEDIA saves; CREATE FOLDER makes the folder and goes into it; DELETE
	///        offers the selected file for deletion once the options menu has closed.
	/// @return Whether the options menu closes now (a save closes it when it ends instead).
	bool option_chosen(SaveOption option);
	/// @brief The options available now (`SaveSongOrInstrument::isCurrentOptionAvailable`), in the menu's order.
	[[nodiscard]] std::size_t options_now(std::span<uint8_t> out) const;
	/// @brief The delete menu's OK, when this browser opened it: the host deletes the selected file.
	void delete_selected();
	/// @brief The card ended the deletion of @p path as @p outcome says: the open browser says so, and a removed file
	/// leaves the list, and the neighbour is selected. Ignored while closed.
	/// @param path The deleted file's full path.
	/// @param outcome How the deletion ended.
	void file_delete_done(std::string_view path, bind::FileDeleteOutcome outcome);
	/// @return Whether the browser is up.
	[[nodiscard]] bool is_open() const { return ctx_.ports.song_save != nullptr || ctx_.ports.preset_save != nullptr; }

	// --- for specs ----------------------------------------------------------------------------

	[[nodiscard]] std::string_view entered_text() const { return browse_.entered_text(); }
	[[nodiscard]] int32_t file_index() const { return browse_.file_index(); }
	[[nodiscard]] int32_t entry_count() const { return browse_.entry_count(); }
	[[nodiscard]] std::optional<bind::ListingEntry> entry_at(int32_t index) const { return browse_.entry_at(index); }
	/// @return Whether a listing is out, queued, or landed and not yet applied: the selection is not final until not.
	[[nodiscard]] bool listing_busy() const { return browse_.busy(); }
	[[nodiscard]] int32_t cursor() const { return browse_.edit().cursor; }
	[[nodiscard]] std::string_view current_dir() const { return browse_.current_dir(); }
	[[nodiscard]] State state() const { return state_; }

private:
	/// @brief The name survey a listing feeds: the family of the name the browser opened on.
	class Survey final : public bind::NameObserver {
	public:
		void reset(std::string_view current, std::string_view slot_prefix);
		void restart() override;
		void observe(std::string_view file_name) override;
		[[nodiscard]] const browser::NameFamily& family() const { return *family_; }
		/// @return Whether the read passed the name itself, with any extension.
		[[nodiscard]] bool saw_current() const { return saw_current_; }
		/// @return The name, without extension, of the folder's highest slot (`SONG` and digits), or empty when it has
		///         none: what `next_slot_name` numbers on from.
		[[nodiscard]] std::string_view highest_slot() const { return highest_slot_; }

	private:
		std::optional<browser::NameFamily> family_;
		std::string current_;
		std::string slot_prefix_;
		std::string highest_slot_;
		uint32_t highest_number_ = 0;
		bool saw_current_ = false;
	};

	[[nodiscard]] const SaveDescriptor& d() const { return descriptor(target_); }
	/// @brief Answer the browse core: close on a failed listing; on the opening listing, offer the next free name.
	deluge::ui::shell::Result answer(const browser::Browsed& b);
	/// @brief The name the browser offers on opening (`Browser::applyListingSelection` with
	///        `mayDefaultToBrandNewNameOnEntry`): the song's own name is taken, so its next free variation, with no
	///        entry selected; the found file stays selected when no variation is free.
	void offer_new_name();
	/// @brief Select's or SAVE's short press (`SaveUI::enterKeyPress`): into a folder, or save under the name.
	deluge::ui::shell::Result enter_key_press();
	/// @brief Start a save under the name, unless one is refused.
	/// @return Whether it started.
	bool start_save(bool may_overwrite, bool collect_media);
	/// @brief The long press (`SaveUI::timerCallback`): the options, when any is available.
	deluge::ui::shell::Result long_press();
	/// @brief Push the context menu @p id over the browser.
	deluge::ui::shell::Result push_menu(uint16_t id);
	/// @brief Close the browser, and a menu over it.
	static deluge::ui::shell::Result close();
	[[nodiscard]] deluge::ui::views::grid::KeyboardPads present_keys() const;

	/// @name What the row saves, through its port
	/// @{
	[[nodiscard]] std::string_view target_name() const;
	[[nodiscard]] std::string_view target_dir() const;
	[[nodiscard]] std::string_view target_extension() const;
	[[nodiscard]] std::expected<void, bind::SaveRefusal> port_save(const bind::SaveRequest& request);
	[[nodiscard]] std::optional<bind::SaveOutcome> port_take_outcome();
	void port_request_make_folder(std::string_view path);
	[[nodiscard]] std::optional<std::expected<void, int16_t>> port_take_make_folder();
	/// @return Whether the folder listed holds an entry named @p name, caselessly, as the card compares names.
	[[nodiscard]] bool name_in_folder(std::string_view name);
	/// @}

	menu::MenuContext ctx_{};
	SaveTarget target_ = SaveTarget::Song;
	/// The listing, the selection, the folders and the typed name: a member, as `core/file_browse.h` requires.
	browser::FileBrowse browse_;
	Survey survey_;
	State state_ = State::Browsing;
	bool opening_ = false;         ///< the opening listing has not landed yet
	bool collect_media_ = false;   ///< the running save collects media: OVERWRITE's OK asks the same
	bool delete_menu_due_ = false; ///< DELETE was chosen in the options: open its menu next tick
	/// CREATE FOLDER's folder, asked of the card and not yet answered: it is gone into once it is made.
	std::optional<std::string> folder_being_made_;
	bool shift_ = false;

	/// The press of Select or SAVE that a release enters, and when it becomes a long press.
	std::optional<deluge::ui::shell::ButtonId> holding_;
	std::optional<uint32_t> hold_deadline_ms_;

	deluge::ui::widgets::grid::KeyboardLayoutKind layout_ = deluge::ui::widgets::grid::KeyboardLayoutKind{};
	deluge::ui::widgets::grid::TextKeyboardState kb_{};
	deluge::ui::widgets::core::Response resp_{};
	bool grid_pass_ = false;
	std::optional<uint32_t> backspace_due_ms_;
	deluge::ui::widgets::core::Blink cursor_blink_{};
	deluge::ui::widgets::core::ScrollText row_scroll_{};
	uint32_t last_render_ms_ = 0;
	bool back_blink_restart_ = true;
};

/// @return The one save browser.
[[nodiscard]] SaveScene& save_scene();

} // namespace deluge::ui::scenes::save
