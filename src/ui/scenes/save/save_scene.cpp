#include "ui/scenes/save/save_scene.h"

#include "base/error.h"
#include "base/notify/notice_queue.h"
#include "gui/l10n/strings.h"
#include "project/device_settings.h"
#include "ui/gfx/oled/icons.h"
#include "ui/scenes/bind/device_reader.h"
#include "ui/scenes/bind/ports/indicators.h"
#include "ui/scenes/bind/ports/lister.h"
#include "ui/scenes/bind/ports/song_save.h"
#include "ui/scenes/browser/browser_scene.h"
#include "ui/scenes/browser/core/file_browse.h"
#include "ui/scenes/browser/naming.h"
#include "ui/scenes/context_menu/context_menu_scene.h"
#include "ui/shell/profile.h"
#include "ui/shell/scene.h"
#include "ui/views/grid/keyboard.h"
#include "ui/views/oled/browser.h"
#include "ui/widgets/core/blink.h"
#include "ui/widgets/core/input.h"
#include "ui/widgets/core/led_frame.h"
#include "ui/widgets/core/metrics.h"
#include "ui/widgets/grid/frame.h"
#include "ui/widgets/grid/keyboard.h"
#include "ui/widgets/oled/frame.h"
#include "ui/widgets/oled/text_edit.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <span>
#include <string_view>
#include <utility>

namespace deluge::ui::scenes::save {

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

constexpr std::array<SaveDescriptor, std::to_underlying(SaveTarget::Count)> kDescriptors{{
    // `SaveSongUI`: its title, and `Browser`'s song icon. Songs take letter variations (`SONG185A`).
    {.title = "Save song",
     .file_icon = &gfx::oled::icons::browserSong,
     .file_icon_edge = nullptr,
     .slot_prefix = "SONG",
     .default_dir = "SONGS",
     .blink_led = ButtonId::Session,
     .view_leds_off = true,
     .collect_media = true,
     .keeps_name = false,
     .uses_preset_port = false,
     .load_is_main = false,
     .back_closes_in_default_dir = false},
    // `SaveInstrumentPresetUI::opened`, by the instrument's type: title, icon, prefix and the LED that blinks.
    {.title = "Save synth",
     .file_icon = &gfx::oled::icons::browserSynth,
     .file_icon_edge = nullptr,
     .slot_prefix = "SYNT",
     .default_dir = "SYNTHS",
     .blink_led = ButtonId::Synth,
     .view_leds_off = false,
     .collect_media = false,
     .keeps_name = true,
     .uses_preset_port = true,
     .load_is_main = false,
     .back_closes_in_default_dir = false},
    {.title = "Save kit",
     .file_icon = &gfx::oled::icons::browserKit,
     .file_icon_edge = nullptr,
     .slot_prefix = "KIT",
     .default_dir = "KITS",
     .blink_led = ButtonId::Kit,
     .view_leds_off = false,
     .collect_media = false,
     .keeps_name = true,
     .uses_preset_port = true,
     .load_is_main = false,
     .back_closes_in_default_dir = false},
    {.title = "Save midi preset",
     .file_icon = &gfx::oled::icons::browserMidi,
     .file_icon_edge = &gfx::oled::icons::browserMidiEdge,
     .slot_prefix = "MIDI",
     .default_dir = "MIDI",
     .blink_led = ButtonId::Midi,
     .view_leds_off = false,
     .collect_media = false,
     .keeps_name = true,
     .uses_preset_port = true,
     .load_is_main = false,
     .back_closes_in_default_dir = false},
    // `SaveKitRowUI::opened`: the row's sound, saved as a synth preset.
    {.title = "Save synth preset",
     .file_icon = &gfx::oled::icons::browserSynth,
     .file_icon_edge = nullptr,
     .slot_prefix = "SYNT",
     .default_dir = "SYNTHS",
     .blink_led = ButtonId::Synth,
     .view_leds_off = false,
     .collect_media = false,
     .keeps_name = true,
     .uses_preset_port = true,
     .load_is_main = false,
     .back_closes_in_default_dir = false},
    // `SavePatternUI::opened`, by the clip: the MIDI plug's first piece alone, a new `PATTERN` slot, LOAD as the main
    // button, and BACK in the pattern folder closing (`SavePatternUI::saveScreenButtonAction`).
    {.title = "Save Pattern",
     .file_icon = &gfx::oled::icons::browserMidi,
     .file_icon_edge = nullptr,
     .slot_prefix = "PATTERN",
     .default_dir = "PATTERNS/MELODIC",
     .blink_led = std::nullopt,
     .view_leds_off = false,
     .collect_media = false,
     .keeps_name = true,
     .uses_preset_port = true,
     .load_is_main = true,
     .back_closes_in_default_dir = true},
    {.title = "Save Kit Pattern",
     .file_icon = &gfx::oled::icons::browserMidi,
     .file_icon_edge = nullptr,
     .slot_prefix = "PATTERN",
     .default_dir = "PATTERNS/RHYTHMIC/KIT",
     .blink_led = std::nullopt,
     .view_leds_off = false,
     .collect_media = false,
     .keeps_name = true,
     .uses_preset_port = true,
     .load_is_main = true,
     .back_closes_in_default_dir = true},
    {.title = "Save Drum Pattern",
     .file_icon = &gfx::oled::icons::browserMidi,
     .file_icon_edge = nullptr,
     .slot_prefix = "PATTERN",
     .default_dir = "PATTERNS/RHYTHMIC/DRUM",
     .blink_led = std::nullopt,
     .view_leds_off = false,
     .collect_media = false,
     .keeps_name = true,
     .uses_preset_port = true,
     .load_is_main = true,
     .back_closes_in_default_dir = true},
    // `SaveMidiDeviceDefinitionUI::opened`: the MIDI plug in two pieces, the linked file's name, LOAD as the main
    // button, and BACK in the definitions folder closing.
    {.title = "Save midi device",
     .file_icon = &gfx::oled::icons::browserMidi,
     .file_icon_edge = &gfx::oled::icons::browserMidiEdge,
     .slot_prefix = "MidiDevice",
     .default_dir = "MIDI_DEVICES/DEFINITION",
     .blink_led = std::nullopt,
     .view_leds_off = false,
     .collect_media = false,
     .keeps_name = true,
     .uses_preset_port = true,
     .load_is_main = true,
     .back_closes_in_default_dir = true},
}};
static_assert(kDescriptors.size() == std::to_underlying(SaveTarget::Count), "one descriptor per save target");

static_assert(SaveScene::kLongPressMs == browser::kLongPressMs, "one long press for every browser");
/// @brief How often the browser is woken while a listing or a save is out.
constexpr uint32_t kPollMs = browser::kListingPollMs;

Result repaint_all() {
	Result r;
	r.handled = true;
	(void)r.actions.push_back(Action{.kind = Action::Kind::RepaintAll});
	return r;
}

Result handled() {
	Result r;
	r.handled = true;
	return r;
}

Result popup(String text) {
	Result r = handled();
	(void)r.actions.push_back(
	    Action{.kind = Action::Kind::Popup, .surface = SurfaceRole::Main, .popup_string = static_cast<uint16_t>(text)});
	return r;
}

} // namespace

const SaveDescriptor& descriptor(SaveTarget target) noexcept {
	const auto i = static_cast<size_t>(target);
	return kDescriptors[i < kDescriptors.size() ? i : 0];
}

// --- what the row saves ---------------------------------------------------------------------------

std::string_view SaveScene::target_name() const {
	return d().uses_preset_port ? ctx_.ports.preset_save->target_name() : ctx_.ports.song_save->song_name();
}

std::string_view SaveScene::target_dir() const {
	return d().uses_preset_port ? ctx_.ports.preset_save->target_dir() : ctx_.ports.song_save->song_dir();
}

std::string_view SaveScene::target_extension() const {
	return d().uses_preset_port ? ctx_.ports.preset_save->extension() : ctx_.ports.song_save->song_extension();
}

std::expected<void, bind::SaveRefusal> SaveScene::port_save(const bind::SaveRequest& request) {
	return d().uses_preset_port ? ctx_.ports.preset_save->save(request) : ctx_.ports.song_save->save(request);
}

std::optional<bind::SaveOutcome> SaveScene::port_take_outcome() {
	return d().uses_preset_port ? ctx_.ports.preset_save->take_outcome() : ctx_.ports.song_save->take_outcome();
}

void SaveScene::port_request_make_folder(std::string_view path) {
	if (d().uses_preset_port) {
		ctx_.ports.preset_save->request_make_folder(path);
	}
	else {
		ctx_.ports.song_save->request_make_folder(path);
	}
}

bool SaveScene::name_in_folder(std::string_view name) {
	const bind::FolderListing& listing = browse_.listing();
	for (std::size_t i = 0; i < listing.size(); i++) {
		if (const std::optional<bind::ListingEntry> entry = listing.at(i);
		    entry.has_value() && browser::caseless_equal(entry->name, name)) {
			return true;
		}
	}
	return false;
}

std::optional<std::expected<void, int16_t>> SaveScene::port_take_make_folder() {
	return d().uses_preset_port ? ctx_.ports.preset_save->take_make_folder() : ctx_.ports.song_save->take_make_folder();
}

// --- the name survey ------------------------------------------------------------------------------

void SaveScene::Survey::reset(std::string_view current, std::string_view slot_prefix) {
	family_.emplace(current, slot_prefix);
	current_ = current;
	slot_prefix_ = slot_prefix;
	restart();
}

void SaveScene::Survey::restart() {
	if (family_.has_value()) {
		family_->restart();
	}
	saw_current_ = false;
	highest_slot_.clear();
	highest_number_ = 0;
}

void SaveScene::Survey::observe(std::string_view file_name) {
	if (!family_.has_value()) {
		return;
	}
	family_->observe(file_name);
	const std::string_view stem = browser::stem_of(file_name);
	saw_current_ = saw_current_ || browser::caseless_equal(stem, current_);
	// `Browser::getUnusedSlot` numbers on from the last name sorting before the prefix's own; only a slot name (the
	// prefix, then digits) counts here, so a folder of other names starts again at 1 rather than at their digits.
	if (slot_prefix_.empty() || stem.size() <= slot_prefix_.size()
	    || !browser::caseless_equal(stem.substr(0, slot_prefix_.size()), slot_prefix_)) {
		return;
	}
	uint32_t number = 0;
	size_t i = slot_prefix_.size();
	for (; i < stem.size() && stem[i] >= '0' && stem[i] <= '9' && number < 100'000'000; ++i) {
		number = number * 10 + static_cast<uint32_t>(stem[i] - '0');
	}
	if (i == slot_prefix_.size()) {
		return;
	}
	if (highest_slot_.empty() || number > highest_number_) {
		highest_slot_ = stem;
		highest_number_ = number;
	}
}

// --- entering and leaving -------------------------------------------------------------------------

bool SaveScene::on_enter(const SceneId& id) {
	if (id.arg >= std::to_underlying(SaveTarget::Count) || ctx_.ports.lister == nullptr) {
		ctx_ = {};
		return false;
	}
	target_ = static_cast<SaveTarget>(id.arg);
	if ((d().uses_preset_port ? static_cast<const void*>(ctx_.ports.preset_save)
	                          : static_cast<const void*>(ctx_.ports.song_save))
	    == nullptr) {
		ctx_ = {};
		return false;
	}
	state_ = State::Browsing;
	holding_.reset();
	hold_deadline_ms_.reset();
	backspace_due_ms_.reset();
	collect_media_ = false;
	delete_menu_due_ = false;
	kb_ = {};
	resp_ = {};
	grid_pass_ = false;
	cursor_blink_ = {};
	row_scroll_ = {};
	back_blink_restart_ = true;
	layout_ = bind::read_device<deluge::ui::widgets::grid::KeyboardLayoutKind>(
	    ctx_.ports.device, project::device_path::kTextKeyboardLayout);

	// The folder of what is saved. The song lands on its own file; a preset searches for its name alone, so it lands
	// on none (`SaveInstrumentPresetUI::opened`).
	const std::string name{target_name()};
	survey_.reset(name, d().slot_prefix);
	browse_.set_lister(ctx_.ports.lister);
	browse_.begin({.kinds = bind::FileKinds::XML,
	               .keep_unmatched_text = true,
	               .observer = &survey_,
	               .slot_prefix = d().slot_prefix});
	std::string dir{target_dir()};
	if (dir.empty()) {
		dir = d().default_dir;
	}
	// `QwertyUI::drawKeys`'s `clearTickSquares`: the playhead goes from the pads with the root's animation.
	if (bind::Indicators* i = ctx_.ports.indicators) {
		i->clear_tick_squares();
	}
	opening_ = true;
	std::string select = name;
	if (!name.empty() && !d().keeps_name) {
		select += target_extension();
	}
	browse_.open(std::move(dir), std::move(select), std::string{d().default_dir});
	return true;
}

void SaveScene::on_exit() {
	browse_.end();
	if (folder_being_made_.has_value()) {
		base::notify::notice_kind(base::notify::Notice::Kind::ClearWorking);
	}
	folder_being_made_.reset();
	browse_.select_none(); // a closed browser has no selection
	// A zeroed context marks the browser closed (`is_open`), and fails a re-entry that forgot its `open()`.
	ctx_ = menu::MenuContext{};
	holding_.reset();
	hold_deadline_ms_.reset();
	backspace_due_ms_.reset();
}

// --- the listing and the offered name -------------------------------------------------------------

void SaveScene::offer_new_name() {
	const std::string name{target_name()};
	if (d().keeps_name && !name.empty()) {
		// What is saved keeps its name as the text, with no entry selected (`SaveInstrumentPresetUI::opened`).
		browse_.set_entered_text(name);
		browse_.select_none();
		return;
	}
	if (name.empty() || !survey_.saw_current()) {
		// No file of the song's name here (`pickBrandNewNameIfNoneNominated`, with the text `QwertyUI::opened`
		// cleared): the next free slot.
		browse_.set_entered_text(browser::next_slot_name(survey_.highest_slot(), d().slot_prefix));
		browse_.select_none();
		return;
	}
	// The song's own file is here: offer its next free variation, or stay on the file when none is free.
	if (const std::optional<std::string> next = browser::next_default_name(name, d().slot_prefix, survey_.family());
	    next.has_value()) {
		browse_.set_entered_text(*next);
		browse_.select_none();
	}
}

Result SaveScene::answer(const browser::Browsed& b) {
	switch (b.event) {
	case browser::BrowseEvent::ListFailed:
		return close();
	case browser::BrowseEvent::Arrived:
		if (std::exchange(opening_, false)) {
			offer_new_name();
		}
		break;
	case browser::BrowseEvent::None:
	case browser::BrowseEvent::Repaint:
	case browser::BrowseEvent::Moved:
	case browser::BrowseEvent::Predicted:
		break;
	}
	return repaint_all();
}

// --- saving ---------------------------------------------------------------------------------------

bool SaveScene::start_save(bool may_overwrite, bool collect_media) {
	const std::string_view name = browse_.entered_text();
	if (name.empty() || state_ == State::Saving) {
		return false;
	}
	const auto started = port_save({.dir = std::string{browse_.current_dir()},
	                                .name = std::string{name},
	                                .may_overwrite = may_overwrite,
	                                .collect_media = collect_media});
	if (!started.has_value()) {
		return false; // the port showed why
	}
	collect_media_ = collect_media;
	state_ = State::Saving;
	return true;
}

Result SaveScene::enter_key_press() {
	// `SaveUI::enterKeyPress`: a folder is entered; empty text does nothing; anything else is saved.
	if (const std::optional<bind::ListingEntry> item = browse_.selected(); item.has_value() && item->folder) {
		browse_.into_folder(item->name);
		return repaint_all();
	}
	(void)start_save(/*may_overwrite=*/false, /*collect_media=*/false);
	return repaint_all();
}

bool SaveScene::overwrite_confirmed() {
	return start_save(/*may_overwrite=*/true, collect_media_);
}

bool SaveScene::option_chosen(SaveOption option) {
	switch (option) {
	case SaveOption::CollectMedia:
		// The save's end closes the menu; a refused one closes it now (`ContextMenu::buttonAction`'s `getOut`).
		return !start_save(/*may_overwrite=*/false, /*collect_media=*/true);
	case SaveOption::CreateFolder: {
		// `Browser::createFolder`: make the folder of the typed name, then go into it once the card has made it. A
		// name the folder already holds is refused as `main`'s `f_mkdir` refuses it, with the card error and the
		// browser left where it is.
		if (name_in_folder(browse_.entered_text())) {
			base::notify::notice_error_code(static_cast<int16_t>(Error::SD_CARD));
			return true;
		}
		std::string path{browse_.current_dir()};
		path.append("/").append(browse_.entered_text());
		folder_being_made_ = std::string{browse_.entered_text()};
		// The busy indicator while the card makes it, as a listing raises one.
		base::notify::notice_text("Working", base::notify::Notice::Kind::Working);
		port_request_make_folder(path);
		return true;
	}
	case SaveOption::Delete:
		delete_menu_due_ = true;
		return true;
	}
	return true;
}

std::size_t SaveScene::options_now(std::span<uint8_t> out) const {
	const std::optional<bind::ListingEntry> item = browse_.selected();
	std::size_t n = 0;
	const auto add = [&](SaveOption o) {
		if (n < out.size()) {
			out[n++] = std::to_underlying(o);
		}
	};
	// `SaveSongOrInstrument::isCurrentOptionAvailable`.
	if (d().collect_media && (!item.has_value() || !item->folder)) {
		add(SaveOption::CollectMedia);
	}
	if (!browse_.entered_text().empty() && !item.has_value()) {
		add(SaveOption::CreateFolder);
	}
	if (item.has_value() && !item->folder) {
		add(SaveOption::Delete);
	}
	return n;
}

void SaveScene::delete_selected() {
	const std::optional<bind::ListingEntry> item = browse_.selected();
	if (ctx_.ports.card_actions == nullptr || !item.has_value() || item->folder) {
		return; // only a file is deleted
	}
	ctx_.ports.card_actions->remove_file(browse_.selected_path());
}

void SaveScene::file_deleted(std::string_view path) {
	if (!is_open()) {
		return;
	}
	(void)browse_.selected_file_deleted(path);
}

// --- input ----------------------------------------------------------------------------------------

Result SaveScene::push_menu(uint16_t id) {
	context_menu::context_menu_scene().open(ctx_);
	Result r = handled();
	(void)r.actions.push_back(
	    Action{.kind = Action::Kind::Push, .id = SceneId{context_menu::kContextMenuSceneKind, id}});
	return r;
}

Result SaveScene::long_press() {
	std::array<uint8_t, 3> options{};
	if (options_now(options) == 0) {
		return handled();
	}
	return push_menu(std::to_underlying(context_menu::DescriptorId::SaveOptions));
}

Result SaveScene::close() {
	Result r;
	r.handled = true;
	(void)r.actions.push_back(Action{.kind = Action::Kind::Remove, .pop_to = context_menu::kContextMenuSceneKind});
	(void)r.actions.push_back(Action{.kind = Action::Kind::Remove, .pop_to = kSaveSceneKind});
	return r;
}

Result SaveScene::handle(const UiEvent& event, const UiContext& ctx) {
	shift_ = ctx.shift;
	// A save running, or a listing out, takes no input: legacy's in-flight guard and `listingInProgress_`.
	if (state_ == State::Saving || browse_.busy()) {
		return handled();
	}
	const bool button = event.kind == UiEvent::Kind::Button || event.kind == UiEvent::Kind::EncoderButton;
	if (button) {
		switch (event.button) {
		case ButtonId::Back:
			if (!event.on || holding_.has_value() || backspace_due_ms_.has_value()) {
				return handled();
			}
			if (d().back_closes_in_default_dir && browse_.current_dir() == d().default_dir) {
				return close();
			}
			if (!browse_.up_level()) {
				return close();
			}
			return repaint_all();
		case ButtonId::Load:
			if (!d().load_is_main) {
				return Result::unhandled();
			}
			[[fallthrough]];
		case ButtonId::Save:
			if (ctx.shift && event.button == ButtonId::Save) {
				// `Browser::buttonAction`'s Shift+SAVE: a file is offered for deletion, a folder is refused.
				if (!event.on || holding_.has_value()) {
					return handled();
				}
				const std::optional<bind::ListingEntry> item = browse_.selected();
				if (!item.has_value()) {
					return handled();
				}
				if (item->folder) {
					return popup(String::STRING_FOR_FOLDERS_CANNOT_BE_DELETED_ON_THE_DELUGE);
				}
				return push_menu(std::to_underlying(context_menu::DescriptorId::DeleteFile));
			}
			[[fallthrough]];
		case ButtonId::SelectEnc:
			// `SaveUI::saveScreenButtonAction` and `Browser::mainButtonAction`: the press starts a hold, a release
			// before the long press saves, and the long press opens the options.
			if (event.on) {
				if (!holding_.has_value() && !backspace_due_ms_.has_value()) {
					holding_ = event.button;
					hold_deadline_ms_ = ctx.now_ms + SaveScene::kLongPressMs;
				}
				return handled();
			}
			if (holding_ != event.button) {
				return handled();
			}
			holding_.reset();
			hold_deadline_ms_.reset();
			return enter_key_press();
		default:
			return Result::unhandled();
		}
	}
	if (event.kind == UiEvent::Kind::Encoder) {
		if (event.encoder == deluge::ui::widgets::core::EncoderRole::Select) {
			if (holding_.has_value()) {
				return handled();
			}
			(void)answer(browse_.step(event.delta, ctx.shift));
			return repaint_all();
		}
		if (event.encoder == deluge::ui::widgets::core::EncoderRole::Horizontal) {
			Result r = handled();
			if (browse_.cursor_turn(event.delta)) {
				(void)r.actions.push_back(Action{.kind = Action::Kind::Repaint, .surface = SurfaceRole::Main});
			}
			return r;
		}
		return handled();
	}
	if (event.kind == UiEvent::Kind::Pad) {
		// The keyboard's pads are read by `render_grid`; the sidebar does nothing.
		return handled();
	}
	return Result::unhandled();
}

// --- the tick -------------------------------------------------------------------------------------

Result SaveScene::after_render() {
	// The lister moves the listing on; a folder that landed is applied below.
	browse_.advance();
	// CREATE FOLDER's folder: gone into once made; its error shown, and the browser left where it is, if not.
	if (folder_being_made_.has_value()) {
		const std::optional<std::expected<void, int16_t>> made = port_take_make_folder();
		if (!made.has_value()) {
			return {};
		}
		const std::string name = std::move(*folder_being_made_);
		folder_being_made_.reset();
		base::notify::notice_kind(base::notify::Notice::Kind::ClearWorking);
		if (!made->has_value()) {
			base::notify::notice_error_code(made->error());
			return repaint_all();
		}
		browse_.into_folder(name);
		return repaint_all();
	}
	const deluge::ui::widgets::core::Response resp = resp_;
	resp_ = {};
	const bool grid_pass = std::exchange(grid_pass_, false);

	// The running save's end: saved closes the browser and any menu over it; a taken name asks to overwrite; a failure
	// (its error shown) takes a menu down and leaves the browser up.
	if (state_ == State::Saving) {
		const std::optional<bind::SaveOutcome> out = port_take_outcome();
		if (!out.has_value()) {
			return {};
		}
		state_ = State::Browsing;
		switch (out->result) {
		case bind::SaveResult::Saved:
			return close();
		case bind::SaveResult::Exists:
			return push_menu(std::to_underlying(context_menu::DescriptorId::OverwriteFile));
		case bind::SaveResult::Failed: {
			Result r = handled();
			(void)r.actions.push_back(
			    Action{.kind = Action::Kind::Remove, .pop_to = context_menu::kContextMenuSceneKind});
			(void)r.actions.push_back(Action{.kind = Action::Kind::RepaintAll});
			return r;
		}
		}
	}

	// A listing landed, or a refused one is retried.
	if (browse_.has_result()) {
		return answer(browse_.collect());
	}
	if (browse_.waiting()) {
		return {};
	}

	if (std::exchange(delete_menu_due_, false)) {
		return push_menu(std::to_underlying(context_menu::DescriptorId::DeleteFile));
	}

	// The long press, answered once at its deadline.
	if (hold_deadline_ms_.has_value() && static_cast<int32_t>(last_render_ms_ - *hold_deadline_ms_) >= 0) {
		hold_deadline_ms_.reset();
		holding_.reset();
		return long_press();
	}

	if (!grid_pass) {
		return {};
	}
	// A held backspace repeats, as `QwertyUI::timerCallback`'s `UI_MODE_HOLDING_BACKSPACE` arm does.
	if (backspace_due_ms_.has_value()) {
		if (!kb_.backspace_held) {
			backspace_due_ms_.reset();
		}
		else if (static_cast<int32_t>(last_render_ms_ - *backspace_due_ms_) >= 0) {
			(void)browse_.backspace();
			backspace_due_ms_ = last_render_ms_ + deluge::ui::widgets::grid::kBackspaceRepeatMs;
			return repaint_all();
		}
	}
	if (resp.index < 0 || holding_.has_value() || backspace_due_ms_.has_value()) {
		return {};
	}
	const char c = static_cast<char>(resp.index);
	if (c == deluge::ui::widgets::grid::kTextKeyboardEnter) {
		return enter_key_press();
	}
	if (c == deluge::ui::widgets::grid::kTextKeyboardBackspace) {
		(void)browse_.backspace();
		backspace_due_ms_ = last_render_ms_ + deluge::ui::widgets::grid::kBackspaceRepeatDelayMs;
		return repaint_all();
	}
	(void)browse_.type_char(c);
	return repaint_all();
}

std::optional<uint32_t> SaveScene::next_timer() const {
	// A save's end, and a delete menu due, are looked for on the very next tick: the save may end at any one.
	if (state_ == State::Saving || delete_menu_due_ || folder_being_made_.has_value()) {
		return 0;
	}
	if (browse_.waiting()) {
		return kPollMs;
	}
	std::optional<uint32_t> due;
	const auto sooner = [&](uint32_t at) {
		const int32_t in = static_cast<int32_t>(at - last_render_ms_);
		const uint32_t wait = in > 0 ? static_cast<uint32_t>(in) : 0;
		due = due.has_value() ? std::min(*due, wait) : wait;
	};
	if (hold_deadline_ms_.has_value()) {
		sooner(*hold_deadline_ms_);
	}
	if (backspace_due_ms_.has_value()) {
		sooner(*backspace_due_ms_);
	}
	return due;
}

// --- drawing --------------------------------------------------------------------------------------

void SaveScene::render_oled(SurfaceRole /*role*/, deluge::ui::widgets::oled::OledFrame& f) {
	if (!browse_.shown()) {
		return; // the screen beneath shows until the first folder lands
	}
	const uint32_t now = f.now_ms();
	last_render_ms_ = now;
	if (!cursor_blink_.armed()) {
		cursor_blink_.period_ms = static_cast<uint16_t>(kFlashTime);
		cursor_blink_.restart_lit(now);
	}
	deluge::ui::widgets::oled::TextEditState& edit = browse_.edit();
	edit.cursor_lit = deluge::ui::widgets::core::blink_lit(cursor_blink_, now);
	if (edit.cursor == static_cast<int16_t>(browse_.entered_text().size())) {
		f.gate().request_repaint_after(deluge::ui::widgets::core::blink_next_flip_in(cursor_blink_, now), now);
	}
	if (browse_.waiting() || state_ == State::Saving) {
		f.gate().request_repaint_after(kPollMs, now);
	}
	browse_.set_visible_rows(
	    std::min(f.style.menu_rows < 1 ? 1 : f.style.menu_rows, static_cast<int32_t>(browser::kMaxBrowserRows)));
	std::array<deluge::ui::views::oled::BrowserRow, browser::kMaxBrowserRows> rows{};
	const deluge::ui::views::oled::BrowserList list =
	    browse_.present_rows(f.style, f.bounds().w, rows, d().title, d().file_icon, d().file_icon_edge);
	for (const deluge::ui::views::oled::BrowserRow& row : list.rows) {
		if (row.selected && !row.scrolls) {
			row_scroll_ = {};
		}
	}
	deluge::ui::views::oled::browser_list(f, list, edit, row_scroll_);
}

deluge::ui::views::grid::KeyboardPads SaveScene::present_keys() const {
	// `SaveUI::opened`'s `beginSlotSession(true, true)`: the keys drawn, from the start.
	return {.layout = layout_, .home_row = deluge::ui::widgets::grid::kTextKeyboardHomeRow, .dark = false};
}

void SaveScene::render_grid(deluge::ui::widgets::grid::GridFrame& f) {
	if (!browse_.shown()) {
		return; // the screen beneath shows until the first folder lands
	}
	grid_pass_ = true;
	last_render_ms_ = f.now_ms();
	resp_ = deluge::ui::views::grid::keyboard(f, present_keys(), kb_);
	if (backspace_due_ms_.has_value()) {
		const int32_t due = static_cast<int32_t>(*backspace_due_ms_ - last_render_ms_);
		f.gate().request_repaint_after(static_cast<uint32_t>(due > 0 ? due : 0), last_render_ms_);
	}
}

void SaveScene::leds(deluge::ui::widgets::core::LedFrame& f) {
	// `QwertyUI::opened`'s BACK, `SaveUI::focusRegained`'s SAVE and the row's own LED (`SaveSongUI::opened`'s SESSION,
	// a preset's type LED), blinking together; LOAD off; and, for the song, the view LEDs `SaveSongUI::opened` turns
	// off.
	if (std::exchange(back_blink_restart_, false)) {
		f.restart(deluge::ui::widgets::core::BlinkRate::Normal);
	}
	using deluge::ui::widgets::core::LedId;
	using deluge::ui::widgets::core::LedState;
	const auto shared = LedState::shared(deluge::ui::widgets::core::BlinkRate::Normal);
	const LedState off{LedState::Kind::Off, 0, 0};
	for (const ButtonId b : {ButtonId::Back, ButtonId::Save}) {
		(void)f.set(static_cast<LedId>(b), shared);
	}
	if (d().blink_led.has_value()) {
		(void)f.set(static_cast<LedId>(*d().blink_led), shared);
	}
	(void)f.set(static_cast<LedId>(ButtonId::Load), off);
	if (d().view_leds_off) {
		for (const ButtonId b :
		     {ButtonId::Synth, ButtonId::Kit, ButtonId::Midi, ButtonId::CrossScreen, ButtonId::Clip, ButtonId::Scale}) {
			(void)f.set(static_cast<LedId>(b), off);
		}
	}
}

SaveScene& save_scene() {
	static SaveScene scene;
	return scene;
}

} // namespace deluge::ui::scenes::save
