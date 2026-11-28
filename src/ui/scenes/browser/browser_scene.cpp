/*
 * Copyright © 2026 Synthstrom Audible Limited
 *
 * This file is part of The Synthstrom Audible Deluge Firmware.
 *
 * The Synthstrom Audible Deluge Firmware is free software: you can redistribute it and/or modify it under the
 * terms of the GNU General Public License as published by the Free Software Foundation,
 * either version 3 of the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY;
 * without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along with this program.
 * If not, see <https://www.gnu.org/licenses/>.
 */

/// @file
/// @brief The `Descriptor` table and the scene. See `browser_scene.h`.

#include "ui/scenes/browser/browser_scene.h"

#include "base/error.h"
#include "base/notify/notice_queue.h"
#include "instruments/classic/words.h"
#include "ui/widgets/core/blink.h"
#include "ui/widgets/core/metrics.h"
#include "ui/widgets/grid/favourites.h"

#include "ui/gfx/oled/icons.h"

#include "gui/l10n/strings.h"

#include "instruments/classic/state_access.h"
#include "project/device_settings.h"
#include "project/setting_group.h"
#include "project/song.h"
#include "ui/gfx/grid/pad_grid.h"
#include "ui/scenes/bind/device_reader.h"
#include "ui/scenes/context_menu/context_menu_scene.h"
#include "ui/scenes/recorder/recorder_scene.h"
#include "ui/scenes/services/waveform_paint.h"
#include "ui/scenes/slicing/slicer_scene.h"
#include "ui/views/grid/waveform.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <optional>
#include <string>

namespace deluge::ui::scenes::browser {

/// @brief The pad grid's main columns and rows.
constexpr int32_t kMainCols = deluge::ui::gfx::grid::kDelugeGrid.main_cols;
constexpr int32_t kRows = deluge::ui::gfx::grid::kDelugeGrid.rows;

using deluge::l10n::String;
using deluge::ui::shell::Action;
using deluge::ui::shell::ButtonId;
using deluge::ui::shell::Result;
using deluge::ui::shell::SceneId;
using deluge::ui::shell::SurfaceRole;
using deluge::ui::shell::UiContext;
using deluge::ui::shell::UiEvent;
using deluge::ui::widgets::core::kFlashTime;

namespace {

constexpr uint16_t sid(String s) {
	return static_cast<uint16_t>(s);
}

// ---------------------------------------------------------------------------------------------
// Small local helpers. `util/` is outside this layer's include allowance
// (`scripts/layers.toml`'s `scenes-includes-outside`), so the handful of things the legacy
// browser borrows from it are spelled out here rather than included -- the same call
// `rename_scene.cpp` and `listing.cpp` both already made.

/// @brief `charCaseEqual` (`util/functions.cpp`): equal ignoring ASCII letter case.
bool char_case_equal(char a, char b) {
	const char la = (a >= 'A' && a <= 'Z') ? static_cast<char>(a + 32) : a;
	const char lb = (b >= 'A' && b <= 'Z') ? static_cast<char>(b + 32) : b;
	return la == lb;
}

/// @brief `memcasecmp` == 0 over the first @p n characters (`util/functions.cpp`).
/// @param a First string.
/// @param b Second string.
/// @param n How many characters to compare.
/// @return True when @p a is at least @p n long and matches @p b's first @p n, ignoring case.
bool case_prefix_equal(std::string_view a, std::string_view b, size_t n) {
	if (a.size() < n || b.size() < n) {
		return false;
	}
	for (size_t i = 0; i < n; i++) {
		if (!char_case_equal(a[i], b[i])) {
			return false;
		}
	}
	return true;
}

/// @brief `deluge::string::caselessEquals` (`util/string.h`), re-spelled locally as `listing.cpp`
///        already does for the same reason.
bool caseless_equals(std::string_view a, std::string_view b) {
	return a.size() == b.size() && case_prefix_equal(a, b, a.size());
}

// ---------------------------------------------------------------------------------------------
// The three descriptors. Each block is one legacy `Browser` subclass, virtual for virtual.

// --- Sample: `SampleBrowser` (`origin/main:src/deluge/gui/ui/browser/sample_browser.cpp`) ---

/// @brief The file `SoundEditor::getCurrentAudioFileHolder` (`origin/main:src/deluge/gui/ui/sound_editor.cpp`) holds,
///        as the record names it: an audio clip's own, or the selected range's.
/// @param ctx What the browser was opened over.
/// @return The path (empty for a holder with no file), or nullopt when neither arm resolves.
std::optional<std::string> sample_path(const menu::MenuContext& ctx) {
	if (ctx.model == nullptr) {
		return std::nullopt;
	}
	if (ctx.is_audio_clip) {
		if (!ctx.addresses.clip) {
			return std::nullopt;
		}
		const auto& clips = ctx.model->audio_clip_structure.by_id;
		const auto found = clips.find(ctx.addresses.clip->clip_id);
		return found != clips.end() ? std::optional{found->second.file_path} : std::nullopt;
	}
	if (ctx.ports.sound == nullptr || !ctx.addresses.slot || ctx.range_index < 0 || ctx.source_index < 0
	    || static_cast<std::size_t>(ctx.source_index) >= instruments::classic::kSourceCount) {
		return std::nullopt;
	}
	const deluge::instruments::classic::SoundState* state = ctx.ports.sound->sound_state(*ctx.addresses.slot);
	if (state == nullptr) {
		return std::nullopt;
	}
	const std::vector<synth::SourceRange> ranges = deluge::instruments::classic::source_ranges(
	    *state, static_cast<deluge::instruments::classic::SourceId>(ctx.source_index));
	return static_cast<size_t>(ctx.range_index) < ranges.size()
	           ? std::optional{ranges[static_cast<size_t>(ctx.range_index)].file_path}
	           : std::nullopt;
}

bool sample_can(const menu::MenuContext& ctx) {
	// `SampleBrowser::opened` has no refusal of its own: it walks straight into
	// `soundEditor.getCurrentAudioFileHolder()->filePath` (in `SampleBrowser::opened`). Declining to
	// open is the survivable spelling of that dereference, exactly as `rename::Target::can` is for
	// `RenameDrumUI`'s `FREEZE_WITH_ERROR`.
	return sample_path(ctx).has_value();
}

void sample_start_at(const menu::MenuContext& ctx, std::string& dir, std::string& name) {
	// `SampleBrowser::opened` (`origin/main:src/deluge/gui/ui/browser/sample_browser.cpp`): take the holder's path; one
	// that is blank or outside SAMPLES/ gives way to the file last previewed or loaded
	// (`deluge::model::lastFilePathLoaded`, which the host answers), and only when that is blank too to the default
	// folder. Then dissect it into a directory and the filename to select.
	const std::optional<std::string> held = sample_path(ctx);
	std::string last;
	std::string_view path = held ? std::string_view{*held} : std::string_view{};
	if (path.empty() || !case_prefix_equal(path, "SAMPLES/", 8)) {
		last = ctx.ports.card != nullptr ? ctx.ports.card->last_sample_path() : std::string{};
		path = last;
		if (path.empty()) {
			return; // dir stays empty -> `Descriptor::default_dir`
		}
	}
	const size_t slash = path.rfind('/');
	if (slash == std::string_view::npos) {
		name = path;
	}
	else {
		name = path.substr(slash + 1);
		dir = path.substr(0, slash);
	}
}

/// The way a listing came into its folder, as `arrivedInNewFolder`'s direction: into a folder 1, up one -1, else 0.
uint16_t sample_folder_refusal(std::string_view dir, std::string_view name) {
	// "Don't allow user to go into TEMP clips folder" (`SampleBrowser::enterKeyPress` in
	// `origin/main:src/deluge/gui/ui/browser/sample_browser.cpp`).
	if (caseless_equals(name, "TEMP") && caseless_equals(dir, "SAMPLES/CLIPS")) {
		return sid(String::STRING_FOR_TEMP_FOLDER_CANT_BE_BROWSED);
	}
	return 0;
}

AcceptOutcome sample_accept(const menu::MenuContext& ctx, std::string_view path, Error& error) {
	(void)ctx;
	(void)path;
	(void)error;
	// See `Descriptor::accept`: `SampleBrowser::enterKeyPress`'s file arm is `claimCurrentFile()`, which names
	// `soundEditor`, `AudioEngine`, `slicer`, `PadLEDs` and `instrumentClipView` and loads with the browser up under
	// the working animation. The scene hands the path to its host and waits; the host runs the claim against the
	// legacy object, and the claim's completion answers `deferred_load_done`.
	return AcceptOutcome::DeferAndWait;
}

// --- MIDI device definition: `LoadMidiDeviceDefinitionUI`
//     (`gui/ui/load/load_midi_device_definition_ui.cpp`) ---

/// @brief `MIDI_DEVICES_DEFINITION_DEFAULT_FOLDER` (`load_midi_device_definition_ui.cpp`).
constexpr std::string_view kMidiDeviceDir = "MIDI_DEVICES/DEFINITION";

/// @brief The MIDI track's remembered device definition file, as its record holds it, or nullopt off a MIDI track.
std::optional<std::string> midi_device_file(const menu::MenuContext& ctx) {
	if (ctx.addresses.instrument != deluge::plugin::SettingContext::Instrument::MIDI || !ctx.addresses.track
	    || ctx.model == nullptr) {
		return std::nullopt;
	}
	const std::optional<deluge::serialization::Value> file = deluge::project::read_setting(
	    *ctx.model, {.group = deluge::project::SettingGroupId::INSTRUMENT_DEVICE, .owner = *ctx.addresses.track},
	    "deviceDefinitionFileName");
	return file ? file->str() : std::string{};
}

bool midi_device_can(const menu::MenuContext& ctx) {
	// `LoadMidiDeviceDefinitionUI::opened` (`gui/ui/load/load_midi_device_definition_ui.cpp`) refuses unless the
	// current output is a MIDI one. Its other conjunct, `getRootUI()->toClipMinder()`, is a UI read this layer may not
	// make (`scenes-no-root-ui`); the menu tree only reaches this item from a clip minder anyway, since
	// `midi_device_linked` hangs off the MIDI/CV root, so the surviving test is the one that discriminates.
	return midi_device_file(ctx).has_value();
}

void midi_device_start_at(const menu::MenuContext& ctx, std::string& dir, std::string& name) {
	// `LoadMidiDeviceDefinitionUI::setupForLoadingMidiDeviceDefinition`: with no remembered file, open on the
	// default folder; otherwise split the remembered path and select that file, extension included.
	const std::optional<std::string> file = midi_device_file(ctx);
	if (!file || file->empty()) {
		return; // dir stays empty -> `Descriptor::default_dir`
	}
	const std::string_view path = *file;
	const size_t slash = path.rfind('/');
	if (slash == std::string_view::npos) {
		return;
	}
	dir = path.substr(0, slash);
	name = path.substr(slash + 1);
	// Legacy appends ".XML" unconditionally (`LoadMidiDeviceDefinitionUI::setupForLoadingMidiDeviceDefinition` in
	// `load_midi_device_definition_ui.cpp`) to a name that already carries it, so the search never matches and the
	// browser opens on the folder's first entry. Kept as legacy has it.
	name += ".XML";
}

AcceptOutcome midi_device_accept(const menu::MenuContext& ctx, std::string_view path, Error& error) {
	(void)path;
	// `LoadMidiDeviceDefinitionUI::enterKeyPress`'s file arm requests the definition's load from the
	// instrument load (`gui/ui/load/instrument_load.h`), which this layer may not name, and the browser
	// stays open, refusing input, until `definitionLoaded` closes it: the menu it returns to then draws
	// the definition linked. The scene hands the path to its host, which requests the load, and the
	// load's completion answers `deferred_load_done`.
	if (!midi_device_file(ctx)) {
		error = Error::FILE_NOT_FOUND;
		return AcceptOutcome::Stay;
	}
	return AcceptOutcome::DeferAndWait;
}

// --- DX7 `.syx` banks: `DxSyxBrowser` (`origin/main:src/deluge/gui/ui/browser/dx_browser.cpp`) ---

bool dx_syx_can(const menu::MenuContext& ctx) {
	// `DxSyxBrowser::opened` refuses nothing of its own: only "DX7 source" lists the row that opens it. A bank loads
	// into the sound the menu edits, so there has to be one.
	return ctx.addresses.slot.has_value();
}

void dx_syx_start_at(const menu::MenuContext& /*ctx*/, std::string& dir, std::string& name) {
	// `DxSyxBrowser::opened`: always `DX7`, on its first entry (`fileIndexSelected = 0`; no remembered name).
	dir = "DX7";
	name.clear();
}

AcceptOutcome dx_syx_accept(const menu::MenuContext& /*ctx*/, std::string_view /*path*/, Error& /*error*/) {
	// `DxSyxBrowser::enterKeyPress`'s file arm reads the bank through `loadDxCartridgeFile`, a `gui/` function this
	// layer may not name, and closes only once the read has parsed: the host reads it and answers `deferred_load_done`.
	return AcceptOutcome::DeferAndWait;
}

const std::array<Descriptor, static_cast<size_t>(BrowserId::Count)> kDescriptors{{
    // `SampleBrowser::SampleBrowser` plus `SampleBrowser::opened`
    // (`origin/main:src/deluge/gui/ui/browser/sample_browser.cpp`): the wave icon, "Audio files", the audio extensions,
    // note names interpreted, and folders allowed to share a name with a file.
    {
        .title = "Audio files",
        .kinds = bind::FileKinds::AUDIO,
        .default_dir = "SAMPLES",
        .file_icon = &ui::gfx::oled::icons::browserWave,
        .file_icon_pt2 = nullptr,
        .interpret_note_names = true,
        .allow_folders_sharing_name_with_file = true,
        .can = sample_can,
        .start_at = sample_start_at,
        .folder_refusal = sample_folder_refusal,
        .accept = sample_accept,
    },
    // `LoadMidiDeviceDefinitionUI::setupForLoadingMidiDeviceDefinition`: the MIDI plug
    // (two pieces), "Load midi device", and the base class's XML extensions
    // (`Browser::opened`, `gui/ui/browser/browser.cpp`) with note names off and folder/file name sharing
    // disallowed.
    {
        .title = "Load midi device",
        .kinds = bind::FileKinds::XML,
        .default_dir = kMidiDeviceDir,
        .file_icon = &ui::gfx::oled::icons::browserMidi,
        .file_icon_pt2 = &ui::gfx::oled::icons::browserMidiEdge,
        .interpret_note_names = false,
        .allow_folders_sharing_name_with_file = false,
        .can = midi_device_can,
        .start_at = midi_device_start_at,
        .folder_refusal = nullptr,
        .accept = midi_device_accept,
    },
    // `DxSyxBrowser::DxSyxBrowser` and `opened`: the wave icon, "DX7 syx files", `.syx` only, note names off, and
    // folders allowed to share a name with a file.
    {
        .title = "DX7 syx files",
        .kinds = bind::FileKinds::SYX,
        .default_dir = "DX7",
        .file_icon = &ui::gfx::oled::icons::browserWave,
        .file_icon_pt2 = nullptr,
        .interpret_note_names = false,
        .allow_folders_sharing_name_with_file = true,
        .can = dx_syx_can,
        .start_at = dx_syx_start_at,
        .folder_refusal = nullptr,
        .accept = dx_syx_accept,
    },
}};

/// @brief The path of the entry @p name in the folder @p dir, which is empty at the card's root.
std::string join_path(std::string_view dir, std::string_view name) {
	std::string path{dir};
	if (!path.empty()) {
		path += '/';
	}
	path += name;
	return path;
}

/// @brief One `Result` carrying a full repaint.
Result repaint_all() {
	Result r;
	r.handled = true;
	(void)r.actions.push_back(Action{.kind = Action::Kind::RepaintAll});
	return r;
}

} // namespace

const Descriptor& descriptor(BrowserId id) {
	const size_t i = static_cast<size_t>(id);
	return kDescriptors[i < kDescriptors.size() ? i : 0];
}

// ---------------------------------------------------------------------------------------------

namespace {
/// @brief `null_browser_host()`'s type: every request is dropped, and nothing ever answers.
class NullBrowserHost final : public BrowserHost {
public:
	void perform(const BrowserChoice& /*choice*/) override {}
	void preview(const PreviewRequest& /*request*/) override {}
};
} // namespace

BrowserHost& null_browser_host() {
	static NullBrowserHost host;
	return host;
}

void BrowserScene::open(const menu::MenuContext& ctx) {
	ctx_ = ctx;
	browse_.set_catalogue(ctx_.ports.catalogue);
}

bool BrowserScene::on_enter(const SceneId& id) {
	load_blink_pending_ = false;
	const bool from_creator = std::exchange(drum_creator_next_, false);
	last_enter_refused_ = true; // until the enter has succeeded
	if (id.arg >= static_cast<uint16_t>(BrowserId::Count)) {
		return false;
	}
	id_ = static_cast<BrowserId>(id.arg);
	holding_ = false;
	backspace_due_ms_.reset();
	backspace_pad_down_ = false;
	keyboard_led_touched_ = false;
	load_led_touched_ = false;
	hold_deadline_ms_.reset();
	long_press_done_.reset();
	awaiting_load_ = false;
	awaiting_deferred_ = false;
	deferred_done_.reset();
	slice_out_ = false;
	slice_ready_.reset();
	slice_from_shift_ = false;
	if (!descriptor(id_).can(ctx_)) {
		return false;
	}
	if (id_ == BrowserId::Sample) {
		// `SampleBrowser::opened`: a held audition ends as the browser opens.
		if (ctx_.ports.view_actions != nullptr) {
			ctx_.ports.view_actions->end_audition(bind::AuditionEnd::ClipViewWhenAuditioning);
		}
		// `SampleBrowser::opened`: undo history ends at the browser.
		if (ctx_.ports.device_actions != nullptr) {
			ctx_.ports.device_actions->delete_all_logs();
		}
	}

	browse_.begin(
	    FileBrowse::Config{.kinds = descriptor(id_).kinds,
	                       .allow_folders_sharing_name_with_file = descriptor(id_).allow_folders_sharing_name_with_file,
	                       .interpret_note_names = descriptor(id_).interpret_note_names});
	kb_ = deluge::ui::widgets::grid::TextKeyboardState{};
	resp_ = {};
	reveal_press_.reset();
	// `SampleBrowser::opened`: no keyboard and no preview yet, so the root view shows and the BROWSE pad blinks. The
	// MIDI device definition browser shows its keyboard for good (`qwertyAlwaysVisible`).
	pads_ = id_ == BrowserId::Sample ? BrowserPads::Root : BrowserPads::Keyboard;
	keyboard_visible_ = id_ != BrowserId::Sample;
	keys_drawn_ = keyboard_visible_;
	keyboard_always_visible_ = id_ != BrowserId::Sample;
	showing_preview_ = false;
	auto_load_ = false;
	xenc_held_ = false;
	preview_path_.clear();
	preview_direction_ = 0;
	row_scroll_ = deluge::ui::widgets::core::ScrollText{};
	pad_scroll_.reset();
	waveform_scroll_ = 0;
	nav_identity_ = 0;
	pads_changed_ = false;
	// The file selector opens the browser inside `beginScreen`, whose `updatePadLights` arms the item's own blink after
	// `openUI` returns: over the browser's, and after the open's first preview. The drum creator has no `beginScreen`.
	browse_blink_ =
	    id_ != BrowserId::Sample ? BrowseBlink::Off : (from_creator ? BrowseBlink::Browser : BrowseBlink::Menu);
	blink_anchor_ms_.reset();
	blink_fired_step_ = UINT32_MAX;
	first_preview_ = true;
	spare_blink_from_preview_ = false;
	// `keyboardChars[util::to_underlying(FlashStorage::keyboardLayout)]` (`QwertyUI`'s `keyboardChars`): the text
	// keyboard's DEVICE row, whose choices are `KeyboardLayoutKind`'s values (`widgets/grid/keyboard.h`).
	layout_ = bind::read_device<deluge::ui::widgets::grid::KeyboardLayoutKind>(
	    ctx_.ports.device, project::device_path::kTextKeyboardLayout);
	cursor_blink_ = deluge::ui::widgets::core::Blink{};

	favourite_resp_ = {};
	bank_resp_ = {};
	favourite_flash_anchor_ms_.reset();
	back_blink_restart_ = true;
	if (id_ == BrowserId::Sample) {
		favourites().set_category("SAMPLES"); // `SampleBrowser::opened`
	}

	// `LoadUI::focusRegained`, the last step of a definition browser's successful `opened`.
	load_blink_pending_ = id_ == BrowserId::MidiDeviceDefinition;
	request_open();
	last_enter_refused_ = false;
	return true;
}

void BrowserScene::on_exit() {
	// `Browser::close()` empties the catalogue. Collect first: an uncollected
	// result still holds the catalogue's claim, and leaving it held would refuse every later
	// listing -- this layer's or a legacy browser's -- for the life of the process.
	//
	// A listing that is still *in flight* cannot be collected and is deliberately not waited for:
	// the seam has no cancel. Nothing the user can do reaches here in that state -- `handle()`
	// swallows button and encoder events while `seam_busy()`, and the keyboard's pad events are
	// gated by `after_render`'s own early returns -- so the only way in is an external `Pop` or
	// `Remove`. (This scene deliberately does not raise the shell's input lock: that lock *drops*
	// events where legacy's SD-busy gate defers them, and it cannot be released from `on_exit`
	// anyway. See the warning on `Action` in `ui/shell/scene.h`.) The seam then lands, sits `Ready`,
	// and the next `on_enter`'s
	// `request_open` is refused as `ResultPending` until `after_render` drains it -- a visible jam
	// rather than a corrupted vector, which is the trade `listing.h` documents.
	browse_.end();
	// `SampleBrowser::exitAction` and `exitAndNeverDeleteDrum` stop the preview; nothing is left to preview.
	if (id_ == BrowserId::Sample) {
		preview_outstanding_ = true;
		preview_path_.clear();
		preview_direction_ = 0;
		favourites().close(); // `Browser::close`
		host().preview(PreviewRequest{.id = id_});
	}
	xenc_held_ = false;
	pad_scroll_.reset();
	waveform_scroll_ = 0;
	// A load still out is the host's to cancel (`DxSyxBrowser::close`): it sees no browser waiting.
	awaiting_deferred_ = false;
	deferred_done_.reset();
	if (ctx_.ports.catalogue != nullptr) {
		ctx_.ports.catalogue->clear();
	}
	// Fix the same hazard `RenameScene::on_exit` records: `open()` is the only writer of `ctx_`, and
	// this scene is a singleton that outlives every visit, so a re-entry that forgot its `open()`
	// must not validate `can()` against the previous song's pointers. A zeroed context fails every
	// descriptor's `can`, and `on_enter` refuses.
	ctx_ = menu::MenuContext{};
	grid_pass_ = false;
	browse_blink_ = BrowseBlink::Off;
}

std::string_view BrowserScene::current_dir() const {
	return browse_.current_dir();
}

std::optional<bind::CatalogueEntry> BrowserScene::entry_at(int32_t index) const {
	return browse_.entry_at(index);
}

int32_t BrowserScene::entry_count() const {
	return browse_.entry_count();
}

bind::SearchHit BrowserScene::search(std::string_view name) {
	return browse_.search(name);
}

int32_t BrowserScene::search_index(std::string_view name) {
	return static_cast<int32_t>(search(name).index);
}

bool BrowserScene::culled_before() const {
	return browse_.culled_before();
}

bool BrowserScene::culled_after() const {
	return browse_.culled_after();
}

std::optional<ScrollRequest> BrowserScene::take_scroll() {
	std::optional<ScrollRequest> out = pad_scroll_;
	pad_scroll_.reset();
	return out;
}

void BrowserScene::preview_settled(bool has_sample) {
	preview_outstanding_ = false;
	if (id_ != BrowserId::Sample) {
		return;
	}
	const int8_t direction = preview_direction_;
	const bool spare_blink = std::exchange(spare_blink_from_preview_, false);
	const BrowserPads before = pads_;
	if (has_sample) {
		// `SampleBrowser::previewIfPossible`'s (`origin/main:src/deluge/gui/ui/browser/sample_browser.cpp`)
		// `unsetTimer(SHORTCUT_BLINK)`, except for the open's own first preview.
		if (!spare_blink) {
			browse_blink_ = BrowseBlink::Off;
		}
		// `previewIfPossible`: a move scrolls the waveform in unless the keyboard is always up; otherwise the keys are
		// drawn if they should be and are not, or the waveform if the keyboard is hidden.
		showing_preview_ = true;
		nav_identity_ = 0; // `previewIfPossible` reopens the navigator: every landed preview opens zoomed out
		if (direction != 0 && !keyboard_always_visible_) {
			pads_ = BrowserPads::Waveform;
			pad_scroll_.reset();
			waveform_scroll_ = direction;
		}
		else {
			if ((keyboard_visible_ && !keys_drawn_) || keyboard_always_visible_) {
				pads_ = BrowserPads::Keyboard;
			}
			else if (!keyboard_visible_) {
				pads_ = BrowserPads::Waveform;
			}
			keys_drawn_ = keyboard_visible_;
		}
	}
	else if ((showing_preview_ || (keys_drawn_ && !keyboard_visible_)) && !keyboard_always_visible_) {
		// The no-preview arm of `SampleBrowser::previewIfPossible`
		// (`origin/main:src/deluge/gui/ui/browser/sample_browser.cpp`): a move scrolls the root view in; otherwise it
		// shows unless the keyboard still claims the pads. Its BROWSE pad blinks again (`possiblySetUpBlinking`).
		showing_preview_ = false;
		keys_drawn_ = keyboard_visible_;
		if (direction != 0 || !keyboard_visible_) {
			pads_ = BrowserPads::Root;
		}
		if (direction != 0) {
			waveform_scroll_ = 0;
			pad_scroll_ = ScrollRequest{.direction = direction, .to_root = true};
		}
		// `possiblySetUpBlinking`: the browser's own blink, unless the keyboard is up.
		if (!keyboard_visible_) {
			browse_blink_ = BrowseBlink::Browser;
			blink_anchor_ms_.reset();
		}
	}
	if (pads_ != before) {
		pads_changed_ = true;
	}
	// The auto-load of `SampleBrowser::previewIfPossible` (`origin/main:src/deluge/gui/ui/browser/sample_browser.cpp`):
	// a landed file is claimed as Select would claim it, keeping the browser open. A claim the user asked for is
	// already in flight then, and the claim drops an auto-load behind it.
	if (auto_load_ && !ctx_.is_audio_clip && !preview_path_.empty()) {
		host().perform(
		    BrowserChoice{.id = id_, .path = preview_path_, .op = BrowserChoice::Op::Enter, .keep_open = true});
	}
}

void BrowserScene::file_preview(int8_t direction) {
	if (id_ != BrowserId::Sample) {
		return;
	}
	spare_blink_from_preview_ = std::exchange(first_preview_, false) && browse_blink_ == BrowseBlink::Menu;
	// `SampleBrowser::previewIfPossible` (`origin/main:src/deluge/gui/ui/browser/sample_browser.cpp`): a folder or no
	// selection previews nothing, and stops what was previewing.
	PreviewRequest request{.id = id_, .direction = direction};
	const std::optional<bind::CatalogueEntry> item = browse_.selected();
	if (item.has_value() && !item->folder) {
		const std::string_view dir = current_dir();
		request.path = join_path(dir, item->name);
	}
	preview_path_ = request.path;
	preview_direction_ = direction;
	preview_outstanding_ = true;
	host().preview(request);
}

void BrowserScene::arrive_in_new_folder() {
	// `Browser::arrivedInNewFolder`: every listing of a folder hides the keyboard unless it is always up.
	if (!keyboard_always_visible_) {
		keyboard_visible_ = false;
	}
}

void BrowserScene::reveal_keyboard() {
	keyboard_visible_ = true;
	keys_drawn_ = true;
	pads_ = BrowserPads::Keyboard;
	waveform_scroll_ = 0;               // the keys replace a waveform still to scroll in
	favourite_flash_anchor_ms_.reset(); // `drawKeys` draws the favourites afresh
}

namespace {

static_assert(bind::kFavouriteSlots == deluge::ui::widgets::grid::kFavourites,
              "the favourites port's bank is the favourites row the grid draws");

/// @brief The favourites a browser opened with no favourites port shows: a bank whose read never answers.
class NoFavourites final : public bind::Favourites {
public:
	void set_category(std::string_view) override {}
	void close() override {}
	[[nodiscard]] bind::FavouritesBank bank_state() const override { return bind::FavouritesBank::Unavailable; }
	[[nodiscard]] std::array<std::optional<uint8_t>, deluge::ui::scenes::bind::kFavouriteSlots>
	colours() const override {
		return {};
	}
	[[nodiscard]] std::optional<uint8_t> current_favourite() const override { return std::nullopt; }
	[[nodiscard]] uint8_t current_bank() const override { return 0; }
	[[nodiscard]] bool is_empty(uint8_t) const override { return true; }
	std::string recall(uint8_t) override { return {}; }
	void set(uint8_t, std::string_view) override {}
	void unset(uint8_t) override {}
	void select_bank(uint8_t) override {}
	void change_colour(uint8_t, int32_t) override {}
};

} // namespace

bind::Favourites* BrowserScene::favourites_port() const {
	if (favourites_override_ != nullptr) {
		return favourites_override_;
	}
	if (ctx_.ports.favourites != nullptr) {
		return ctx_.ports.favourites;
	}
	static NoFavourites none;
	return &none;
}

bind::Favourites& BrowserScene::favourites() {
	return *favourites_port();
}

const bind::Favourites& BrowserScene::favourites() const {
	return *favourites_port();
}

uint32_t BrowserScene::favourite_flash_step_at(uint32_t now_ms) const {
	return (now_ms - *favourite_flash_anchor_ms_) / kFavouriteFlashMs;
}

project::FavouritesLayout BrowserScene::favourites_layout() const {
	return bind::read_device<project::FavouritesLayout>(ctx_.ports.device, project::device_path::kFavouritesLayout);
}

bool BrowserScene::foreground_recording_chosen() const {
	// `AudioEngine::foregroundRecordingSource() != AudioInputChannel::NONE`: unset counts, as legacy's unset value is
	// not NONE either.
	return ctx_.ports.audio != nullptr && ctx_.ports.audio->foreground_recording() != bind::ForegroundRecording::NONE;
}

bool BrowserScene::favourites_visible() const {
	return id_ == BrowserId::Sample && keyboard_visible_ && favourites_layout() != project::FavouritesLayout::OFF;
}

bool BrowserScene::banks_visible() const {
	return id_ == BrowserId::Sample && keyboard_visible_
	       && favourites_layout() == project::FavouritesLayout::FAVOURITES_AND_BANKS;
}

int32_t BrowserScene::favourite_row() const {
	// `QwertyUI::opened`: row 7, or 6 with the bank row beneath it.
	return favourites_layout() == project::FavouritesLayout::FAVOURITES_AND_BANKS ? kFavouriteRow - 1 : kFavouriteRow;
}

void BrowserScene::favourites_changed() {
	favourite_flash_anchor_ms_.reset();
	pads_changed_ = true;
}

Result BrowserScene::favourite_press(uint8_t position) {
	Result r;
	r.handled = true;
	const auto popup = [&r](String text) {
		(void)r.actions.push_back(Action{
		    .kind = Action::Kind::Popup, .surface = SurfaceRole::Main, .popup_string = static_cast<uint16_t>(text)});
	};
	// A bank still arriving, or one that could not be read, may be neither edited nor recalled from.
	switch (favourites().bank_state()) {
	case bind::FavouritesBank::Loading:
		return r;
	case bind::FavouritesBank::Unavailable:
		popup(String::STRING_FOR_SD_CARD_ERROR);
		return r;
	case bind::FavouritesBank::Loaded:
		break;
	}
	if (shift_) {
		const std::optional<bind::CatalogueEntry> item = browse_.selected();
		if (favourites().is_empty(position)) {
			if (item.has_value() && !item->folder) {
				const std::string_view dir = current_dir();
				favourites().set(position, join_path(dir, item->name));
				favourites_changed();
			}
		}
		else {
			favourites().unset(position);
			favourites_changed();
		}
		return r;
	}
	const std::string path = favourites().recall(position);
	favourites_changed();
	if (path.empty()) {
		popup(String::STRING_FOR_FAVOURITES_EMPTY);
		return r;
	}
	// `setFileByFullPath`: list the favourite's folder and land on it.
	arrive_in_new_folder();
	browse_.by_path(path);
	(void)r.actions.push_back(Action{.kind = Action::Kind::RepaintAll});
	return r;
}

// ---------------------------------------------------------------------------------------------
// Listings

void BrowserScene::request_open() {
	const Descriptor& d = descriptor(id_);
	std::string dir;
	std::string name;
	d.start_at(ctx_, dir, name);
	if (dir.empty()) {
		dir = d.default_dir;
	}
	browse_.open(std::move(dir), std::move(name), std::string{d.default_dir});
}

Result BrowserScene::answer(const Browsed& b) {
	switch (b.event) {
	case BrowseEvent::ListFailed:
		return close();
	case BrowseEvent::Arrived:
		// `folderContentsReady(direction)`, which previews the entry the listing landed on.
		file_preview(b.direction);
		break;
	case BrowseEvent::Moved:
		moved(b.direction);
		break;
	case BrowseEvent::Predicted:
		// "If we're now on a different file than before, preview it" (`Browser::continuePrediction`).
		file_preview(0);
		break;
	case BrowseEvent::None:
	case BrowseEvent::Repaint:
		break;
	}
	return repaint_all();
}

void BrowserScene::moved(int8_t direction) {
	// `finishSelectEncoderAction` hides the keyboard unless it is always up, before `currentFileChanged` (given only
	// the move's sign) reads it: so the pads scroll out at once, while the next preview loads, only from a waveform.
	if (!keyboard_always_visible_) {
		keyboard_visible_ = false;
	}
	if (direction != 0 && showing_preview_ && !keyboard_always_visible_) {
		browse_blink_ = BrowseBlink::Off; // `currentFileChanged`'s `unsetTimer`
		waveform_scroll_ = 0;
		pad_scroll_ = ScrollRequest{.direction = direction, .into_nothing = true};
	}
	file_preview(direction);
}

// ---------------------------------------------------------------------------------------------
// Selection and text

void BrowserScene::arm_backspace_hold() {
	backspace_due_ms_ = last_render_ms_ + deluge::ui::widgets::grid::kBackspaceRepeatDelayMs;
}

// ---------------------------------------------------------------------------------------------
// Navigation

Result BrowserScene::enter_key_press(bool shift) {
	const Descriptor& d = descriptor(id_);
	const std::optional<bind::CatalogueEntry> item = browse_.selected();
	if (!item) {
		// `SampleBrowser::enterKeyPress` announces
		// `Error::FILE_NOT_FOUND`; `LoadMidiDeviceDefinitionUI::enterKeyPress` returns silently. The
		// louder of the two is kept for both -- a select press that does nothing at all is the shape
		// of bug this stack has been bitten by twice.
		base::notify::notice_error_code(static_cast<int16_t>(Error::FILE_NOT_FOUND));
		Result r;
		r.handled = true;
		return r;
	}

	if (item->folder) {
		const uint16_t refusal = d.folder_refusal != nullptr ? d.folder_refusal(current_dir(), item->name) : 0;
		if (refusal != 0) {
			Result r;
			r.handled = true;
			(void)r.actions.push_back(
			    Action{.kind = Action::Kind::Popup, .surface = SurfaceRole::Main, .popup_string = refusal});
			return r;
		}
		// `Browser::goIntoFolderImpl` clears the entered text before it lists.
		arrive_in_new_folder();
		browse_.into_folder(item->name);
		return repaint_all();
	}

	// Shift+Select on a file in a kit's sample browser opens the slicer instead of claiming
	// (`SampleBrowser::enterKeyPress`, `origin/main:src/deluge/gui/ui/browser/sample_browser.cpp`); on anything else
	// shift changes nothing.
	if (shift && id_ == BrowserId::Sample && ctx_.is_kit) {
		Result r;
		r.handled = true;
		if (!fresh_kit()) {
			(void)r.actions.push_back(Action{
			    .kind = Action::Kind::Popup,
			    .surface = SurfaceRole::Main,
			    .popup_string = static_cast<uint16_t>(String::STRING_FOR_CAN_ONLY_USE_SLICER_FOR_BRAND_NEW_KIT)});
			return r;
		}
		request_operation(BrowserChoice::Op::Slice);
		slice_from_shift_ = true;
		return r;
	}

	// `getCurrentFilePath()` (`SampleBrowser`, `LoadMidiDeviceDefinitionUI`):
	// the directory, a separator, and the entry's own filename with its extension.
	std::string path{current_dir()};
	if (!path.empty()) {
		path += "/";
	}
	path += item->name;

	Error error = Error::NONE;
	switch (d.accept(ctx_, path, error)) {
	case AcceptOutcome::Close:
		return close();
	case AcceptOutcome::Stay: {
		base::notify::notice_error_code(static_cast<int16_t>(error));
		Result r;
		r.handled = true;
		return r;
	}
	case AcceptOutcome::DeferAndWait: {
		// One load at a time: each legacy browser's load refuses a second Enter until it ends.
		if (!awaiting_deferred_) {
			awaiting_deferred_ = true;
			host().perform(BrowserChoice{id_, std::move(path)});
		}
		Result r;
		r.handled = true;
		return r;
	}
	}
	return close();
}

Result BrowserScene::back() {
	// `Browser::backButtonAction` -> `goUpOneDirectoryLevel`: the "already at the top" case is answered synchronously
	// and exits the browser; anything else dispatches the listing.
	const std::string_view dir = current_dir();
	// `LoadMidiDeviceDefinitionUI::buttonAction`: BACK in the definitions' default folder closes the browser rather
	// than climbing out of it.
	if (id_ == BrowserId::MidiDeviceDefinition && dir == kMidiDeviceDir) {
		return close();
	}
	if (!browse_.up_level()) {
		return close();
	}
	arrive_in_new_folder();
	return repaint_all();
}

Result BrowserScene::close() {
	// `Remove` naming this scene's own kind, not `Pop`: a notice overlay -- and this scene raises
	// one on every listing -- can legitimately be pushed above it between the tick that decided to
	// close and the router applying it, and `Pop` would take that down too (`ui/shell/scene.h`'s note
	// on `Action::Kind::Pop`).
	// A folder menu over this browser goes with it: in `main` the closing browser takes the UIs above it.
	Result r;
	r.handled = true;
	(void)r.actions.push_back(Action{.kind = Action::Kind::Remove, .pop_to = context_menu::kContextMenuSceneKind});
	(void)r.actions.push_back(Action{.kind = Action::Kind::Remove, .pop_to = kBrowserSceneKind});
	return r;
}

// ---------------------------------------------------------------------------------------------
// Rendering

void BrowserScene::render_oled(SurfaceRole role, deluge::ui::widgets::oled::OledFrame& f) {
	(void)role;
	const uint32_t now = f.now_ms();
	last_render_ms_ = now;

	// `setupBlink(..., true)` inverts on the spot and then flips every `kFlashTime`; one half-period
	// of back-dating is how `values.cpp` spells "lit immediately".
	if (!cursor_blink_.armed()) {
		cursor_blink_.period_ms = static_cast<uint16_t>(kFlashTime);
		cursor_blink_.restart_lit(now);
	}
	deluge::ui::widgets::oled::TextEditState& edit = browse_.edit();
	edit.cursor_lit = deluge::ui::widgets::core::blink_lit(cursor_blink_, now);
	if (edit.cursor == static_cast<int16_t>(browse_.entered_text().size())) {
		// `text_edit` takes no clock and owns no state, so the panel's own repaint gate has to be
		// armed here or the bar would be computed correctly and never repainted -- exactly
		// `RenameScene::render_oled`'s reason.
		f.gate().request_repaint_after(deluge::ui::widgets::core::blink_next_flip_in(cursor_blink_, now), now);
	}
	// ...and this is the arm that keeps the *listing* alive: see `kListingPollMs`. Without it a
	// quiet tick never redraws, `after_render` never runs, and the landed result is never collected.
	if (browse_.awaiting_listing()) {
		f.gate().request_repaint_after(kListingPollMs, now);
	}

	// Legacy's `display->getNumBrowserAndMenuLines()`, as `Style::menu_rows`: see `present_list`.
	browse_.set_visible_rows(
	    std::min(f.style.menu_rows < 1 ? 1 : f.style.menu_rows, static_cast<int32_t>(kMaxBrowserRows)));

	std::array<deluge::ui::views::oled::BrowserRow, kMaxBrowserRows> rows{};
	const deluge::ui::views::oled::BrowserList list = present_list(f.style, f.bounds().w, rows);
	for (const deluge::ui::views::oled::BrowserRow& row : list.rows) {
		if (row.selected && !row.scrolls) {
			row_scroll_ = deluge::ui::widgets::core::ScrollText{};
		}
	}
	deluge::ui::views::oled::browser_list(f, list, edit, row_scroll_);
}

void BrowserScene::render_grid(deluge::ui::widgets::grid::GridFrame& f) {
	grid_pass_ = true;
	last_render_ms_ = f.now_ms();
	// Read off the pads whatever they show: the hold outlasts a waveform landing over the keys.
	backspace_pad_down_ =
	    deluge::ui::widgets::grid::text_keyboard_backspace_held(f, deluge::ui::widgets::grid::kTextKeyboardHomeRow);
	if (pads_ != BrowserPads::Keyboard || !keyboard_visible_) {
		// `SampleBrowser::padAction`'s main-pad arm with the keyboard hidden, or with keys on the pads that are not
		// `qwertyVisible`, acted on by `after_render`.
		reveal_press_ = f.first_press_in(deluge::ui::gfx::grid::Rect{0, 0, kMainCols, kRows});
	}
	switch (pads_) {
	case BrowserPads::Root:
		break;
	case BrowserPads::Waveform:
		render_waveform(f);
		break;
	case BrowserPads::Keyboard:
		// The sidebar is deliberately untouched -- legacy clears the *main* pads only.
		resp_ = deluge::ui::views::grid::keyboard(f, present_keys(), kb_);
		if (id_ == BrowserId::DxSyx) {
			return;
		}
		if (const std::optional<deluge::ui::views::grid::FavouritePads> rows = present_favourites(f.now_ms())) {
			const deluge::ui::views::grid::FavouriteResponses pressed = deluge::ui::views::grid::favourites(f, *rows);
			favourite_resp_ = pressed.favourite;
			if (rows->banks.has_value()) {
				bank_resp_ = pressed.bank;
			}
			if (!favourites_visible()) {
				favourite_flash_anchor_ms_.reset();
			}
			else {
				const uint32_t now = f.now_ms();
				if (!favourite_flash_anchor_ms_.has_value()) {
					favourite_flash_anchor_ms_ = now;
				}
				const uint32_t step = favourite_flash_step_at(now);
				favourite_flash_step_ = step;
				f.grid_gate().request_repaint_after(*favourite_flash_anchor_ms_ + (step + 1) * kFavouriteFlashMs - now,
				                                    now);
			}
		}
		break;
	}
	// `blinkShortcut` flashes the pad over whatever the main pads show: the timer is the sound editor's, not the pads'.
	if (browse_blink_ != BrowseBlink::Off) {
		const uint32_t now = f.now_ms();
		if (!blink_anchor_ms_.has_value()) {
			blink_anchor_ms_ = now;
			blink_fired_step_ = UINT32_MAX;
		}
		const deluge::ui::views::grid::BlinkPads pads = present_browse_blink(now);
		deluge::ui::views::grid::blink(f, pads);
		blink_fired_step_ = pads.step;
		f.grid_gate().request_repaint_after(deluge::ui::widgets::grid::ms_to_next_step(*blink_anchor_ms_, now), now);
	}
}

void BrowserScene::render_waveform(deluge::ui::widgets::grid::GridFrame& f) {
	// `SampleBrowser::previewIfPossible`'s (`origin/main:src/deluge/gui/ui/browser/sample_browser.cpp`)
	// `waveformRenderer.renderFullScreen` of the preview drum's sample, opened zoomed out on each new sample as
	// `waveformBasicNavigator.opened()` does.
	const bind::WaveformAddress preview{.kind = bind::WaveformAddress::Kind::PREVIEW};
	const bind::Waveforms* const waveforms = ctx_.ports.waveforms;
	const std::optional<bind::WaveformInfo> info =
	    waveforms != nullptr ? waveforms->info(preview) : std::optional<bind::WaveformInfo>{};
	const int32_t main_cols = std::min<int32_t>(f.bounds().w, kMainCols);
	const int32_t rows = std::min<int32_t>(f.bounds().h, kRows);
	if (!info) {
		// The preview stopped and gave its sample up (Shift+SAVE frees the file): `main`'s pads keep the waveform they
		// were last sent, so these keep the last one painted. A redraw still waiting on that sample's clusters is
		// dropped with it.
		retry_.restart();
		deluge::ui::views::grid::pads(f, waveform_shown_);
		return;
	}
	const uint32_t now = f.now_ms();
	bool first = false;
	if (info->identity != nav_identity_) {
		first = true;
		draw_stats_.draws++;
		nav_identity_ = info->identity;
		view_ = views::waveform::WaveformView::open(info->length_samples, std::nullopt);
		retry_.restart();
	}
	const std::optional<services::WaveformFrame> wf = services::read_waveform(*waveforms, preview, view_.window());
	f.region(
	    deluge::ui::gfx::grid::Rect{0, 0, main_cols, f.bounds().h}, [&](deluge::ui::widgets::grid::GridFrame& main) {
		    if (wf) {
			    deluge::ui::views::grid::waveform(main, present_waveform(*wf, main_cols),
			                                      deluge::ui::widgets::grid::kWaveformBarBrightnessMono, std::nullopt);
		    }
	    });
	for (int32_t y = 0; y < rows; y++) {
		for (int32_t x = 0; x < main_cols; x++) {
			waveform_shown_.pads[y][x] = f.peek(x, y);
		}
	}
	if (!wf) {
		return;
	}
	// A render the card has not caught up with yet is drawn again as its clusters land, until it is whole or
	// `services::kPeakRetryGiveUpMs` pass with no column newly answered and the pending columns' index no fuller.
	// A frame at a new view (a scroll or a zoom) is a draw of that view, not a redraw of the last.
	const bool was_retrying = retry_.retrying(view_.window());
	if (!first && was_retrying) {
		draw_stats_.redraws++;
	}
	switch (retry_.after(wf->read, view_.window(), now)) {
	case services::PeakRetry::Next::DONE:
		if (first || was_retrying) {
			draw_stats_.complete++;
		}
		break;
	case services::PeakRetry::Next::ASK_AGAIN:
		f.grid_gate().request_repaint_after(services::kPeakRetryPollMs, now);
		break;
	case services::PeakRetry::Next::GIVE_UP:
		draw_stats_.give_ups++;
		break;
	case services::PeakRetry::Next::WAIT:
		break;
	}
}

void BrowserScene::leds(deluge::ui::widgets::core::LedFrame& f) {
	// `QwertyUI::opened`'s `blinkLed(IndicatorLED::BACK)`, restarted as the browser opens.
	if (back_blink_restart_) {
		back_blink_restart_ = false;
		f.restart(deluge::ui::widgets::core::BlinkRate::Normal);
	}
	(void)f.set(static_cast<deluge::ui::widgets::core::LedId>(ButtonId::Back),
	            deluge::ui::widgets::core::LedState::shared(deluge::ui::widgets::core::BlinkRate::Normal));
	// `LoadUI::focusRegained`'s `blinkLed(IndicatorLED::LOAD)`, on BACK's phase. The sample browser is not a `LoadUI`.
	if (id_ == BrowserId::MidiDeviceDefinition) {
		(void)f.set(static_cast<deluge::ui::widgets::core::LedId>(ButtonId::Load),
		            deluge::ui::widgets::core::LedState::shared(deluge::ui::widgets::core::BlinkRate::Normal));
	}
	if (id_ != BrowserId::Sample) {
		return;
	}
	// `SampleBrowser::opened`'s LEDs: SYNTH for a synth, KIT while editing a kit, the three view LEDs off.
	const auto state = [](bool on) {
		return deluge::ui::widgets::core::LedState{
		    on ? deluge::ui::widgets::core::LedState::Kind::On : deluge::ui::widgets::core::LedState::Kind::Off, 0, 0};
	};
	(void)f.set(static_cast<deluge::ui::widgets::core::LedId>(ButtonId::Synth),
	            state(!ctx_.is_kit && !ctx_.is_audio_clip));
	(void)f.set(static_cast<deluge::ui::widgets::core::LedId>(ButtonId::Kit), state(ctx_.is_kit));
	(void)f.set(static_cast<deluge::ui::widgets::core::LedId>(ButtonId::CrossScreen), state(false));
	(void)f.set(static_cast<deluge::ui::widgets::core::LedId>(ButtonId::Session), state(false));
	(void)f.set(static_cast<deluge::ui::widgets::core::LedId>(ButtonId::Scale), state(false));
	// `SampleBrowser::buttonAction`'s two toggles light their buttons; before a press `opened` has set neither.
	if (keyboard_led_touched_) {
		(void)f.set(static_cast<deluge::ui::widgets::core::LedId>(ButtonId::Keyboard), state(keyboard_always_visible_));
	}
	if (load_led_touched_) {
		(void)f.set(static_cast<deluge::ui::widgets::core::LedId>(ButtonId::Load), state(auto_load_));
	}
}

// ---------------------------------------------------------------------------------------------
// The tick

Result BrowserScene::after_render() {
	// Read and cleared up front, so every early return below drops this tick's keystroke rather
	// than acting on it a tick later against a catalogue that has since been replaced. That is
	// legacy's own answer too: `padAction` opens with `if (listingInProgress_) return
	// ActionResult::DEALT_WITH;` (`gui/ui/browser/browser.cpp`), which swallows the press outright.
	const deluge::ui::widgets::core::Response resp = resp_;
	resp_ = {};
	const bool grid_pass = grid_pass_;
	grid_pass_ = false;

	Result r;

	// A waveform to scroll in is on the shell's grid now: hand the scroll to the host. One the pads left before it was
	// drawn is dropped.
	if (waveform_scroll_ != 0 && pads_ != BrowserPads::Waveform) {
		waveform_scroll_ = 0;
	}
	if (waveform_scroll_ != 0 && grid_pass && pads_ == BrowserPads::Waveform) {
		pad_scroll_ = ScrollRequest{.direction = waveform_scroll_};
		waveform_scroll_ = 0;
	}

	// The host settled a preview between ticks (`preview_settled`): the pads change with no input to repaint them.
	if (pads_changed_) {
		pads_changed_ = false;
		r.handled = true;
		(void)r.actions.push_back(Action{.kind = Action::Kind::RepaintAll});
	}

	// 1. **No input lock, deliberately -- see `handle()`.** Filing `Action::Kind::LockInput` while
	//    `in_flight()` would be a whole-device failure waiting for an external `Pop`: `on_exit()`
	//    returns `void`, so the release could never be filed from the one path that needs it. The
	//    scene swallows input in `handle()` instead, which is all the lock would buy here.

	// 1b. A folder menu's load ended (`long_press_done`): close what `main` closes.
	if (long_press_done_.has_value()) {
		const bool success = *long_press_done_;
		long_press_done_.reset();
		r.handled = true;
		(void)r.actions.push_back(Action{.kind = Action::Kind::Remove, .pop_to = context_menu::kContextMenuSceneKind});
		if (success) {
			(void)r.actions.push_back(Action{.kind = Action::Kind::Remove, .pop_to = kBrowserSceneKind});
		}
		(void)r.actions.push_back(Action{.kind = Action::Kind::RepaintAll});
		return r;
	}

	// 1b'. A `DeferAndWait` accept's load ended: a success closes this browser and a folder menu over it, as `close()`
	//      does; a failure leaves both up.
	if (deferred_done_.has_value()) {
		const bool success = *deferred_done_;
		deferred_done_.reset();
		r.handled = true;
		if (success) {
			(void)r.actions.push_back(
			    Action{.kind = Action::Kind::Remove, .pop_to = context_menu::kContextMenuSceneKind});
			(void)r.actions.push_back(Action{.kind = Action::Kind::Remove, .pop_to = kBrowserSceneKind});
		}
		(void)r.actions.push_back(Action{.kind = Action::Kind::RepaintAll});
		return r;
	}

	// 1c. A slice the host opened: the slicer goes on top, over the menu on the SLICE door, with main's popup on the
	//     Shift+Select door (`SampleBrowser::enterKeyPress`'s `displayPopup("SLICER")`).
	if (slice_ready_.has_value()) {
		const bool opened = *slice_ready_;
		slice_ready_.reset();
		r.handled = true;
		if (opened) {
			if (std::exchange(slice_from_shift_, false)) {
				base::notify::notice_text("SLICER");
			}
			(void)r.actions.push_back(Action{.kind = Action::Kind::Push, .id = SceneId{slicing::kSlicerSceneKind, 0}});
		}
		slice_from_shift_ = false;
		return r;
	}

	// 2. Collect a landed listing. **Every tick** -- `listing.h`'s `@warning`: a seam left in
	//    `Ready` refuses every later request, and the natural home for the poll is here.
	if (browse_.has_result()) {
		const Result applied = answer(browse_.collect());
		r.handled = true;
		for (const Action& a : applied.actions) {
			(void)r.actions.push_back(a);
		}
		return r;
	}

	// 3. Retry a request the seam refused. `Busy` can clear at any tick (a legacy browser or
	//    another seam finishing), and `Dropped` clears as soon as the owner's queue drains.
	if (browse_.retry_due()) {
		if (browse_.collect().event == BrowseEvent::Repaint) {
			r.handled = true;
			(void)r.actions.push_back(Action{.kind = Action::Kind::RepaintAll});
		}
		return r;
	}

	// 4. Nothing may touch the catalogue while a listing is running over it.
	if (browse_.listing_in_flight()) {
		return r;
	}

	// 5. The long press, answered once at its deadline. While a sample load runs the hold stays and nothing answers it,
	//    so its release still enters (`SampleBrowser::timerCallback`'s gate,
	//    `origin/main:src/deluge/gui/ui/browser/sample_browser.cpp`).
	if (hold_deadline_ms_.has_value() && static_cast<int32_t>(last_render_ms_ - *hold_deadline_ms_) >= 0) {
		hold_deadline_ms_.reset();
		if (ctx_.ports.card == nullptr || !ctx_.ports.card->sample_load_in_flight()) {
			holding_ = false;
			return long_press();
		}
	}

	// 5b. A held backspace repeats: `QwertyUI::timerCallback` deletes once and re-arms 80 ms from the callback. The
	//     hold lasts until the pad lifts, whatever the pads are showing meanwhile.
	if (backspace_due_ms_.has_value() && grid_pass) {
		if (!backspace_pad_down_) {
			backspace_due_ms_.reset();
		}
		else if (static_cast<int32_t>(last_render_ms_ - *backspace_due_ms_) >= 0) {
			(void)answer(browse_.backspace());
			backspace_due_ms_ = last_render_ms_ + deluge::ui::widgets::grid::kBackspaceRepeatMs;
			r.handled = true;
			(void)r.actions.push_back(Action{.kind = Action::Kind::RepaintAll});
		}
	}

	// 6. A key typed while Select is held is dropped: `QwertyUI::padAction` types only with no UI mode set. So is one
	//    typed while a sample load runs (`SampleBrowser::padAction`'s gate).
	if (mode_up() || load_running()) {
		return r;
	}

	bool changed = false;

	// A main pad with the keyboard hidden reveals it, the cursor at the start, and types only below the favourites
	// row, so a blind press on a favourite does nothing else. With the keyboard visible but not on the pads (a waveform
	// scrolled in over it) the press types blind, as `Browser::padAction` does.
	const std::optional<deluge::ui::widgets::core::PadEvent> reveal = reveal_press_;
	reveal_press_.reset();
	const deluge::ui::widgets::core::Response favourite = favourite_resp_;
	const deluge::ui::widgets::core::Response bank = bank_resp_;
	favourite_resp_ = {};
	bank_resp_ = {};
	if (grid_pass && favourite.index >= 0 && favourites_visible()) {
		const Result pressed = favourite_press(static_cast<uint8_t>(favourite.index));
		r.handled = true;
		for (const Action& a : pressed.actions) {
			(void)r.actions.push_back(a);
		}
		return r;
	}
	if (grid_pass && bank.index >= 0 && banks_visible()) {
		// `Browser::padAction`'s bank-row arm.
		favourites().select_bank(static_cast<uint8_t>(bank.index));
		favourites_changed();
		r.handled = true;
		return r;
	}
	if (grid_pass && reveal.has_value() && keyboard_visible_ && favourites_visible() && reveal->y == favourite_row()) {
		// The keys are not on the pads but the keyboard is visible: the favourites row still answers.
		const Result pressed = favourite_press(static_cast<uint8_t>(reveal->x));
		r.handled = true;
		for (const Action& a : pressed.actions) {
			(void)r.actions.push_back(a);
		}
		return r;
	}
	if (grid_pass && reveal.has_value()) {
		if (!keyboard_visible_) {
			reveal_keyboard();
			browse_blink_ = BrowseBlink::Off; // `padAction`'s reveal unsets the timer
			browse_.edit().cursor = 0;
		}
		const char c = reveal->y < favourite_row()
		                   ? deluge::ui::widgets::grid::text_keyboard_char_at(
		                         layout_, reveal->x, reveal->y, deluge::ui::widgets::grid::kTextKeyboardHomeRow, shift_)
		                   : 0;
		const Result typed = c != 0 ? press_key(c) : repaint_all();
		if (c == deluge::ui::widgets::grid::kTextKeyboardBackspace) {
			arm_backspace_hold();
		}
		r.handled = true;
		for (const Action& a : typed.actions) {
			(void)r.actions.push_back(a);
		}
		return r;
	}

	if (grid_pass && resp.index >= 0) {
		const char c = static_cast<char>(resp.index);
		if (c == deluge::ui::widgets::grid::kTextKeyboardEnter) {
			const Result done = press_key(c);
			r.handled = true;
			for (const Action& a : done.actions) {
				(void)r.actions.push_back(a);
			}
			return r;
		}
		(void)press_key(c);
		if (c == deluge::ui::widgets::grid::kTextKeyboardBackspace) {
			arm_backspace_hold();
		}
		changed = true;
	}

	if (changed) {
		r.handled = true;
		(void)r.actions.push_back(Action{.kind = Action::Kind::RepaintAll});
	}
	return r;
}

Result BrowserScene::press_key(char c) {
	if (c == deluge::ui::widgets::grid::kTextKeyboardEnter) {
		// `QwertyUI::padAction`'s enter arm (`qwerty_ui.cpp`) -> `enterKeyPress()`.
		return enter_key_press(shift_);
	}
	return answer(c == deluge::ui::widgets::grid::kTextKeyboardBackspace ? browse_.backspace() : browse_.type_char(c));
}

Result BrowserScene::handle(const UiEvent& event, const UiContext& ctx) {
	shift_ = ctx.shift;
	// The hold ends on its release whatever else refuses the event, so it never sticks.
	if ((event.kind == UiEvent::Kind::Button || event.kind == UiEvent::Kind::EncoderButton)
	    && event.button == ButtonId::XEnc && !event.on) {
		xenc_held_ = false;
	}

	// **What keeps button and encoder input out while a listing runs** (pad events are gated by
	// `after_render` instead -- see the class docstring), and legacy's own first line:
	// `padAction`, `mainButtonAction`, `backButtonAction` and `selectEncoderAction` each open with
	// `if (listingInProgress_) return;`. Swallowed rather than passed down: this scene is
	// `SceneStack::input_top()` (`input_transparent()` is false), so nothing beneath it would see
	// the event either, and the listing is about to redraw everything underneath the press.
	//
	// This scene deliberately does **not** take `Action::Kind::LockInput` -- see the warning on
	// `Action` (`ui/shell/scene.h`). Three reasons, in order of severity: a scene cannot release that
	// lock from `on_exit()` (which returns `void`), so an external `Pop` mid-listing would deafen
	// the whole device; the lock *drops* events rather than deferring them, which is the
	// stem-export/song-load bracket rather than legacy's `waitingForSDRoutineToEnd` (that one is
	// `InputLowering::set_sd_busy`, which has no `Action` at all); and it buys this scene nothing
	// the line below does not already buy, because every event routes here first.
	if (seam_busy()) {
		Result r;
		r.handled = true;
		return r;
	}

	if ((event.kind == UiEvent::Kind::Button || event.kind == UiEvent::Kind::EncoderButton) && load_running()) {
		// A refused release leaves the hold standing, as `main`'s UI mode does: the next release enters.
		Result r;
		r.handled = true;
		return r;
	}

	switch (event.kind) {
	case UiEvent::Kind::Button:
	case UiEvent::Kind::EncoderButton:
		if (id_ == BrowserId::Sample) {
			if (std::optional<Result> taken = sample_button(event.button, event.on)) {
				return *taken;
			}
		}
		if (id_ == BrowserId::DxSyx && event.button == ButtonId::Save && shift_) {
			// `Browser::buttonAction`'s Shift+SAVE, which every browser but the sample browser takes unchanged: a
			// file offers to be deleted, a folder is refused.
			Result r;
			r.handled = true;
			const std::optional<bind::CatalogueEntry> item = browse_.selected();
			if (!event.on || mode_up() || !item) {
				return r;
			}
			if (item->folder) {
				(void)r.actions.push_back(Action{
				    .kind = Action::Kind::Popup,
				    .surface = SurfaceRole::Main,
				    .popup_string = static_cast<uint16_t>(String::STRING_FOR_FOLDERS_CANNOT_BE_DELETED_ON_THE_DELUGE)});
				return r;
			}
			context_menu::context_menu_scene().open(ctx_);
			(void)r.actions.push_back(
			    Action{.kind = Action::Kind::Push,
			           .id = SceneId{context_menu::kContextMenuSceneKind,
			                         static_cast<uint16_t>(context_menu::DescriptorId::DeleteFile)}});
			return r;
		}
		if (event.button == ButtonId::Back) {
			// `Browser::buttonAction`'s BACK arm (`gui/ui/browser/browser.cpp`): a press, with no UI mode up (a Select
			// hold or a held X_ENC is one). Claimed either way.
			if (event.on && !mode_up()) {
				return back();
			}
			Result r;
			r.handled = true;
			return r;
		}
		if (event.button == ButtonId::SelectEnc) {
			// `Browser::mainButtonAction` (`gui/ui/browser/browser.cpp`): the press, with no UI mode up, starts a hold
			// and the release of that hold enters. The sample browser answers a hold that lasts `kLongPressMs`
			// (`after_render`); a release after that answer, or one with no press before it, does nothing.
			Result r;
			r.handled = true;
			if (event.on) {
				if (!mode_up()) {
					holding_ = true;
					if (id_ == BrowserId::Sample) {
						hold_deadline_ms_ = ctx.now_ms + kLongPressMs;
					}
				}
				return r;
			}
			if (!holding_) {
				return r;
			}
			holding_ = false;
			hold_deadline_ms_.reset();
			return enter_key_press(ctx.shift);
		}
		break;

	case UiEvent::Kind::Pad:
		// A main pad with the keyboard hidden was read by `render_grid` (`reveal_press_`), beneath a context menu too.
		if (id_ == BrowserId::Sample && event.x < kMainCols && (pads_ != BrowserPads::Keyboard || !keyboard_visible_)) {
			Result r;
			r.handled = true;
			return r;
		}
		// `SampleBrowser::padAction`'s mute-column arm: a press with no UI mode stops the preview and exits.
		if (id_ == BrowserId::Sample && event.x == kMainCols) {
			if (event.velocity != 0 && !mode_up()) {
				return close();
			}
			Result r;
			r.handled = true;
			return r;
		}
		// `Browser::padAction` -> `QwertyUI::padAction`: a main pad belongs to the keyboard or the favourites and bank
		// rows, which `render_grid` read as it painted them, so anything arriving here does nothing.
		break;

	case UiEvent::Kind::Encoder:
		if (event.encoder == deluge::ui::widgets::core::EncoderRole::Select && (mode_up() || load_running())) {
			// `Browser::selectEncoderAction` turns only with no UI mode set: a hold is one, and so is the loading mode
			// an explicit sample load or a folder import holds while it runs.
			Result r;
			r.handled = true;
			return r;
		}
		if (event.encoder == deluge::ui::widgets::core::EncoderRole::Select) {
			// `Browser::selectEncoderAction`, applied here, before the tick's render; the
			// `RepaintAll` makes that render draw the moved selection.
			(void)answer(browse_.step(event.delta));
			Result r;
			r.handled = true;
			(void)r.actions.push_back(Action{.kind = Action::Kind::RepaintAll});
			return r;
		}
		if (event.encoder == deluge::ui::widgets::core::EncoderRole::Horizontal) {
			return horizontal_turn(event.delta);
		}
		if (event.encoder == deluge::ui::widgets::core::EncoderRole::Vertical && ctx.shift && favourites_visible()) {
			// `Browser::verticalEncoderAction`: SHIFT recolours the current favourite.
			Result r;
			r.handled = true;
			if (favourites().bank_state() == bind::FavouritesBank::Unavailable) {
				(void)r.actions.push_back(
				    Action{.kind = Action::Kind::Popup,
				           .surface = SurfaceRole::Main,
				           .popup_string = static_cast<uint16_t>(String::STRING_FOR_SD_CARD_ERROR)});
			}
			else if (const std::optional<uint8_t> current = favourites().current_favourite()) {
				favourites().change_colour(*current, event.delta);
				favourites_changed();
			}
			return r;
		}
		if (event.encoder == deluge::ui::widgets::core::EncoderRole::Vertical) {
			// `SampleBrowser::verticalEncoderAction`: SHIFT's recolour is the arm above, and without SHIFT the host
			// hands the turn to the instrument clip view before it reaches here (`forwardBrowserVertical`). What is
			// left scrolls nothing else.
			Result r;
			r.handled = true;
			return r;
		}
		break;

	// The MIDI kinds (the transport in `ui/shell/scene.h`) are declined here for the reason
	// every scene declines them: claiming one means answering `learnable_at(pad)`,
	// which is the timeline scenes' work. Declining lets `Router::run_chain` carry the
	// message on to `services::MidiLearn`, which is where legacy's `view.` fallback puts it.
	case UiEvent::Kind::MidiNoteOn:
	case UiEvent::Kind::MidiCc:
	case UiEvent::Kind::MidiProgramChange:
	case UiEvent::Kind::MidiPitchBend:
	case UiEvent::Kind::AllReleased:
		break;
	}
	return Result::unhandled();
}

Result BrowserScene::horizontal_turn(int32_t delta) {
	Result r;
	r.handled = true;
	if (id_ == BrowserId::Sample && showing_preview_ && nav_identity_ != 0 && (xenc_held_ || view_.zoomed_in())) {
		// `SampleBrowser::horizontalEncoderAction`: X_ENC held zooms, and zoomed in a turn scrolls, with no other
		// mode up. Either draws the waveform over whatever the pads showed.
		const std::optional<views::waveform::WaveformView> moved =
		    holding_ || backspace_due_ms_.has_value() ? std::nullopt
		    : xenc_held_                              ? view_.zoomed(delta, {}, std::nullopt, false)
		                                              : view_.scrolled(delta, false, std::nullopt);
		if (moved) {
			view_ = *moved;
			pads_ = BrowserPads::Waveform;
			(void)r.actions.push_back(Action{.kind = Action::Kind::RepaintAll});
		}
		return r;
	}
	if (id_ == BrowserId::Sample) {
		// Otherwise the keys are drawn, and the turn walks the cursor.
		reveal_keyboard();
		browse_blink_ = BrowseBlink::Off; // `horizontalEncoderAction`'s reveal unsets the timer
		(void)r.actions.push_back(Action{.kind = Action::Kind::RepaintAll});
	}
	// `QwertyUI::horizontalEncoderAction`: walk the cursor, and at either end do nothing. Legacy's two
	// `predictExtendedText()` calls at the ends are what extend a prediction further; here the search runs on every
	// keystroke instead, so re-running it on a turn that moves nothing would only re-read the card.
	if (!browse_.cursor_turn(delta)) {
		return r;
	}
	(void)r.actions.push_back(Action{.kind = Action::Kind::Repaint, .surface = SurfaceRole::Main});
	return r;
}

std::optional<Result> BrowserScene::sample_button(ButtonId button, bool on) {
	Result r;
	r.handled = true;
	switch (button) {
	case ButtonId::XEnc:
		// A held state, entered only with no other mode up; its release is read at the top of `handle`.
		if (on && !mode_up()) {
			xenc_held_ = true;
		}
		return r;
	case ButtonId::Load:
		// Auto-load toggles on the release, and never for an audio clip, whose LOAD goes on to the base browser.
		if (ctx_.is_audio_clip) {
			return std::nullopt;
		}
		if (!on) {
			load_led_touched_ = true;
			auto_load_ = !auto_load_;
		}
		return r;
	case ButtonId::Record: {
		// The recorder replaces the browser with no UI mode up -- a held audition pad is `main`'s
		// `UI_MODE_AUDITIONING`, which legacy holds because the view beneath takes that pad -- and never for an audio
		// clip, whose RECORD goes on to the base browser and then to the global RECORD.
		if (ctx_.is_audio_clip || foreground_recording_chosen()) {
			return std::nullopt;
		}
		if (on && !mode_up()) {
			// `changeUISideways(&audioRecorder)`: the browser goes (by kind, as `close` removes it, so a notice above
			// it is not what leaves) and the recorder takes its place.
			recorder::recorder_scene().open(ctx_);
			(void)r.actions.push_back(Action{.kind = Action::Kind::Remove, .pop_to = kBrowserSceneKind});
			(void)r.actions.push_back(
			    Action{.kind = Action::Kind::Push, .id = SceneId{recorder::kRecorderSceneKind, 0}});
		}
		return r;
	}
	case ButtonId::Save: {
		// Shift+SAVE on a file offers to delete it, once the song is known not to use it; the preview stops either
		// way.
		if (!shift_) {
			return std::nullopt;
		}
		const std::optional<bind::CatalogueEntry> item = browse_.selected();
		if (!on || mode_up() || !item || item->folder) {
			return r;
		}
		const std::string_view dir = current_dir();
		const std::string path = join_path(dir, item->name);
		// With no card actions the file counts as in use: nothing frees it, so it may not be deleted.
		if (ctx_.ports.card_actions == nullptr || !ctx_.ports.card_actions->release_sample_file(path)) {
			(void)r.actions.push_back(
			    Action{.kind = Action::Kind::Popup,
			           .surface = SurfaceRole::Main,
			           .popup_string = static_cast<uint16_t>(String::STRING_FOR_AUDIO_FILE_IS_USED_IN_CURRENT_SONG)});
			return r;
		}
		context_menu::context_menu_scene().open(ctx_);
		(void)r.actions.push_back(Action{.kind = Action::Kind::Push,
		                                 .id = SceneId{context_menu::kContextMenuSceneKind,
		                                               static_cast<uint16_t>(context_menu::DescriptorId::DeleteFile)}});
		return r;
	}
	case ButtonId::Keyboard:
		if (!on) {
			return std::nullopt;
		}
		keyboard_led_touched_ = true;
		keyboard_always_visible_ = !keyboard_always_visible_;
		keyboard_visible_ = keyboard_always_visible_;
		if (keyboard_visible_) {
			reveal_keyboard();
		}
		(void)r.actions.push_back(Action{.kind = Action::Kind::RepaintAll});
		return r;
	default:
		return std::nullopt;
	}
}

void BrowserScene::request_operation(BrowserChoice::Op op, BrowserChoice::ClaimArgs claim) {
	const std::optional<bind::CatalogueEntry> item = browse_.selected();
	if (!item) {
		return;
	}
	BrowserChoice choice{.id = id_,
	                     .op = op,
	                     .claim = claim,
	                     .dir = std::string{current_dir()},
	                     .filename = std::string{item->name},
	                     .is_folder = item->folder};
	choice.path = choice.dir.empty() ? choice.filename : choice.dir + "/" + choice.filename;
	awaiting_load_ = op != BrowserChoice::Op::Enter && op != BrowserChoice::Op::DeleteFile;
	slice_out_ = op == BrowserChoice::Op::Slice;
	slice_from_shift_ = false;
	host().perform(choice);
}

void BrowserScene::slice_ready(bool opened) {
	if (!slice_out_) {
		return;
	}
	slice_out_ = false;
	slice_ready_ = opened;
	if (!opened) {
		awaiting_load_ = false; // nothing more comes for this slice
	}
}

void BrowserScene::file_deleted(std::string_view path) {
	// The catalogue is shared with the other browsers: a closed browser's selection names nothing of its own.
	if (ctx_.ports.catalogue == nullptr) {
		return;
	}
	// `Browser::currentFileDeleted`, only while the deleted file is still the one selected.
	if (!browse_.selected_file_deleted(path)) {
		return;
	}
	file_preview(0); // `currentFileChanged(0)`
	pads_changed_ = true;
}

bool BrowserScene::fresh_kit() const {
	return ctx_.source_index == 0 && ctx_.ports.sound != nullptr && ctx_.addresses.slot
	       && ctx_.ports.sound->kit_takes_whole_folder(*ctx_.addresses.slot);
}

void BrowserScene::deferred_load_done(bool success) {
	if (!awaiting_deferred_) {
		return;
	}
	awaiting_deferred_ = false;
	deferred_done_ = success;
}

void BrowserScene::long_press_done(bool success) {
	if (!awaiting_load_) {
		return;
	}
	awaiting_load_ = false;
	long_press_done_ = success;
}

bool BrowserScene::current_is_folder() const {
	const std::optional<bind::CatalogueEntry> item = browse_.selected();
	return item.has_value() && item->folder;
}

Result BrowserScene::long_press() {
	Result r;
	r.handled = true;
	if (!browse_.selected()) {
		return r;
	}
	const auto popup = [&r](String text) {
		(void)r.actions.push_back(Action{
		    .kind = Action::Kind::Popup, .surface = SurfaceRole::Main, .popup_string = static_cast<uint16_t>(text)});
		return r;
	};
	const auto menu = [&r, this](context_menu::DescriptorId id) {
		context_menu::context_menu_scene().open(ctx_);
		(void)r.actions.push_back(Action{
		    .kind = Action::Kind::Push, .id = SceneId{context_menu::kContextMenuSceneKind, static_cast<uint16_t>(id)}});
		return r;
	};
	if (ctx_.is_audio_clip) {
		return popup(String::STRING_FOR_CANT_IMPORT_WHOLE_FOLDER_INTO_AUDIO_CLIP);
	}
	if (ctx_.is_kit) {
		// `SampleBrowser::canImportWholeKit` (`origin/main:src/deluge/gui/ui/browser/sample_browser.cpp`).
		return fresh_kit() ? menu(context_menu::DescriptorId::SampleBrowserKit)
		                   : popup(String::STRING_FOR_CAN_ONLY_IMPORT_WHOLE_FOLDER_INTO_BRAND_NEW_KIT);
	}
	std::array<uint8_t, context_menu::kMaxOptions> available{};
	if (context_menu::sample_browser_synth_options(ctx_, current_is_folder(), available) == 0) {
		return r;
	}
	return menu(context_menu::DescriptorId::SampleBrowserSynth);
}

std::optional<uint32_t> BrowserScene::next_timer() const {
	std::optional<uint32_t> next;

	// The cursor bar moves without input, but only while the cursor sits at the end of the string
	// (`text_edit`: `cursor_lit` gates that arm and nothing else).
	if (cursor_blink_.armed() && browse_.edit().cursor == static_cast<int16_t>(browse_.entered_text().size())) {
		next = deluge::ui::widgets::core::blink_next_flip_in(cursor_blink_, last_render_ms_);
	}

	// The listing poll, and the reason this scene must be woken with no input at all: nothing else
	// would render it, and `after_render` is the only place a landed result can be collected or a
	// refused request retried. See `kListingPollMs`.
	if (browse_.awaiting_listing()) {
		next = next.has_value() ? std::min(*next, kListingPollMs) : kListingPollMs;
	}

	// A preview or a `DeferAndWait` load the host has not answered: the host's poll ticks its load only when the
	// guest is woken.
	if (preview_outstanding_ || awaiting_deferred_) {
		next = next.has_value() ? std::min(*next, kListingPollMs) : kListingPollMs;
	}

	// The held backspace's next repeat renders the scene.
	if (backspace_due_ms_.has_value()) {
		const int32_t left = static_cast<int32_t>(*backspace_due_ms_ - last_render_ms_);
		const uint32_t in = left > 0 ? static_cast<uint32_t>(left) : 0;
		next = next.has_value() ? std::min(*next, in) : in;
	}

	// A folder menu's load that ended, or a slice the host opened, is acted on by `after_render`, on the next render.
	if (long_press_done_.has_value() || deferred_done_.has_value() || slice_ready_.has_value() || pads_changed_) {
		return 0;
	}

	// The long press is answered by `after_render`, so its deadline must render.
	if (hold_deadline_ms_.has_value()) {
		const int32_t left = static_cast<int32_t>(*hold_deadline_ms_ - last_render_ms_);
		const uint32_t in = left > 0 ? static_cast<uint32_t>(left) : 0;
		next = next.has_value() ? std::min(*next, in) : in;
	}
	return next;
}

BrowserScene& browser_scene() {
	static BrowserScene scene;
	return scene;
}

} // namespace deluge::ui::scenes::browser
