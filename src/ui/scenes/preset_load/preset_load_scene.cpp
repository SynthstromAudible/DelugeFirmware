#include "ui/scenes/preset_load/preset_load_scene.h"
#include "base/notify/dirty_set.h"
#include "ui/scenes/bind/ports/card_actions.h"

#include "base/error.h"
#include "base/notify/notice_queue.h"
#include "project/device_settings.h"
#include "ui/scenes/bind/device_reader.h"
#include "ui/scenes/bind/ports/indicators.h"
#include "ui/scenes/bind/ports/lister.h"
#include "ui/scenes/bind/ports/preset_load.h"
#include "ui/scenes/browser/core/file_browse.h"
#include "ui/scenes/context_menu/context_menu_scene.h"
#include "ui/shell/profile.h"
#include "ui/shell/scene.h"
#include "ui/views/grid/keyboard.h"
#include "ui/views/oled/browser.h"
#include "ui/widgets/core/blink.h"
#include "ui/widgets/core/input.h"
#include "ui/widgets/core/led_frame.h"
#include "ui/widgets/core/metrics.h"
#include "ui/widgets/grid/effects.h"
#include "ui/widgets/grid/frame.h"
#include "ui/widgets/grid/keyboard.h"
#include "ui/widgets/oled/frame.h"
#include "ui/widgets/oled/text_edit.h"

import std.compat;
import deluge.ui.l10n.id;

import deluge.ui.gfx.grid.pad_grid;
import deluge.ui.gfx.oled.icons;

namespace deluge::ui::scenes::preset_load {

using deluge::ui::l10n::TextId;
using deluge::ui::shell::Action;
using deluge::ui::shell::ButtonId;
using deluge::ui::shell::Result;
using deluge::ui::shell::SceneId;
using deluge::ui::shell::SurfaceRole;
using deluge::ui::shell::UiContext;
using deluge::ui::shell::UiEvent;
using deluge::ui::widgets::core::kFlashTime;

namespace {

constexpr std::array<PresetLoadDescriptor, std::to_underlying(bind::PresetLoadRow::Count)> kDescriptors{{
    // `LoadInstrumentPresetUI::setupForOutputType`, by the type loaded: title, icon, `filePrefix` (a kit's for MIDI,
    // which has no slots), and the LED that blinks.
    {.title = "Load synth",
	 .file_icon = &gfx::oled::icons::browser_synth,
	 .file_icon_edge = nullptr,
	 .slot_prefix = "SYNT",
	 .default_dir = "SYNTHS",
	 .type = bind::PresetType::Synth,
	 .song_instruments = bind::SongInstruments::SYNTH,
	 .blink_leds = {ButtonId::Synth, std::nullopt}},
    {.title = "Load kit",
	 .file_icon = &gfx::oled::icons::browser_kit,
	 .file_icon_edge = nullptr,
	 .slot_prefix = "KIT",
	 .default_dir = "KITS",
	 .type = bind::PresetType::Kit,
	 .song_instruments = bind::SongInstruments::KIT,
	 .blink_leds = {ButtonId::Kit, std::nullopt}},
    {.title = "Load midi preset",
	 .file_icon = &gfx::oled::icons::browser_midi,
	 .file_icon_edge = &gfx::oled::icons::browser_midi_edge,
	 .slot_prefix = "KIT",
	 .default_dir = "MIDI",
	 .type = bind::PresetType::Midi,
	 .song_instruments = bind::SongInstruments::MIDI,
	 .blink_leds = {ButtonId::Midi, std::nullopt}},
    // A synth into a kit row: SYNTH and KIT blink.
    {.title = "Synth to row",
	 .file_icon = &gfx::oled::icons::browser_synth,
	 .file_icon_edge = nullptr,
	 .slot_prefix = "SYNT",
	 .default_dir = "SYNTHS",
	 .type = bind::PresetType::Synth,
	 .song_instruments = bind::SongInstruments::SYNTH,
	 .blink_leds = {ButtonId::Synth, ButtonId::Kit}},
}};
static_assert(kDescriptors.size() == std::to_underlying(bind::PresetLoadRow::Count), "one descriptor per row");

/// How often the browser is woken while a listing or a load is out.
constexpr uint32_t kPollMs = browser::kListingPollMs;
/// The sidebar's two columns: the mute column, and the audition column beside it.
constexpr uint8_t kMuteColumn = gfx::grid::kDelugeGrid.main_cols;
constexpr uint8_t kAuditionColumn = gfx::grid::kDelugeGrid.main_cols + 1;

Result repaint_all() {
	Result r;
	r.handled = true;
	(void)r.actions.try_push_back(Action{.kind = Action::Kind::RepaintAll});
	return r;
}

Result handled() {
	Result r;
	r.handled = true;
	return r;
}

Result popup(TextId text) {
	Result r = handled();
	(void)r.actions.try_push_back(
	    Action{.kind = Action::Kind::Popup, .surface = SurfaceRole::Main, .popup_string = std::to_underlying(text)});
	return r;
}

/// @return The row that loads @p type, a synth into a kit row staying one.
bind::PresetLoadRow row_of(bind::PresetType type, bind::PresetLoadRow current) {
	if (current == bind::PresetLoadRow::SynthToKitRow) {
		return current;
	}
	switch (type) {
	case bind::PresetType::Kit:
		return bind::PresetLoadRow::Kit;
	case bind::PresetType::Midi:
		return bind::PresetLoadRow::MidiPreset;
	case bind::PresetType::Synth:
	case bind::PresetType::Cv:
		break;
	}
	return bind::PresetLoadRow::Synth;
}

/// @return The type a type key switches to.
bind::PresetType type_of(ButtonId key) {
	switch (key) {
	case ButtonId::Kit:
		return bind::PresetType::Kit;
	case ButtonId::Midi:
		return bind::PresetType::Midi;
	case ButtonId::Cv:
		return bind::PresetType::Cv;
	default:
		break;
	}
	return bind::PresetType::Synth;
}

} // namespace

const PresetLoadDescriptor& descriptor(bind::PresetLoadRow row) noexcept {
	const auto i = static_cast<size_t>(row);
	return kDescriptors[i < kDescriptors.size() ? i : 0];
}

// --- entering and leaving -------------------------------------------------------------------------

bool PresetLoadScene::on_enter(const SceneId& /*id*/) {
	if (ctx_.ports.preset_load == nullptr || ctx_.ports.lister == nullptr) {
		ctx_ = {};
		return false;
	}
	holding_.reset();
	hold_deadline_ms_.reset();
	backspace_due_ms_.reset();
	type_before_.reset();
	scroll_ticket_ = 0;
	kb_ = {};
	resp_ = {};
	grid_pass_ = false;
	cursor_blink_ = {};
	row_scroll_ = {};
	back_blink_restart_ = true;
	sidebar_.reset();
	layout_ = bind::read_device<deluge::ui::widgets::grid::KeyboardLayoutKind>(
	    ctx_.ports.device, project::device_path::kTextKeyboardLayout);

	bind::PresetLoad& load = *ctx_.ports.preset_load;
	row_ = load.row();
	type_ = d().type;
	load.begin();
	browse_.set_lister(ctx_.ports.lister);
	load.show_listing(&browse_.listing());
	// `QwertyUI::drawKeys`'s `clearTickSquares`: the playhead goes from the pads with the root's animation.
	if (bind::Indicators* i = ctx_.ports.indicators) {
		i->clear_tick_squares();
	}
	open_type(type_);
	return true;
}

void PresetLoadScene::on_model_changed(const base::notify::DirtySet& dirty) {
	if (dirty.has(base::notify::Dirty::FavouritesBank)) {
		favourites_.changed();
	}
}

void PresetLoadScene::on_exit() {
	// However the browser goes, no load of its own stays out behind it, and what it landed stands.
	if (ctx_.ports.preset_load != nullptr) {
		ctx_.ports.preset_load->cancel_loads();
		ctx_.ports.preset_load->end();
		ctx_.ports.preset_load->show_listing(nullptr);
	}
	favourites_.close();
	browse_.end();
	browse_.select_none();
	ctx_ = menu::MenuContext{};
	holding_.reset();
	hold_deadline_ms_.reset();
	backspace_due_ms_.reset();
}

void PresetLoadScene::open_type(bind::PresetType type) {
	row_ = row_of(type, row_);
	// The folder, the slots and the song's instruments are the type's, a synth into a kit row's too; the title, icon
	// and LEDs stay the row's.
	const PresetLoadDescriptor& loads = descriptor(row_of(type, bind::PresetLoadRow::Synth));
	favourites_.close();
	favourites_.open(ctx_.ports.favourites, ctx_.ports.device, loads.default_dir);
	browse_.begin(
	    {.kinds = bind::FileKinds::XML, .slot_prefix = loads.slot_prefix, .song_instruments = loads.song_instruments});
	bind::PresetOpening at = ctx_.ports.preset_load->opening(type);
	if (!at.entered.empty()) {
		browse_.set_entered_text(at.entered);
	}
	opening_listing_ = true;
	browse_.open(std::move(at.dir), std::move(at.search_name), std::string{loads.default_dir});
}

Result PresetLoadScene::close() {
	// `LoadInstrumentPresetUI::close`: the loads still out are dropped; whatever last landed stays.
	ctx_.ports.preset_load->cancel_loads();
	Result r;
	r.handled = true;
	(void)r.actions.try_push_back(Action{.kind = Action::Kind::Remove, .pop_to = context_menu::kContextMenuSceneKind});
	(void)r.actions.try_push_back(Action{.kind = Action::Kind::Remove, .pop_to = kPresetLoadSceneKind});
	return r;
}

Result PresetLoadScene::leave() {
	// `exitAction`: a load still out would land behind the revert.
	ctx_.ports.preset_load->cancel_loads();
	ctx_.ports.preset_load->revert(target(0));
	return close();
}

// --- the listing and the loads --------------------------------------------------------------------

bind::LoadTarget PresetLoadScene::target(int8_t direction) const {
	bind::LoadTarget at{
	    .name = std::string{browse_.entered_text()}, .dir = std::string{browse_.current_dir()}, .direction = direction};
	if (const std::optional<bind::ListingEntry> e = browse_.selected(); browse_.file_index() >= 0 && e.has_value()) {
		at.entry = bind::LoadEntry{.name = std::string{e->name},
		                           .folder = e->folder,
		                           .maybe_on_card = e->maybe_on_card,
		                           .instrument = e->instrument};
	}
	return at;
}

void PresetLoadScene::load_selected(int8_t direction) {
	scroll_ticket_ = ctx_.ports.preset_load->scroll_load(target(direction));
}

Result PresetLoadScene::answer(const browser::Browsed& b) {
	switch (b.event) {
	case browser::BrowseEvent::ListFailed:
		if (type_before_.has_value()) {
			// A switched type's folder would not list (its error shown): the previous type comes back, listed again.
			type_ = *std::exchange(type_before_, std::nullopt);
			ctx_.ports.preset_load->set_type(type_);
			open_type(type_);
			return repaint_all();
		}
		return close();
	case browser::BrowseEvent::Arrived: {
		// `folderContentsReady`: every listing's landing loads the entry it lands on. An opening listing's end then
		// tells the visit whether it landed on one (`finishArrivedInFolder`).
		load_selected(0);
		if (std::exchange(opening_listing_, false)) {
			type_before_.reset();
			ctx_.ports.preset_load->arrived(browse_.file_index() >= 0);
			favourites_.changed();
		}
		break;
	}
	case browser::BrowseEvent::Moved:
		load_selected(b.direction);
		break;
	case browser::BrowseEvent::Predicted:
		load_selected(0);
		break;
	case browser::BrowseEvent::None:
	case browser::BrowseEvent::Repaint:
		break;
	}
	return repaint_all();
}

Result PresetLoadScene::enter_key_press() {
	const std::optional<bind::ListingEntry> item = browse_.selected();
	if (!item.has_value()) {
		return handled();
	}
	if (item->folder) {
		browse_.into_folder(item->name);
		return repaint_all();
	}
	// The commit makes its own load of the file rather than trusting the last one's error; a scroll-load of it still
	// out is promoted to the commit.
	ctx_.ports.preset_load->commit(target(0));
	return repaint_all();
}

void PresetLoadScene::clone_chosen() {
	if (is_open()) {
		ctx_.ports.preset_load->clone(target(0));
	}
}

Result PresetLoadScene::long_press() {
	const std::optional<bind::ListingEntry> item = browse_.selected();
	// Folders have no menu.
	if (!item.has_value() || item->folder) {
		return handled();
	}
	// A preset loads (and clones) from its file: one only in memory has none.
	if (!item->maybe_on_card) {
		base::notify::notice_error_code(static_cast<int16_t>(Error::FILE_NOT_SAVED));
		return handled();
	}
	context_menu::context_menu_scene().open(ctx_);
	Result r = handled();
	(void)r.actions.try_push_back(Action{
	    .kind = Action::Kind::Push,
	    .id = SceneId{.kind = context_menu::kContextMenuSceneKind,
		              .arg = static_cast<uint16_t>(std::to_underlying(context_menu::DescriptorId::LoadPreset))}});
	return r;
}

Result PresetLoadScene::change_type(bind::PresetType type) {
	bind::PresetLoad& load = *ctx_.ports.preset_load;
	if (!load.can_change_type(type)) {
		return handled();
	}
	if (type == bind::PresetType::Cv) {
		// The instrument changes now, and the browser closes.
		return load.change_to_cv() ? close() : handled();
	}
	type_before_ = type_;
	type_ = type;
	load.set_type(type);
	open_type(type);
	return repaint_all();
}

void PresetLoadScene::delete_selected() {
	const std::optional<bind::ListingEntry> item = browse_.selected();
	if (ctx_.ports.card_actions == nullptr || !item.has_value() || item->folder) {
		return; // only a file is deleted
	}
	ctx_.ports.card_actions->remove_file(browse_.selected_path());
}

void PresetLoadScene::file_delete_done(std::string_view path, bind::FileDeleteOutcome outcome) {
	if (!is_open()) {
		return;
	}
	if (outcome != bind::FileDeleteOutcome::Removed) {
		return;
	}
	(void)browse_.selected_file_deleted(path);
}

// --- input ----------------------------------------------------------------------------------------

Result PresetLoadScene::favourite_press(uint8_t position) {
	const std::optional<bind::ListingEntry> item = browse_.selected();
	const std::string file = item.has_value() && !item->folder ? browse_.selected_path() : std::string{};
	const browser::FavouritesRow::Press pressed = favourites_.press(position, shift_, file);
	Result r = favourites_.take_dirty() ? repaint_all() : handled();
	if (const auto* refused = std::get_if<browser::FavouritesRow::Refused>(&pressed)) {
		(void)r.actions.try_push_back(Action{.kind = Action::Kind::Popup,
		                                     .surface = SurfaceRole::Main,
		                                     .popup_string = std::to_underlying(refused->popup)});
	}
	else if (const auto* recall = std::get_if<browser::FavouritesRow::Recall>(&pressed)) {
		// `setFileByFullPath`: list the favourite's folder and land on it, which loads it.
		browse_.by_path(recall->path);
		(void)r.actions.try_push_back(Action{.kind = Action::Kind::RepaintAll});
	}
	return r;
}

Result PresetLoadScene::sidebar_pad(const UiEvent& event) {
	bind::PresetLoad& load = *ctx_.ports.preset_load;
	const bool down = event.velocity > 0;
	if (event.x == kAuditionColumn && load.root_shows_audition()) {
		// The clip's audition pads, unless the last load failed: then a press shows why.
		if (const std::optional<int16_t> error = load.current_error()) {
			if (down) {
				base::notify::notice_error_code(*error);
			}
			return handled();
		}
		load.audition(event.y, event.velocity);
		return handled();
	}
	// The mute column, or the audition column with no clip beneath: leave, putting back what was there.
	if (down && !holding_.has_value() && !load.ui_mode_set()) {
		return leave();
	}
	return handled();
}

Result PresetLoadScene::handle(const UiEvent& event, const UiContext& ctx) {
	shift_ = ctx.shift;
	bind::PresetLoad& load = *ctx_.ports.preset_load;
	// A commit or clone out takes no input until it ends.
	if (load.commit_in_flight()) {
		return handled();
	}
	const bool button = event.kind == UiEvent::Kind::Button || event.kind == UiEvent::Kind::EncoderButton;
	if (button) {
		switch (event.button) {
		case ButtonId::Back:
			if (!event.on || holding_.has_value() || backspace_due_ms_.has_value() || browse_.busy()
			    || load.ui_mode_set()) {
				return handled();
			}
			// A scroll-load still out is dropped first; the browser stays where it is.
			if (load.cancel(scroll_ticket_)) {
				return handled();
			}
			if (!browse_.up_level()) {
				return leave();
			}
			return repaint_all();
		case ButtonId::Save: {
			// `Browser::buttonAction`'s Shift+SAVE: a file is offered for deletion, a folder is refused.
			if (!ctx.shift || browse_.busy()) {
				return Result::unhandled();
			}
			if (!event.on || holding_.has_value() || load.ui_mode_set()) {
				return handled();
			}
			const std::optional<bind::ListingEntry> item = browse_.selected();
			if (!item.has_value()) {
				return handled();
			}
			if (item->folder) {
				return popup(TextId::FoldersCannotBeDeletedOnTheDeluge);
			}
			context_menu::context_menu_scene().open(ctx_);
			Result r = handled();
			(void)r.actions.try_push_back(Action{.kind = Action::Kind::Push,
			                                     .id = SceneId{.kind = context_menu::kContextMenuSceneKind,
			                                                   .arg = static_cast<uint16_t>(std::to_underlying(
			                                                       context_menu::DescriptorId::DeleteFile))}});
			return r;
		}
		case ButtonId::Synth:
		case ButtonId::Kit:
		case ButtonId::Midi:
		case ButtonId::Cv: {
			// Refused while a listing runs, and taken only on the press with nothing held and no UI mode set.
			if (browse_.busy() || !event.on || holding_.has_value() || load.ui_mode_set()) {
				return handled();
			}
			return change_type(type_of(event.button));
		}
		case ButtonId::Load:
		case ButtonId::SelectEnc:
			if (browse_.busy()) {
				return handled();
			}
			// `Browser::mainButtonAction`: the press starts a hold, a release before the long press enters, and the
			// long press opens LOAD PRESET.
			if (event.on) {
				if (!holding_.has_value() && !backspace_due_ms_.has_value() && !load.ui_mode_set()) {
					holding_ = event.button;
					hold_deadline_ms_ = ctx.now_ms + browser::kLongPressMs;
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
		switch (event.encoder) {
		case deluge::ui::widgets::core::EncoderRole::Select:
			if (holding_.has_value() || browse_.busy() || load.ui_mode_set()) {
				return handled();
			}
			(void)answer(browse_.step(event.delta, ctx.shift));
			return repaint_all();
		case deluge::ui::widgets::core::EncoderRole::Vertical: {
			// With SHIFT, `Browser::verticalEncoderAction` recolours the current favourite. Over a clip's view the
			// encoder is the clip's, unless SHIFT or X is held.
			Result r = handled();
			if (ctx.shift && favourites_.shown(true)) {
				if (const std::optional<deluge::ui::l10n::TextId> recoloured = favourites_.recolour(event.delta)) {
					(void)r.actions.try_push_back(Action{.kind = Action::Kind::Popup,
					                                     .surface = SurfaceRole::Main,
					                                     .popup_string = std::to_underlying(*recoloured)});
				}
				if (favourites_.take_dirty()) {
					(void)r.actions.try_push_back(Action{.kind = Action::Kind::RepaintAll});
				}
			}
			if (load.root_shows_audition() && !ctx.shift && !ctx.held.has(ButtonId::XEnc)) {
				load.vertical(event.delta);
				(void)r.actions.try_push_back(Action{.kind = Action::Kind::RepaintAll});
			}
			return r;
		}
		case deluge::ui::widgets::core::EncoderRole::Horizontal: {
			Result r = handled();
			if (!load.ui_mode_set() && browse_.cursor_turn(event.delta)) {
				(void)r.actions.try_push_back(Action{.kind = Action::Kind::Repaint, .surface = SurfaceRole::Main});
			}
			return r;
		}
		default:
			return handled();
		}
	}
	if (event.kind == UiEvent::Kind::Pad) {
		if (event.x >= kMuteColumn) {
			return sidebar_pad(event);
		}
		return handled(); // the keyboard's pads are read by `render_grid`
	}
	return Result::unhandled();
}

// --- the tick -------------------------------------------------------------------------------------

Result PresetLoadScene::after_render() {
	// The lister moves the listing on; a folder that landed is applied below.
	browse_.advance();
	const deluge::ui::widgets::core::Response resp = std::exchange(resp_, {});
	const bool grid_pass = std::exchange(grid_pass_, false);

	// A load's end. The loader showed its error; a kept or cloned preset closes the browser and any menu over it.
	if (const std::optional<bind::PresetLoadOutcome> out = ctx_.ports.preset_load->take_outcome(); out.has_value()) {
		if (out->end != bind::LoadEnd::Loaded && !out->error.has_value()) {
			return close();
		}
		return repaint_all();
	}

	// A listing landed, or a refused one is retried.
	if (browse_.has_result()) {
		return answer(browse_.collect());
	}
	if (browse_.waiting() || ctx_.ports.preset_load->commit_in_flight()) {
		return {};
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
	// The favourites and bank rows over the keys.
	const std::optional<uint8_t> favourite = favourites_.take_favourite_press();
	const std::optional<uint8_t> bank = favourites_.take_bank_press();
	if (favourite.has_value() && favourites_.shown(true)) {
		return favourite_press(*favourite);
	}
	if (bank.has_value() && favourites_.banks_shown(true)) {
		favourites_.select_bank(*bank);
		return repaint_all();
	}
	// A held backspace repeats, as `QwertyUI::timerCallback`'s `UI_MODE_HOLDING_BACKSPACE` arm does.
	if (backspace_due_ms_.has_value()) {
		if (!kb_.backspace_held) {
			backspace_due_ms_.reset();
		}
		else if (static_cast<int32_t>(last_render_ms_ - *backspace_due_ms_) >= 0) {
			(void)answer(browse_.backspace());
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
		(void)answer(browse_.backspace());
		backspace_due_ms_ = last_render_ms_ + deluge::ui::widgets::grid::kBackspaceRepeatDelayMs;
		return repaint_all();
	}
	return answer(browse_.type_char(c));
}

std::optional<uint32_t> PresetLoadScene::next_timer() const {
	if (!is_open()) {
		return std::nullopt;
	}
	// A load's end is looked for on every tick while one is out: it may end at any.
	if (ctx_.ports.preset_load->in_flight()) {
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

deluge::ui::widgets::grid::GreyoutMask PresetLoadScene::greyout_mask() const {
	if (!browse_.shown()) {
		return {};
	}
	// The column bits count from the grid's right edge: bit 1 is the mute column.
	if (is_open() && ctx_.ports.preset_load->root_shows_audition()) {
		return {.cols = 0b10, .rows = 0};
	}
	return {.cols = 0xFFFFFFFF, .rows = 0};
}

void PresetLoadScene::render_oled(SurfaceRole /*role*/, deluge::ui::widgets::oled::OledFrame& f) {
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
	if (browse_.waiting()) {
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

deluge::ui::views::grid::KeyboardPads PresetLoadScene::present_keys() const {
	// The keys are always up in this browser (`qwertyAlwaysVisible`).
	return {.layout = layout_, .home_row = deluge::ui::widgets::grid::kTextKeyboardHomeRow, .dark = false};
}

void PresetLoadScene::render_grid(deluge::ui::widgets::grid::GridFrame& f) {
	if (!browse_.shown()) {
		return; // the screen beneath shows until the first folder lands
	}
	grid_pass_ = true;
	last_render_ms_ = f.now_ms();
	resp_ = deluge::ui::views::grid::keyboard(f, present_keys(), kb_);
	favourites_.render(f, true);
	sidebar_ = is_open() ? ctx_.ports.preset_load->clip_sidebar() : std::nullopt;
	if (sidebar_.has_value()) {
		for (size_t y = 0; y < sidebar_->size(); ++y) {
			for (size_t x = 0; x < (*sidebar_)[y].size(); ++x) {
				const bind::SidebarPad& p = (*sidebar_)[y][x];
				(void)f.pad(static_cast<int32_t>(kMuteColumn + x), static_cast<int32_t>(y),
				            gfx::Color{.r = p.r, .g = p.g, .b = p.b});
			}
		}
	}
	if (backspace_due_ms_.has_value()) {
		const int32_t due = static_cast<int32_t>(*backspace_due_ms_ - last_render_ms_);
		f.gate().request_repaint_after(static_cast<uint32_t>(due > 0 ? due : 0), last_render_ms_);
	}
}

void PresetLoadScene::leds(deluge::ui::widgets::core::LedFrame& f) {
	// `QwertyUI::opened`'s BACK and `LoadUI::focusRegained`'s LOAD, blinking with the row's type LEDs; SAVE off, and
	// the other type LEDs off (`setupForOutputType`).
	if (std::exchange(back_blink_restart_, false)) {
		f.restart(deluge::ui::widgets::core::BlinkRate::Normal);
	}
	using deluge::ui::widgets::core::LedId;
	using deluge::ui::widgets::core::LedState;
	const auto shared = LedState::shared(deluge::ui::widgets::core::BlinkRate::Normal);
	const LedState off{LedState::Kind::Off, 0, 0};
	for (const ButtonId b : {ButtonId::Synth, ButtonId::Kit, ButtonId::Midi, ButtonId::Cv}) {
		(void)f.set(static_cast<LedId>(b), off);
	}
	(void)f.set(static_cast<LedId>(ButtonId::Back), shared);
	(void)f.set(static_cast<LedId>(ButtonId::Load), shared);
	for (const std::optional<ButtonId>& b : d().blink_leds) {
		if (b.has_value()) {
			(void)f.set(static_cast<LedId>(*b), shared);
		}
	}
	(void)f.set(static_cast<LedId>(ButtonId::Save), off);
}

PresetLoadScene& preset_load_scene() {
	static PresetLoadScene scene;
	return scene;
}

} // namespace deluge::ui::scenes::preset_load
