#include "ui/scenes/pattern_load/pattern_load_scene.h"
#include "base/notify/dirty_set.h"
#include "ui/scenes/bind/ports/card_actions.h"

#include "base/notify/notice_queue.h"
#include "gui/l10n/strings.h"
#include "project/device_settings.h"
#include "ui/scenes/bind/device_reader.h"
#include "ui/scenes/bind/ports/indicators.h"
#include "ui/scenes/bind/ports/lister.h"
#include "ui/scenes/bind/ports/pattern_load.h"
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
#include "ui/widgets/grid/frame.h"
#include "ui/widgets/grid/keyboard.h"
#include "ui/widgets/oled/frame.h"
#include "ui/widgets/oled/text_edit.h"

import std.compat;

import deluge.ui.gfx.grid.pad_grid;
import deluge.ui.gfx.oled.icons;

namespace deluge::ui::scenes::pattern_load {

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

constexpr std::array<PatternLoadDescriptor, std::to_underlying(bind::PatternRow::Count)> kDescriptors{{
    // `LoadPatternUI::opened`, by the clip: title and folder; the MIDI plug in two pieces (`setupForLoadingPattern`).
    {.title = "Load Pattern",
	 .file_icon = &gfx::oled::icons::browser_midi,
	 .file_icon_edge = &gfx::oled::icons::browser_midi_edge,
	 .default_dir = "PATTERNS/MELODIC"},
    {.title = "Load Kit Pattern",
	 .file_icon = &gfx::oled::icons::browser_midi,
	 .file_icon_edge = &gfx::oled::icons::browser_midi_edge,
	 .default_dir = "PATTERNS/RHYTHMIC/KIT"},
    {.title = "Load Drum Pattern",
	 .file_icon = &gfx::oled::icons::browser_midi,
	 .file_icon_edge = &gfx::oled::icons::browser_midi_edge,
	 .default_dir = "PATTERNS/RHYTHMIC/DRUM"},
}};
static_assert(kDescriptors.size() == std::to_underlying(bind::PatternRow::Count), "one descriptor per row");

/// How often the browser is woken while a listing or a read is out.
constexpr uint32_t kPollMs = browser::kListingPollMs;
/// The sidebar's first column.
constexpr uint8_t kMuteColumn = gfx::grid::kDelugeGrid.main_cols;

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

Result popup(Result r, String text) {
	(void)r.actions.try_push_back(
	    Action{.kind = Action::Kind::Popup, .surface = SurfaceRole::Main, .popup_string = static_cast<uint16_t>(text)});
	return r;
}

} // namespace

const PatternLoadDescriptor& descriptor(bind::PatternRow row) noexcept {
	const auto i = static_cast<size_t>(row);
	return kDescriptors[i < kDescriptors.size() ? i : 0];
}

// --- entering and leaving -------------------------------------------------------------------------

bool PatternLoadScene::on_enter(const SceneId& /*id*/) {
	if (ctx_.ports.pattern_load == nullptr || ctx_.ports.lister == nullptr) {
		ctx_ = {};
		return false;
	}
	holding_.reset();
	hold_deadline_ms_.reset();
	backspace_due_ms_.reset();
	kb_ = {};
	resp_ = {};
	grid_pass_ = false;
	cursor_blink_ = {};
	row_scroll_ = {};
	back_blink_restart_ = true;
	deleted_repaint_ = false;
	layout_ = bind::read_device<deluge::ui::widgets::grid::KeyboardLayoutKind>(
	    ctx_.ports.device, project::device_path::kTextKeyboardLayout);

	bind::PatternLoad& load = *ctx_.ports.pattern_load;
	row_ = load.row();
	load.begin();
	// `setupLoadPatternUI`: the paste mode says itself as the browser opens.
	switch (load.mode()) {
	case bind::PasteMode::NoOverwrite:
		base::notify::notice_string(static_cast<uint16_t>(String::STRING_FOR_PATTERN_NOOVERWRITE));
		break;
	case bind::PasteMode::NoScaling:
		base::notify::notice_string(static_cast<uint16_t>(String::STRING_FOR_PATTERN_NOSCALING));
		break;
	case bind::PasteMode::Plain:
		break;
	}
	// `QwertyUI::drawKeys`'s `clearTickSquares`: the playhead goes from the pads with the root's animation.
	if (bind::Indicators* i = ctx_.ports.indicators) {
		i->clear_tick_squares();
	}
	favourites_.close();
	favourites_.open(ctx_.ports.favourites, ctx_.ports.device, d().default_dir);
	browse_.set_lister(ctx_.ports.lister);
	browse_.begin({.kinds = bind::FileKinds::XML});
	opening_listing_ = true;
	browse_.open(std::string{d().default_dir}, std::string{}, std::string{d().default_dir});
	return true;
}

void PatternLoadScene::on_model_changed(const base::notify::DirtySet& dirty) {
	if (dirty.has(base::notify::Dirty::FavouritesBank)) {
		favourites_.changed();
	}
}

void PatternLoadScene::on_exit() {
	// However the browser goes, a preview of its own stays out behind it no longer; a paste lands.
	if (ctx_.ports.pattern_load != nullptr) {
		ctx_.ports.pattern_load->cancel_preview();
	}
	favourites_.close();
	browse_.end();
	browse_.select_none();
	ctx_ = menu::MenuContext{};
	holding_.reset();
	hold_deadline_ms_.reset();
	backspace_due_ms_.reset();
}

Result PatternLoadScene::close() {
	ctx_.ports.pattern_load->cancel_preview();
	Result r;
	r.handled = true;
	(void)r.actions.try_push_back(Action{.kind = Action::Kind::Remove, .pop_to = context_menu::kContextMenuSceneKind});
	(void)r.actions.try_push_back(Action{.kind = Action::Kind::Remove, .pop_to = kPatternLoadSceneKind});
	return r;
}

Result PatternLoadScene::leave() {
	ctx_.ports.pattern_load->undo_all();
	return close();
}

// --- the listing and the reads --------------------------------------------------------------------

std::optional<std::string> PatternLoadScene::selected_file() const {
	const std::optional<bind::ListingEntry> item = browse_.selected();
	if (!item.has_value() || item->folder) {
		return std::nullopt;
	}
	return browse_.selected_path();
}

Result PatternLoadScene::answer(const browser::Browsed& b) {
	switch (b.event) {
	case browser::BrowseEvent::ListFailed:
		return close();
	case browser::BrowseEvent::Arrived:
		// The open previews the pattern its listing lands on.
		if (std::exchange(opening_listing_, false)) {
			favourites_.changed();
			if (const std::optional<std::string> file = selected_file()) {
				ctx_.ports.pattern_load->preview(*file);
			}
		}
		break;
	case browser::BrowseEvent::Moved:
	case browser::BrowseEvent::Predicted:
		// `currentFileChanged`: a move previews nothing; the loader undoes or clears as the mode says.
		ctx_.ports.pattern_load->scrolled();
		break;
	case browser::BrowseEvent::None:
	case browser::BrowseEvent::Repaint:
		break;
	}
	return repaint_all();
}

Result PatternLoadScene::enter_key_press() {
	const std::optional<bind::ListingEntry> item = browse_.selected();
	if (!item.has_value()) {
		return handled();
	}
	if (item->folder) {
		browse_.into_folder(item->name);
		return repaint_all();
	}
	// The paste lands after the browser has closed.
	ctx_.ports.pattern_load->paste(browse_.selected_path());
	return close();
}

Result PatternLoadScene::play(bool on) {
	bind::PatternLoad& load = *ctx_.ports.pattern_load;
	Result r = handled();
	if (on) {
		if (const std::optional<std::string> file = selected_file()) {
			load.preview(*file);
			r = popup(repaint_all(), String::STRING_FOR_PATTERN_PREVIEW);
		}
	}
	// The clip view sounds the pattern on PLAY's press and on its release.
	load.audition();
	return r;
}

void PatternLoadScene::delete_selected() {
	const std::optional<bind::ListingEntry> item = browse_.selected();
	if (ctx_.ports.card_actions == nullptr || !item.has_value() || item->folder) {
		return; // only a file is deleted
	}
	ctx_.ports.card_actions->remove_file(browse_.selected_path());
}

void PatternLoadScene::file_delete_done(std::string_view path, bind::FileDeleteOutcome outcome) {
	if (!is_open()) {
		return;
	}
	if (outcome != bind::FileDeleteOutcome::Removed) {
		return;
	}
	if (!browse_.selected_file_deleted(path)) {
		return;
	}
	// The neighbour is selected: the selection moved, as a turn moves it, and the list is redrawn on the next tick.
	ctx_.ports.pattern_load->scrolled();
	deleted_repaint_ = true;
}

// --- input ----------------------------------------------------------------------------------------

Result PatternLoadScene::favourite_press(uint8_t position) {
	const std::optional<std::string> file = selected_file();
	const browser::FavouritesRow::Press pressed = favourites_.press(position, shift_, file.value_or(std::string{}));
	Result r = favourites_.take_dirty() ? repaint_all() : handled();
	if (const auto* refused = std::get_if<browser::FavouritesRow::Refused>(&pressed)) {
		r = popup(r, refused->popup);
	}
	else if (const auto* recall = std::get_if<browser::FavouritesRow::Recall>(&pressed)) {
		// `setFileByFullPath`: list the favourite's folder and land on it.
		browse_.by_path(recall->path);
		(void)r.actions.try_push_back(Action{.kind = Action::Kind::RepaintAll});
	}
	return r;
}

Result PatternLoadScene::handle(const UiEvent& event, const UiContext& ctx) {
	shift_ = ctx.shift;
	bind::PatternLoad& load = *ctx_.ports.pattern_load;
	const bool button = event.kind == UiEvent::Kind::Button || event.kind == UiEvent::Kind::EncoderButton;
	if (button) {
		switch (event.button) {
		case ButtonId::Back:
			if (!event.on || holding_.has_value() || backspace_due_ms_.has_value() || browse_.busy()
			    || load.ui_mode_set()) {
				return handled();
			}
			// `LoadPatternUI::buttonAction`: in the pattern folder BACK undoes the visit and closes; deeper, it goes
			// up.
			if (browse_.current_dir() == d().default_dir || !browse_.up_level()) {
				return leave();
			}
			return repaint_all();
		case ButtonId::Play:
			return play(event.on);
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
				return popup(handled(), String::STRING_FOR_FOLDERS_CANNOT_BE_DELETED_ON_THE_DELUGE);
			}
			context_menu::context_menu_scene().open(ctx_);
			Result r = handled();
			(void)r.actions.try_push_back(Action{
			    .kind = Action::Kind::Push,
			    .id = SceneId{context_menu::kContextMenuSceneKind,
				              static_cast<uint16_t>(std::to_underlying(context_menu::DescriptorId::DeleteFile))}});
			return r;
		}
		case ButtonId::Load:
		case ButtonId::SelectEnc:
			if (browse_.busy()) {
				return handled();
			}
			// `Browser::mainButtonAction`: the press starts a hold, and a release before the long press enters; the
			// long press does nothing of this browser's own.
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
			// With SHIFT, `Browser::verticalEncoderAction` recolours the current favourite.
			Result r = handled();
			if (ctx.shift && favourites_.shown(true)) {
				if (const std::optional<deluge::l10n::String> recoloured = favourites_.recolour(event.delta)) {
					r = popup(r, *recoloured);
				}
				if (favourites_.take_dirty()) {
					(void)r.actions.try_push_back(Action{.kind = Action::Kind::RepaintAll});
				}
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
		// A sidebar pad leaves, undoing the visit as BACK in the pattern folder does.
		if (event.x >= kMuteColumn) {
			if (event.velocity > 0 && !holding_.has_value()) {
				return leave();
			}
			return handled();
		}
		return handled(); // the keyboard's pads are read by `render_grid`
	}
	return Result::unhandled();
}

// --- the tick -------------------------------------------------------------------------------------

Result PatternLoadScene::after_render() {
	// The lister moves the listing on; a folder that landed is applied below.
	browse_.advance();
	// A delete moved the selection between ticks; input waiting is kept for the next tick.
	if (std::exchange(deleted_repaint_, false)) {
		return repaint_all();
	}
	const deluge::ui::widgets::core::Response resp = std::exchange(resp_, {});
	const bool grid_pass = std::exchange(grid_pass_, false);

	// A read's end: the loader showed its error, or the clip has the pattern; the screen is redrawn either way.
	if (ctx_.ports.pattern_load->take_outcome().has_value()) {
		return repaint_all();
	}

	// A listing landed, or a refused one is retried.
	if (browse_.has_result()) {
		return answer(browse_.collect());
	}
	if (browse_.waiting()) {
		return {};
	}

	// The long press does nothing of its own: the hold just ends.
	if (hold_deadline_ms_.has_value() && static_cast<int32_t>(last_render_ms_ - *hold_deadline_ms_) >= 0) {
		hold_deadline_ms_.reset();
		holding_.reset();
		return {};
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

std::optional<uint32_t> PatternLoadScene::next_timer() const {
	if (!is_open()) {
		return std::nullopt;
	}
	// A read's end is looked for on every tick while one is out: it may end at any.
	if (ctx_.ports.pattern_load->in_flight() || deleted_repaint_) {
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

void PatternLoadScene::render_oled(SurfaceRole /*role*/, deluge::ui::widgets::oled::OledFrame& f) {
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

deluge::ui::views::grid::KeyboardPads PatternLoadScene::present_keys() const {
	// The keys are always up in this browser.
	return {.layout = layout_, .home_row = deluge::ui::widgets::grid::kTextKeyboardHomeRow, .dark = false};
}

void PatternLoadScene::render_grid(deluge::ui::widgets::grid::GridFrame& f) {
	if (!browse_.shown()) {
		return; // the screen beneath shows until the first folder lands
	}
	grid_pass_ = true;
	last_render_ms_ = f.now_ms();
	resp_ = deluge::ui::views::grid::keyboard(f, present_keys(), kb_);
	favourites_.render(f, true);
	if (backspace_due_ms_.has_value()) {
		const int32_t due = static_cast<int32_t>(*backspace_due_ms_ - last_render_ms_);
		f.gate().request_repaint_after(static_cast<uint32_t>(due > 0 ? due : 0), last_render_ms_);
	}
}

void PatternLoadScene::leds(deluge::ui::widgets::core::LedFrame& f) {
	// `QwertyUI::opened`'s BACK and `LoadUI::focusRegained`'s LOAD blinking; SAVE off.
	if (std::exchange(back_blink_restart_, false)) {
		f.restart(deluge::ui::widgets::core::BlinkRate::Normal);
	}
	using deluge::ui::widgets::core::LedId;
	using deluge::ui::widgets::core::LedState;
	const auto shared = LedState::shared(deluge::ui::widgets::core::BlinkRate::Normal);
	(void)f.set(static_cast<LedId>(ButtonId::Back), shared);
	(void)f.set(static_cast<LedId>(ButtonId::Load), shared);
	(void)f.set(static_cast<LedId>(ButtonId::Save), LedState{LedState::Kind::Off, 0, 0});
}

PatternLoadScene& pattern_load_scene() {
	static PatternLoadScene scene;
	return scene;
}

} // namespace deluge::ui::scenes::pattern_load
