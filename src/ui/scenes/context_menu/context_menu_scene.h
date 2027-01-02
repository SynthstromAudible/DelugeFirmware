#pragma once

/// @brief `ContextMenuScene` -- the one scene that replaces legacy's `gui::ContextMenu` hierarchy.
///
/// Legacy has a `ContextMenu` base (`origin/main:src/deluge/gui/context_menu/context_menu.{h,cpp}`) and about a dozen
/// subclasses, every one of which differs only in three virtuals -- `getTitle()`, `getOptions()`
/// and `acceptCurrentOption()` -- plus, for a handful, `isCurrentOptionAvailable()` and
/// `getAcceptButton()`. Those three virtuals are the whole of `Descriptor` below, and
/// `SceneId::arg` selects one, so the subclass hierarchy becomes a table exactly as
/// `rename::Target` turned `origin/main:src/deluge/gui/ui/rename/`'s into one.
///
/// **Ports.** `ContextMenu::renderOLED`, `selectEncoderAction`, `buttonAction`, `padAction`, `focusRegained`,
/// `getGreyoutColsAndRows` and `setupAndCheckAvailability`.
///
/// **How it draws.** The scene keeps the state and makes every decision; `present_window`
/// (`ui/scenes/context_menu/present_window.h`) fills a `views::oled::ContextMenuWindow` from the descriptor and the
/// selection, and `views::oled::context_menu` draws it. The select turn is the scene's: a descriptor's `on_move` can
/// write the model, so `render_oled` claims the turn, moves the selection and runs `on_move` before the window is
/// filled, and the frame shows the result. The select press and BACK are the view's to claim; the scene acts on what it
/// returns in `after_render`. It never allocates and reads no clock but the frame's own `now_ms()`.

#include "ui/scenes/menu/context.h"

import deluge.ui.l10n.id;

import std.compat;

import deluge.ui.gfx.oled.geometry;
import deluge.ui.widgets.core.led_frame;
import deluge.ui.widgets.core.state;
import deluge.ui.widgets.grid.effects;
import deluge.ui.widgets.oled.frame;
import deluge.ui.widgets.oled.popup;
import deluge.ui.views.oled.context_menu;
import deluge.ui.shell.profile;
import deluge.ui.shell.scene;

namespace deluge::ui::scenes::context_menu {

/// @brief Which context menu `SceneId::arg` names.
///
/// Every context menu the scenes open: the five `reset_settings::Reset` items
/// (`origin/main:src/deluge/gui/menu_item/reset_settings/reset.h`, `nodes::reset_flash` .. `nodes::reset_all`),
/// `audio_clip::AudioSourceSelector` (`nodes::audio_source_selector`), and the sample browser's two long-press menus
/// (`origin/main:src/deluge/gui/context_menu/sample_browser/kit.cpp`,
/// `origin/main:src/deluge/gui/context_menu/sample_browser/synth.cpp`), which `BrowserScene` opens; and the song
/// menus, which the app opens through `gui::ui::openSongMenu` (`ports/song_menus.h`): clear song from the views and
/// the root scenes, the stem export's two, and the song menu's MIDI LEARN and SONG MACROS. The others are still opened
/// from the legacy views in `src/deluge` -- `clipSettings` / `newClipType` from
/// `origin/main:src/deluge/gui/views/session_view.cpp`.
///
/// @note `padAction` and `getGreyoutColsAndRows` are not descriptor business for `AudioSource`:
///       `AudioInputSelector`'s read the session view
///       (`origin/main:src/deluge/gui/context_menu/audio_input_selector.cpp`), which no scene reads, so this scene
///       greys the rows its opener names (`grey_rows`), else the descriptor's, and a pad press closes the menu.
enum class DescriptorId : uint16_t {
	ResetFlash = 0,
	ResetCommunityFeatures,
	ResetMidiFollow,
	ResetMidiDevices,
	ResetAll,
	/// `context_menu::audioInputSelector` (`origin/main:src/deluge/gui/context_menu/audio_input_selector.{h,cpp}`),
	/// opened by `audio_clip::AudioSourceSelector::selectButtonPress`
	/// (`origin/main:src/deluge/gui/menu_item/audio_clip/audio_source_selector.h`); it uses `initial_option`, `on_move`
	/// and `footer`.
	AudioSource,
	/// `context_menu::sample_browser::kit`: SAMPLES, {LOAD ALL, SLICE}; SLICE, on a file only, opens the slicer.
	SampleBrowserKit,
	/// `context_menu::sample_browser::synth`: LOAD FILES, {MULTISAMPLES, BASIC, SINGLE-CYCLE, WAVETABLE}.
	SampleBrowserSynth,
	/// `context_menu::deleteFile` (`origin/main:src/deluge/gui/context_menu/delete_file.cpp`), opened by a browser's
	/// Shift+SAVE: "DELETE?", {OK}.
	DeleteFile,
	/// `context_menu::clearSong` (`origin/main:src/deluge/gui/context_menu/clear_song.cpp`), opened by SHIFT+LOAD in a
	/// view and by the root scenes' clear-song open: "CLEAR SONG?", {OK}; OK replaces the song.
	ClearSong,
	/// `context_menu::cancelStemExport` (`origin/main:src/deluge/gui/context_menu/stem_export/cancel_stem_export.cpp`),
	/// opened by BACK while stems export: "STOP EXPORT STEMS?", {OK}.
	CancelStemExport,
	/// `context_menu::doneStemExport` (`origin/main:src/deluge/gui/context_menu/stem_export/done_stem_export.cpp`),
	/// opened when the export ends: "DONE EXPORT STEMS", {OK}.
	DoneStemExport,
	/// `context_menu::midiLearnMode` (`origin/main:src/deluge/gui/context_menu/midi_learn_mode.cpp`), opened by the
	/// song menu's MIDI LEARN over the song view, whose MIDI learn mode it holds: "MIDI LEARN", {EXIT}.
	MidiLearnMode,
	/// `context_menu::configureSongMacros` (`origin/main:src/deluge/gui/context_menu/configure_song_macros.cpp`),
	/// opened by the song menu's SONG MACROS over the song view, whose macro configuration it holds: "SONG MACROS",
	/// {EXIT}.
	SongMacros,
	/// `context_menu::overwriteFile` (`origin/main:src/deluge/gui/context_menu/overwrite_file.cpp`), opened by the
	/// save browser when the name is taken: "OVERWRITE?", {OK}. OK, or the keyboard's Enter, saves again over it.
	OverwriteFile,
	/// `context_menu::saveSongOrInstrument` (`origin/main:src/deluge/gui/context_menu/save_song_or_instrument.cpp`),
	/// the save browser's long press: "OPTIONS", {COLLECT MEDIA, CREATE FOLDER, DELETE}, each shown only while
	/// available.
	SaveOptions,
	/// `context_menu::loadInstrumentPreset` (`origin/main:src/deluge/gui/context_menu/load_instrument_preset.cpp`), the
	/// preset load browser's long press: "LOAD PRESET", {CLONE}. CLONE loads a copy; the menu stays up until it lands,
	/// which closes the browser with it.
	LoadPreset,
	/// main #5345's `context_menu::selectScale` (the scale list), opened by
	/// SHIFT + SCALE in a scale-mode clip or the keyboard: "SCALE", the song's active scales and its user scale, the
	/// current one listed and highlighted even if switched off; SELECT changes to it, BACK cancels.
	SelectScale,
	/// `context_menu::clip_settings::clipSettings` (`origin/main:src/deluge/gui/context_menu/clip_settings/
	/// clip_settings.cpp`), opened by SELECT with a session clip's status pad held (rows) or its pad held (grid):
	/// "CLIP SETTINGS", {CONVERT TO AUDIO (an instrument clip only), CLIP MODE, CLIP NAME}. CLIP MODE opens the launch
	/// style inside the window, BACK returning here; CLIP NAME opens the rename scene on the clip over the menu.
	ClipSettings,
	/// `context_menu::clip_settings::launchStyle` (`.../clip_settings/launch_style.cpp`), reached from CLIP SETTINGS:
	/// "CLIP MODE", {DEFAULT, FILL, ONCE}, opened on the clip's style; the style follows the cursor.
	LaunchStyle,
	/// #5425's `context_menu::ResetParamValues` (upstream PR 5425 at 9bdd98940), opened by the Actions
	/// menus' RESET PARAM VALUES: "ARE YOU SURE?", {OK}; OK returns the set the menu edits to its owner's baselines.
	ResetParamValues,
	Count,
};

/// @brief The cursor and the scroll window, as one value: legacy's `currentOption` / `scrollPos`
///        pair (`origin/main:src/deluge/gui/context_menu/context_menu.h`).
struct Selection {
	uint8_t option = 0;
	uint8_t scroll = 0;
	bool operator==(const Selection&) const = default;
};

/// @brief What a menu does once its option is accepted: legacy's "returns false, so the UI exits" made explicit.
enum class AfterAccept : uint8_t {
	Close,    ///< The menu closes.
	StayOpen, ///< The menu stays up: work the accept started closes it once it ends.
};

/// @brief One LED a descriptor sets while its menu is up, beyond the BACK blink every menu has.
struct LedSetting {
	deluge::ui::widgets::core::LedId led;
	deluge::ui::widgets::core::LedState state;
};

/// @name The descriptor's hooks
/// @{
using AcceptFn = AfterAccept (*)(const menu::MenuContext&, uint8_t option);
using InitialFn = uint8_t (*)(const menu::MenuContext&);
using OnMoveFn = void (*)(const menu::MenuContext&, Selection&);
using FooterFn = std::optional<std::string_view> (*)(const menu::MenuContext&, std::span<char> scratch);
using OptionsNowFn = std::size_t (*)(const menu::MenuContext&, std::span<uint8_t> out);
using PadFn = deluge::ui::shell::Result (*)(const menu::MenuContext&, const deluge::ui::shell::UiEvent&,
                                            const deluge::ui::shell::UiContext&);
using BackFn = void (*)(const menu::MenuContext&);
using BusyFn = bool (*)(const menu::MenuContext&);
using SubmenuFn = std::optional<DescriptorId> (*)(const menu::MenuContext&, uint8_t option);
using OpensSceneFn = std::optional<deluge::ui::shell::SceneId> (*)(const menu::MenuContext&, uint8_t option);
/// @}

/// @brief What one context menu shows and does -- one legacy `ContextMenu` subclass, as data.
struct Descriptor {
	/// @brief The window heading (`ContextMenu::getTitle`).
	deluge::ui::l10n::TextId title;

	/// @brief The options, in legacy's `getOptions()` order.
	///
	/// @note Dynamic availability (`isCurrentOptionAvailable()`) is `options_now`: the scene works on the list
	///       with the unavailable entries removed, which is what legacy's render and turn loops amount to.
	std::span<const deluge::ui::l10n::TextId> options;

	/// @brief `ContextMenu::acceptCurrentOption()`, saying whether the menu then closes.
	///
	/// @note The factory resets ignore both parameters (global calls, one option each); the sample
	///       browser's synth menu switches on the option. They are what `acceptCurrentOption()`
	///       reads off `this` (`soundEditor`'s resolved context, and `currentOption`), and every
	///       remaining legacy subclass needs both: `ClipSettingsMenu`
	///       and `NewClipType` switch on the option, and all of them address a model object the
	///       `MenuContext` carries.
	AcceptFn accept;

	/// @brief Which option the menu opens on, or null for legacy's own "the first available one".
	///
	/// `ContextMenu::setupAndCheckAvailability` walks to the first available option and seeds
	/// `scrollPos` from it; with availability expressed by compaction that is option 0, which is what
	/// a null hook means. `AudioInputSelector::setupAndCheckAvailability`
	/// (`origin/main:src/deluge/gui/context_menu/audio_input_selector.cpp`) replaces the walk outright: it maps
	/// `audioOutput->inputChannel` onto its own `Value` enum and puts both `currentOption` and
	/// `scrollPos` there.
	///
	/// @return The option to open on. Clamped into the list by the scene, so a hook cannot open the
	///         menu on a row that is not there.
	InitialFn initial_option = nullptr;

	/// @brief Commit-on-turn, or null for a menu that commits only when the accept button is pressed.
	///
	/// `AudioInputSelector::selectEncoderAction` (`origin/main:src/deluge/gui/context_menu/audio_input_selector.cpp`)
	/// calls the base and then *writes the model* -- `audioOutput->inputChannel`, the recording source, and the
	/// `defaultAudioOutputInputChannel` global -- so the audio input follows the cursor and backing out with BACK
	/// leaves the last row you passed through selected. That is legacy's behaviour, not an accident, and it is the
	/// reason this is a hook rather than something the accept path could cover.
	///
	/// Takes the `Selection` by reference because legacy's override writes `scrollPos` as well
	/// ("Keep Track on the first visible row so the selected track name has room below
	/// it").
	OnMoveFn on_move = nullptr;

	/// @brief An extra line under the option rows, or null for none.
	///
	/// `AudioInputSelector::renderOLED` draws the base window and then a line naming the
	/// track it is recording from -- only while the channel is `SPECIFIC_OUTPUT`, which is why this
	/// returns a view rather than being a plain string id: the text is a model object's name, and
	/// whether there is any at all is a runtime question.
	///
	/// @param scratch Storage the returned view may point into; it outlives the render call. May be
	///                ignored by a hook returning a static or model-owned string.
	/// @return The footer text, or nothing for none.
	FooterFn footer = nullptr;
	/// @brief How the footer is drawn: `AudioInputSelector`'s arrow by default, `ConfigureSongMacros`' plain line.
	deluge::ui::widgets::oled::OptionFooter footer_style = deluge::ui::widgets::oled::OptionFooter::Pointed;

	/// @brief `isCurrentOptionAvailable()`, or null for a menu whose every option always is.
	///
	/// Asked again before every render, turn and accept, since what it reads -- the sample browser's
	/// item -- can change under the open menu.
	/// @param out Receives the available options' indexes into `options`, in order.
	/// @return How many were written; zero refuses to open.
	OptionsNowFn options_now = nullptr;

	/// @brief `padAction`, or null for the base class's: a press closes the menu.
	PadFn pad = nullptr;

	/// @brief While true, BACK, Select and pads are refused: the menu has started work that closes it once it ends.
	BusyFn busy = nullptr;

	/// @brief The LEDs the menu sets while it is up, beyond the BACK blink (`focusRegained`): `ContextMenuForSaving`'s
	///        SAVE blink and LOAD off, for one.
	std::span<const LedSetting> leds{};

	/// @brief A button besides Select that accepts the option on its press, its release swallowed
	///        (`ContextMenu::getAcceptButton`): SAVE for `ContextMenuForSaving`'s menus. `ButtonId::None` for none.
	deluge::ui::shell::ButtonId accept_button = deluge::ui::shell::ButtonId::None;

	/// @brief What BACK does before the menu closes, or null for nothing.
	BackFn on_back = nullptr;

	/// @brief The menu holds a mode of the song view: the song view takes the main grid, the first sidebar column and
	///        both scroll encoders (`Scene::passes_scroll_to_root`, `GridPadClaim::AuditionOnly`), and the audition
	///        column is the menu's.
	bool session_beneath = false;

	/// @brief `getGreyoutColsAndRows`: the base class's every column and no rows unless a descriptor says otherwise.
	deluge::ui::widgets::grid::GreyoutMask greyout{.cols = 0xFFFFFFFFu, .rows = 0};
	/// @brief The option's own menu, or null for none: accepting it opens that descriptor inside the window on the
	///        same context, and BACK there returns to this one where it was (legacy opened the second menu over the
	///        first, which its BACK closed back onto).
	SubmenuFn submenu = nullptr;
	/// @brief The scene the option opens over the menu, which stays beneath it, or null for none. The rename scene is
	///        pointed at the menu's context first.
	OpensSceneFn opens = nullptr;
};

/// @brief The scratch a `Descriptor::footer` hook is handed.
///
/// Legacy's own footer is `Output::name.c_str()` or the literal "No track" (`AudioInputSelector::renderOLED` in
/// `origin/main:src/deluge/gui/context_menu/audio_input_selector.cpp`), neither of which needs scratch at all; the
/// buffer is here so a later descriptor can format one without this layer allocating. 48 is `notify::Notice`'s own text
/// slot, the widest single line anything in this stack carries.
inline constexpr size_t kFooterScratch = 48;

/// @brief `sample_browser::Synth::isCurrentOptionAvailable`
///        (`origin/main:src/deluge/gui/context_menu/sample_browser/synth.cpp`): which of the synth menu's options the
///        sound and the browser's item allow.
///
/// MULTISAMPLES and BASIC need a synth that is not in ring-mod; a folder offers MULTISAMPLES alone.
/// @param ctx       The sound the browser loads into: its synth mode is read through `ctx.ports.sound`.
/// @param is_folder Whether the browser's selected item is a folder.
/// @param out       Receives the available options' indexes into the descriptor's `options`, in order.
/// @return How many were written.
size_t sample_browser_synth_options(const menu::MenuContext& ctx, bool is_folder, std::span<uint8_t> out);

/// @brief The table. Indexed by `DescriptorId`; `DescriptorId::Count` or past it returns entry 0.
/// @param id Which context menu.
/// @return Its heading, options and accept action.
const Descriptor& descriptor(DescriptorId id);

/// @brief The most options one descriptor may carry.
///
/// Seventeen, the scale list's option count (the sixteen preset scales and the user scale) -- the widest context menu
/// there is -- so `present_window`'s word storage (`WindowText`) never truncates a descriptor. Nothing here allocates,
/// so the ceiling has to be a number.
inline constexpr size_t kMaxOptions = 17;

/// @brief `ContextMenu::selectEncoderAction` (`origin/main:src/deluge/gui/context_menu/context_menu.cpp`), as a pure
/// function.
///
/// Split out of the scene so the window rule can be exercised at any option count -- every shipped
/// descriptor has exactly one option and therefore never scrolls.
///
/// Legacy's rule, verbatim, and it is **not** `list_window_start`'s: the cursor is left where it
/// lands and `scrollPos` only follows once the cursor has already left it, so walking down a long
/// list keeps the cursor on the *bottom* of the two visible rows rather than the top. An offset
/// that would leave the list is refused outright (the cursor does not clamp to the end).
///
/// @note The `do { ... } while (!isCurrentOptionAvailable())` loop runs exactly once here, because
///       an unavailable option is expressed by not being in the list at all (see
///       `Descriptor::options`).
///
/// @param s      The current cursor/scroll pair.
/// @param offset Signed detents, as `selectEncoderAction`'s parameter.
/// @param count  How many options there are.
/// @return The new pair, or @p s unchanged when the turn would leave the list.
[[nodiscard]] constexpr Selection step(Selection s, int32_t offset, std::size_t count) noexcept {
	// The `do/while (!isCurrentOptionAvailable())` loop collapses to one pass, because unavailable options are not in
	// the list at all (see `Descriptor::options`).
	const int32_t old_option = s.option;
	const int32_t next = old_option + offset;
	if (count == 0 || next < 0 || static_cast<std::size_t>(next) >= count) {
		// A turn off either end changes nothing at all, not even the scroll, and does not clamp to the last option.
		return s;
	}
	const bool was_on_scroll_pos = s.option == s.scroll;
	Selection out{.option = static_cast<uint8_t>(next), .scroll = s.scroll};
	if (next < out.scroll) {
		out.scroll = static_cast<uint8_t>(next);
	}
	else if (offset >= 0 && !was_on_scroll_pos) {
		// The cursor had already left the top row, so the window follows it downwards and the cursor stays on the
		// bottom of the two rows: not `ui::widgets::oled::list`'s centre-the-cursor rule, which is why the window is
		// `option_window`.
		out.scroll = static_cast<uint8_t>(old_option);
	}
	return out;
}

/// @brief The `SceneKind` this scene is registered under: `FirstApp + 2` (`registry.h`).
inline constexpr deluge::ui::shell::SceneKind kContextMenuSceneKind =
    static_cast<deluge::ui::shell::SceneKind>(static_cast<uint8_t>(deluge::ui::shell::SceneKind::FirstApp) + 2);

/// @brief The centred option window. One instance for the whole application (`registry.h`'s
///        `scene_registry()`).
class ContextMenuScene final : public deluge::ui::shell::Scene {
public:
	/// @brief Point the scene at what @p ctx resolved.
	///
	/// The entry point for whoever opens the menu, split from `on_enter` for the reason
	/// `RenameScene::open` and `MenuScene::open` are: a `SceneId` carries one `uint16_t`, and a
	/// context is not one.
	/// @param ctx What the accept hook acts on.
	void open(const menu::MenuContext& ctx);

	deluge::ui::shell::SceneKind kind() const override { return kContextMenuSceneKind; }
	void render_oled(deluge::ui::shell::SurfaceRole role, deluge::ui::widgets::oled::OledFrame& frame) override;
	void leds(deluge::ui::widgets::core::LedFrame& frame) override;
	/// @brief The select turn, the select press and BACK are the render's, except a press the descriptor refuses
	///        right now (an audition held under a sample-browser menu, a load it started still running), which
	///        `handle` swallows.
	bool owns(const deluge::ui::shell::UiEvent& event) const override;
	deluge::ui::shell::Result handle(const deluge::ui::shell::UiEvent& event,
	                                 const deluge::ui::shell::UiContext& ctx) override;
	/// @brief The select press accepts and BACK closes, as the view claimed them this tick.
	deluge::ui::shell::Result after_render() override;
	bool on_enter(const deluge::ui::shell::SceneId& id) override;
	void on_exit() override;
	std::optional<uint32_t> next_timer() const override;

	/// @brief True: the window is drawn over whatever grid is beneath, which keeps painting.
	bool is_grid_overlay() const override { return true; }
	/// @brief False: `ContextMenu` paints no pads at all, so the view underneath is what shows.
	bool occludes_grid() const override { return false; }
	/// @brief True: `ContextMenu`'s constructor sets `oledShowsUIUnderneath = true`
	///        (`origin/main:src/deluge/gui/context_menu/context_menu.h`), and `renderOLED` then clears only its own
	///        window.
	bool oled_transparent(deluge::ui::shell::SurfaceRole) const override { return true; }
	/// @brief The window's box: legacy's `renderOLED` leaves everything outside it to the UI underneath.
	std::optional<deluge::ui::gfx::oled::Rect> oled_footprint(deluge::ui::shell::SurfaceRole role,
	                                                          deluge::ui::gfx::oled::Size panel) const override;
	/// @brief `getGreyoutColsAndRows`: the rows `grey_rows` named, else the descriptor's.
	[[nodiscard]] deluge::ui::widgets::grid::GreyoutMask greyout_mask() const override {
		if (grey_rows_) {
			return {.cols = 0, .rows = *grey_rows_};
		}
		return descriptor(id_).greyout;
	}
	/// @brief Grey the rows @p rows and no column while the menu is up: `AudioInputSelector::getGreyoutColsAndRows`,
	///        the rows of the view underneath that do not show the track (`getGreyedOutRowsNotRepresentingOutput`).
	///        Set after `open`; cleared by the next `open` and when the scene exits.
	void grey_rows(uint32_t rows) { grey_rows_ = rows; }
	/// @brief True for a descriptor with a `pad` hook: the sample browser's menus hand a pad press to the browser's
	///        keyboard beneath (`Kit::padAction`/`Synth::padAction` -> `SampleBrowser`), which reads it as it draws.
	bool passes_pads_beneath() const override {
		return descriptor(id_).pad != nullptr && !descriptor(id_).session_beneath;
	}
	/// @brief `Kit::padAction` / `Synth::padAction` hand pads to the browser beneath, whose audition column is the clip
	///        view's; every other menu takes every pad.
	deluge::ui::shell::GridPadClaim grid_pad_claim() const override {
		if (descriptor(id_).session_beneath) {
			return deluge::ui::shell::GridPadClaim::AuditionOnly;
		}
		return descriptor(id_).pad != nullptr ? deluge::ui::shell::GridPadClaim::AllButAudition
		                                      : deluge::ui::shell::GridPadClaim::All;
	}
	/// @brief True for a menu that holds a song view mode: the song view scrolls under it.
	bool passes_scroll_to_root() const noexcept override { return descriptor(id_).session_beneath; }
	/// @brief `ContextMenu::focusRegained`: the BACK blink restarts when the menu is the input top again.
	void on_resume() override { blink_restart_ = true; }

	/// @brief Which descriptor the last `on_enter` selected.
	DescriptorId descriptor_id() const { return id_; }
	/// @brief The cursor and scroll window (`currentOption` / `scrollPos`), over the available options.
	Selection selection() const { return sel_; }
	/// @brief The available options, as indexes into the descriptor's `options`, in order.
	std::span<const uint8_t> available() const { return {available_.data(), available_count_}; }
	/// @brief `currentOption`: the selected option's index into the descriptor's `options`.
	uint8_t selected_option() const { return sel_.option < available_count_ ? available_[sel_.option] : 0; }

private:
	/// @brief `ContextMenu::close()`, as an `Action`.
	static deluge::ui::shell::Result close();
	/// @brief Re-read the available options, keeping the cursor on the list.
	void refresh_available();
	/// @brief `buttonAction`'s `probablyAcceptCurrentOption` arm.
	deluge::ui::shell::Result accept_current_option();
	/// @brief Whether the descriptor refuses the select press, BACK and pads right now.
	[[nodiscard]] bool presses_refused() const;

	/// @brief Open @p id in the window on the current context, its initial option chosen as `on_enter` chooses it.
	/// @return Whether it has an option to show.
	bool switch_to(DescriptorId id);

	menu::MenuContext ctx_{};
	DescriptorId id_ = DescriptorId::ResetAll;
	std::optional<uint32_t> grey_rows_; ///< the rows its opener named (`grey_rows`), or none for the descriptor's
	Selection sel_{};
	/// The menu a submenu returns to on BACK, and where its cursor was.
	std::optional<std::pair<DescriptorId, Selection>> parent_;
	std::array<uint8_t, kMaxOptions> available_{};
	uint8_t available_count_ = 0;

	/// The presses the view claimed this tick, for `after_render`.
	deluge::ui::views::oled::ContextMenuInput input_{};
	/// Side-scroller state for the focused row (`OLED::setupSideScroller`).
	deluge::ui::widgets::core::ScrollText scroll_{};
	/// Side-scroller state for the footer (`AudioInputSelector`'s scroller 1).
	deluge::ui::widgets::core::ScrollText footer_scroll_{};
	/// The clock the render pass last saw, so `next_timer()` can answer without one of its own --
	/// the same idiom `RenameScene::last_render_ms_` uses.
	uint32_t last_render_ms_ = 0;
	/// Whether the next `leds()` restarts the shared normal blink: `focusRegained`'s `blinkLed(BACK)` as the menu
	/// opens.
	bool blink_restart_ = true;
};

/// @brief The application's one context menu.
///
/// A function-local static, for the reason `menu_scene()` and `rename_scene()` are: it must
/// outlive every `Shell` that borrows it and must not participate in static-initialisation order
/// across translation units.
/// @return The singleton.
ContextMenuScene& context_menu_scene();

} // namespace deluge::ui::scenes::context_menu
