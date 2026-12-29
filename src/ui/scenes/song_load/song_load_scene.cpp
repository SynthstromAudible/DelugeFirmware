#include "ui/scenes/song_load/song_load_scene.h"
#include "base/notify/dirty_set.h"
#include "ui/scenes/bind/ports/card_actions.h"

#include "base/error.h"
#include "base/notify/notice_queue.h"
#include "gui/l10n/strings.h"
#include "project/device_settings.h"
#include "ui/scenes/bind/device_reader.h"
#include "ui/scenes/bind/ports/indicators.h"
#include "ui/scenes/bind/ports/lister.h"
#include "ui/scenes/bind/ports/song_load.h"
#include "ui/scenes/bind/ports/song_preview.h"
#include "ui/scenes/bind/ports/song_save.h"
#include "ui/scenes/browser/core/file_browse.h"
#include "ui/scenes/context_menu/context_menu_scene.h"
#include "ui/shell/profile.h"
#include "ui/shell/scene.h"
#include "ui/views/grid/keyboard.h"
#include "ui/views/grid/pad_image.h"
#include "ui/views/oled/browser.h"
#include "ui/widgets/core/blink.h"
#include "ui/widgets/core/input.h"
#include "ui/widgets/core/led_frame.h"
#include "ui/widgets/core/metrics.h"
#include "ui/widgets/grid/frame.h"
#include "ui/widgets/grid/keyboard.h"
#include "ui/widgets/grid/scroll_transition.h"
#include "ui/widgets/grid/vertical_transition.h"
#include "ui/widgets/oled/frame.h"
#include "ui/widgets/oled/text_edit.h"

import std.compat;

import deluge.ui.gfx.grid.pad_grid;
import deluge.ui.gfx.oled.icons;

namespace deluge::ui::scenes::song_load {

using deluge::ui::shell::Action;
using deluge::ui::shell::ButtonId;
using deluge::ui::shell::Result;
using deluge::ui::shell::SceneId;
using deluge::ui::shell::SurfaceRole;
using deluge::ui::shell::UiContext;
using deluge::ui::shell::UiEvent;
using deluge::ui::widgets::core::kFlashTime;

namespace {

/// `LoadSongUI::LoadSongUI`'s title.
constexpr std::string_view kTitle = "Load song";
constexpr std::string_view kDefaultDir = "SONGS";
/// `LoadSongUI`'s `filePrefix`: the slots SHIFT steps through on the select encoder.
constexpr std::string_view kSlotPrefix = "SONG";
/// How often the browser is woken while a listing, a preview or a stage is out.
constexpr uint32_t kPollMs = browser::kListingPollMs;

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

/// @return What @p f shows now, every pad of the whole grid.
gfx::grid::PadGrid peek_all(const widgets::grid::GridFrame& f) {
	gfx::grid::PadGrid g{gfx::grid::kDelugeGrid};
	const int32_t rows = std::min<int32_t>(f.bounds().h, gfx::grid::kDelugeGrid.rows);
	const int32_t cols = std::min<int32_t>(f.bounds().w, gfx::grid::kDelugeGrid.cols());
	for (int32_t y = 0; y < rows; y++) {
		for (int32_t x = 0; x < cols; x++) {
			g.set(static_cast<uint8_t>(x), static_cast<uint8_t>(y), f.peek(x, y));
		}
	}
	return g;
}

/// @return @p pads as a grid image.
gfx::grid::PadGrid grid_of(const bind::PreviewPads& pads) {
	gfx::grid::PadGrid g{gfx::grid::kDelugeGrid};
	for (size_t y = 0; y < pads.size(); ++y) {
		for (size_t x = 0; x < pads[y].size(); ++x) {
			const bind::PreviewPad& p = pads[y][x];
			g.set(static_cast<uint8_t>(x), static_cast<uint8_t>(y), gfx::Color{.r = p.r, .g = p.g, .b = p.b});
		}
	}
	return g;
}

} // namespace

// --- entering and leaving -------------------------------------------------------------------------

bool SongLoadScene::on_enter(const SceneId& /*id*/) {
	if (ctx_.ports.song_load == nullptr || ctx_.ports.song_preview == nullptr || ctx_.ports.song_save == nullptr
	    || ctx_.ports.lister == nullptr) {
		ctx_ = {};
		return false;
	}
	// `LoadSongUI::opened`: the keys hidden and not always up, whatever the last visit left.
	keys_visible_ = false;
	keys_always_visible_ = false;
	keys_drawn_ = false;
	keyboard_led_touched_ = false;
	recall_pending_ = false;
	preview_ = gfx::grid::PadGrid{gfx::grid::kDelugeGrid};
	preview_slide_.reset();
	vertical_ = {};
	horizontal_ = {};
	last_pads_.reset();
	kb_ = {};
	resp_ = {};
	reveal_press_.reset();
	grid_pass_ = false;
	backspace_due_ms_.reset();
	cursor_blink_ = {};
	row_scroll_ = {};
	back_blink_restart_ = true;
	layout_ = bind::read_device<deluge::ui::widgets::grid::KeyboardLayoutKind>(
	    ctx_.ports.device, project::device_path::kTextKeyboardLayout);

	// The song's own folder, landing on the song's own file. The song's name and folder are the saver's to tell.
	const bind::SongSave& song = *ctx_.ports.song_save;
	std::string dir{song.song_dir()};
	if (dir.empty()) {
		dir = kDefaultDir;
	}
	std::string name{song.song_name()};
	if (!name.empty()) {
		name.append(song.song_extension());
	}
	favourites_.open(ctx_.ports.favourites, ctx_.ports.device, "SONG");
	browse_.set_lister(ctx_.ports.lister);
	browse_.begin({.kinds = bind::FileKinds::XML, .slot_prefix = kSlotPrefix});
	browse_.open(std::move(dir), std::move(name), std::string{kDefaultDir});
	// `LoadSongUI::opened`'s `clearTickSquares`: the playhead goes from the pads with the root's animation.
	if (bind::Indicators* i = ctx_.ports.indicators) {
		i->clear_tick_squares();
	}
	// The root's pads slide down out of view as the browser opens (`setupScroll(1, ...)`).
	state_ = State::Opening;
	vertical_due_ = true;
	return true;
}

void SongLoadScene::on_model_changed(const base::notify::DirtySet& dirty) {
	if (dirty.has(base::notify::Dirty::FavouritesBank)) {
		favourites_.changed();
	}
}

void SongLoadScene::on_exit() {
	favourites_.close();
	browse_.end();
	browse_.select_none();
	if (ctx_.ports.song_preview != nullptr) {
		ctx_.ports.song_preview->request({}); // `cancelPreview`
	}
	ctx_ = menu::MenuContext{};
	backspace_due_ms_.reset();
}

void SongLoadScene::leave() {
	if (ctx_.ports.song_preview != nullptr) {
		ctx_.ports.song_preview->request({});
	}
	preview_slide_.reset();
	horizontal_ = {};
	state_ = State::Leaving;
	vertical_due_ = true;
}

Result SongLoadScene::close() {
	Result r;
	r.handled = true;
	(void)r.actions.try_push_back(Action{.kind = Action::Kind::Remove, .pop_to = context_menu::kContextMenuSceneKind});
	(void)r.actions.try_push_back(Action{.kind = Action::Kind::Remove, .pop_to = kSongLoadSceneKind});
	return r;
}

// --- the listing, the preview and the load ---------------------------------------------------------

void SongLoadScene::preview_selected(int8_t direction) {
	const std::optional<bind::ListingEntry> item = browse_.selected();
	const bool file = item.has_value() && !item->folder;
	if (direction != 0 && !keys_always_visible_) {
		// `currentFileChanged`: the keys go, and the pads slide out the way the selection went while the preview is
		// read.
		keys_visible_ = false;
		keys_drawn_ = false;
		if (last_pads_.has_value()) {
			(void)widgets::grid::begin_scroll(horizontal_, *last_pads_, direction, last_render_ms_);
		}
		preview_ = gfx::grid::PadGrid{gfx::grid::kDelugeGrid};
		// A folder has no preview to read (`drawSongPreview` leaves the pads dark): the slide out is all there is.
		if (file) {
			preview_slide_ = direction;
		}
		else {
			preview_slide_.reset();
		}
	}
	ctx_.ports.song_preview->request(file ? browse_.selected_path() : std::string{});
}

Result SongLoadScene::answer(const browser::Browsed& b) {
	switch (b.event) {
	case browser::BrowseEvent::ListFailed:
		return close();
	case browser::BrowseEvent::Arrived:
		// `LoadSongUI::folderContentsReady`: the preview is drawn over the keys, with no slide, however the browser
		// came into the folder; a favourite's recall then slides it in as a move up would (`setFileByFullPath`'s
		// `currentFileChanged(1)`).
		if (!keys_always_visible_) {
			keys_visible_ = false;
			keys_drawn_ = false;
		}
		preview_selected(std::exchange(recall_pending_, false) ? 1 : 0);
		break;
	case browser::BrowseEvent::Moved:
		preview_selected(b.direction);
		break;
	case browser::BrowseEvent::Predicted:
		// `LoadSongUI::currentFileChanged(0)` does nothing: typing onto a song asks for no preview.
	case browser::BrowseEvent::None:
	case browser::BrowseEvent::Repaint:
		break;
	}
	return repaint_all();
}

Result SongLoadScene::enter_key_press() {
	const std::optional<bind::ListingEntry> item = browse_.selected();
	if (!item.has_value()) {
		// `LoadSongUI::performLoad` with no file: the OLED's "file not found".
		base::notify::notice_error_code(static_cast<int16_t>(Error::FILE_NOT_FOUND));
		return handled();
	}
	if (item->folder) {
		browse_.into_folder(item->name);
		return repaint_all();
	}
	// `LoadSongUI::enterKeyPress`: the load begins on the press, and the preview still being read is dropped.
	ctx_.ports.song_preview->request({});
	if (ctx_.ports.song_load->begin(browse_.selected_path()).has_value()) {
		state_ = State::Staging;
	}
	return repaint_all();
}

// --- input ----------------------------------------------------------------------------------------

Result SongLoadScene::favourite_press(uint8_t position) {
	const std::optional<bind::ListingEntry> item = browse_.selected();
	const std::string file = item.has_value() && !item->folder ? browse_.selected_path() : std::string{};
	const browser::FavouritesRow::Press pressed = favourites_.press(position, shift_, file);
	Result r = favourites_.take_dirty() ? repaint_all() : handled();
	if (const auto* refused = std::get_if<browser::FavouritesRow::Refused>(&pressed)) {
		(void)r.actions.try_push_back(
		    Action{.kind = Action::Kind::Popup,
			       .surface = SurfaceRole::Main,
			       .popup_string = static_cast<uint16_t>(std::to_underlying(refused->popup))});
	}
	else if (const auto* recall = std::get_if<browser::FavouritesRow::Recall>(&pressed)) {
		// `setFileByFullPath`: list the favourite's folder and land on it.
		recall_pending_ = true;
		browse_.by_path(recall->path);
		(void)r.actions.try_push_back(Action{.kind = Action::Kind::RepaintAll});
	}
	return r;
}

void SongLoadScene::delete_selected() {
	const std::optional<bind::ListingEntry> item = browse_.selected();
	if (ctx_.ports.card_actions == nullptr || !item.has_value() || item->folder) {
		return; // only a file is deleted
	}
	ctx_.ports.card_actions->remove_file(browse_.selected_path());
}

void SongLoadScene::file_delete_done(std::string_view path, bind::FileDeleteOutcome outcome) {
	if (!is_open()) {
		return;
	}
	if (outcome != bind::FileDeleteOutcome::Removed) {
		return;
	}
	(void)browse_.selected_file_deleted(path);
}

Result SongLoadScene::handle(const UiEvent& event, const UiContext& ctx) {
	shift_ = ctx.shift;
	const bool button = event.kind == UiEvent::Kind::Button || event.kind == UiEvent::Kind::EncoderButton;
	if (state_ == State::Staging) {
		// Only BACK, which drops a load still staging (`LoadSongUI::cancelLoad`).
		if (button && event.button == ButtonId::Back && event.on) {
			ctx_.ports.song_load->cancel();
		}
		return handled();
	}
	if (state_ != State::Browsing || browse_.busy()) {
		return handled();
	}
	if (button) {
		if (!event.on) {
			return handled(); // LOAD's and Select's releases are the loader's
		}
		switch (event.button) {
		case ButtonId::Back:
			// `Browser::buttonAction` takes BACK only with no UI mode: no slide running.
			if (scrolling()) {
				return handled();
			}
			if (!browse_.up_level()) {
				leave();
			}
			return repaint_all();
		case ButtonId::Keyboard:
			// `LoadSongUI::buttonAction`'s KEYBOARD: the keys always up, or not.
			keys_always_visible_ = !keys_always_visible_;
			keys_visible_ = keys_always_visible_;
			keyboard_led_touched_ = true;
			return repaint_all();
		case ButtonId::Save: {
			// `Browser::buttonAction`'s Shift+SAVE: a file is offered for deletion, a folder is refused.
			if (!ctx.shift) {
				return Result::unhandled();
			}
			const std::optional<bind::ListingEntry> item = browse_.selected();
			if (scrolling() || !item.has_value()) {
				return handled();
			}
			Result r = handled();
			if (item->folder) {
				(void)r.actions.try_push_back(
				    Action{.kind = Action::Kind::Popup,
					       .surface = SurfaceRole::Main,
					       .popup_string = static_cast<uint16_t>(
				               deluge::l10n::String::STRING_FOR_FOLDERS_CANNOT_BE_DELETED_ON_THE_DELUGE)});
				return r;
			}
			context_menu::context_menu_scene().open(ctx_);
			(void)r.actions.try_push_back(Action{
			    .kind = Action::Kind::Push,
			    .id = SceneId{context_menu::kContextMenuSceneKind,
				              static_cast<uint16_t>(std::to_underlying(context_menu::DescriptorId::DeleteFile))}});
			return r;
		}
		case ButtonId::Load:
		case ButtonId::SelectEnc:
			// On the press, with no scroll running: the load waits on the release to arm.
			if (scrolling()) {
				return handled();
			}
			return enter_key_press();
		default:
			return Result::unhandled();
		}
	}
	if (event.kind == UiEvent::Kind::Encoder) {
		switch (event.encoder) {
		case deluge::ui::widgets::core::EncoderRole::Select:
			// `LoadSongUI::selectEncoderAction`: also while a horizontal slide runs.
			if (vertical_.active) {
				return handled();
			}
			(void)answer(browse_.step(event.delta, ctx.shift));
			return repaint_all();
		case deluge::ui::widgets::core::EncoderRole::Vertical:
			// `LoadSongUI::verticalEncoderAction`: turned down with nothing else going on, the browser leaves; with
			// SHIFT, `Browser::verticalEncoderAction` recolours the current favourite.
			if (event.delta < 0 && !ctx.shift && !scrolling()) {
				leave();
				return repaint_all();
			}
			if (ctx.shift && favourites_.shown(keys_visible_)) {
				Result r = handled();
				if (const std::optional<deluge::l10n::String> popup = favourites_.recolour(event.delta)) {
					(void)r.actions.try_push_back(
					    Action{.kind = Action::Kind::Popup,
						       .surface = SurfaceRole::Main,
						       .popup_string = static_cast<uint16_t>(std::to_underlying(*popup))});
				}
				if (favourites_.take_dirty()) {
					(void)r.actions.try_push_back(Action{.kind = Action::Kind::RepaintAll});
				}
				return r;
			}
			return handled();
		case deluge::ui::widgets::core::EncoderRole::Horizontal: {
			Result r = handled();
			if (browse_.cursor_turn(event.delta)) {
				(void)r.actions.try_push_back(Action{.kind = Action::Kind::Repaint, .surface = SurfaceRole::Main});
			}
			return r;
		}
		default:
			return handled();
		}
	}
	if (event.kind == UiEvent::Kind::Pad) {
		return handled(); // read by `render_grid`
	}
	return Result::unhandled();
}

// --- the tick -------------------------------------------------------------------------------------

Result SongLoadScene::after_render() {
	// The lister moves the listing on; a folder that landed is applied below.
	browse_.advance();
	const deluge::ui::widgets::core::Response resp = std::exchange(resp_, {});
	const std::optional<deluge::ui::widgets::core::PadEvent> reveal = std::exchange(reveal_press_, std::nullopt);
	const bool grid_pass = std::exchange(grid_pass_, false);

	if (state_ == State::Leaving && !vertical_due_ && !vertical_.active) {
		return close();
	}
	if (state_ == State::Opening && !vertical_due_ && !vertical_.active) {
		state_ = State::Browsing;
	}
	if (state_ == State::Staging) {
		switch (ctx_.ports.song_load->state()) {
		case bind::LoadState::Staging:
		case bind::LoadState::Begun: // the loader takes every UI down, this one with it
			return {};
		case bind::LoadState::Idle:
			// Dropped or failed while staging (its error shown): back to browsing.
			(void)ctx_.ports.song_load->take_stage_failure();
			state_ = State::Browsing;
			return repaint_all();
		}
	}

	// The preview the selection asked for: shown, or slid in the way the selection went.
	if (const auto read = ctx_.ports.song_preview->take(); read.has_value()) {
		if (!read->has_value()) {
			base::notify::notice_error_code(read->error()); // the preview's file would not read
		}
		preview_ = read->has_value() ? grid_of(**read) : gfx::grid::PadGrid{gfx::grid::kDelugeGrid};
		if (vertical_.active && vertical_.to.has_value() && state_ == State::Opening) {
			*vertical_.to = preview_; // the opening slide brings it in
		}
		if (preview_slide_.has_value() && last_pads_.has_value() && !keys_always_visible_) {
			gfx::grid::PadGrid& to =
			    widgets::grid::begin_scroll(horizontal_, *last_pads_, *preview_slide_, last_render_ms_);
			to = preview_;
		}
		preview_slide_.reset();
		return repaint_all();
	}

	if (browse_.has_result()) {
		return answer(browse_.collect());
	}
	if (browse_.waiting() || state_ != State::Browsing || !grid_pass) {
		return {};
	}

	// The favourites and bank rows over the keys.
	const std::optional<uint8_t> favourite = favourites_.take_favourite_press();
	const std::optional<uint8_t> bank = favourites_.take_bank_press();
	if (favourite.has_value() && favourites_.shown(keys_visible_)) {
		return favourite_press(*favourite);
	}
	if (bank.has_value() && favourites_.banks_shown(keys_visible_)) {
		favourites_.select_bank(*bank);
		return repaint_all();
	}
	// A main pad with the keys hidden brings them up (`LoadSongUI::padAction`), and types what it is below the
	// favourites row.
	if (reveal.has_value() && !keys_visible_ && !scrolling()) {
		keys_visible_ = true;
		favourites_.changed();
		if (reveal->y >= favourites_.row()) {
			return repaint_all();
		}
		const char c = deluge::ui::widgets::grid::text_keyboard_char_at(
		    layout_, reveal->x, reveal->y, deluge::ui::widgets::grid::kTextKeyboardHomeRow, false);
		if (c != 0 && c != deluge::ui::widgets::grid::kTextKeyboardEnter
		    && c != deluge::ui::widgets::grid::kTextKeyboardBackspace) {
			(void)answer(browse_.type_char(c));
		}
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
	if (resp.index < 0 || backspace_due_ms_.has_value()) {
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

std::optional<uint32_t> SongLoadScene::next_timer() const {
	if (state_ == State::Staging || browse_.waiting()) {
		return kPollMs;
	}
	if (vertical_due_ || preview_slide_.has_value()) {
		return 0;
	}
	if (backspace_due_ms_.has_value()) {
		const int32_t in = static_cast<int32_t>(*backspace_due_ms_ - last_render_ms_);
		return in > 0 ? static_cast<uint32_t>(in) : 0;
	}
	// A preview being read is asked again each poll.
	return state_ == State::Browsing && ctx_.ports.song_preview->pending() ? std::optional<uint32_t>{kPollMs}
	                                                                       : std::nullopt;
}

// --- drawing --------------------------------------------------------------------------------------

void SongLoadScene::render_oled(SurfaceRole /*role*/, deluge::ui::widgets::oled::OledFrame& f) {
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
	if (browse_.waiting() || state_ == State::Staging) {
		f.gate().request_repaint_after(kPollMs, now);
	}
	browse_.set_visible_rows(
	    std::min(f.style.menu_rows < 1 ? 1 : f.style.menu_rows, static_cast<int32_t>(browser::kMaxBrowserRows)));
	std::array<deluge::ui::views::oled::BrowserRow, browser::kMaxBrowserRows> rows{};
	const deluge::ui::views::oled::BrowserList list =
	    browse_.present_rows(f.style, f.bounds().w, rows, kTitle, &gfx::oled::icons::browser_song, nullptr);
	for (const deluge::ui::views::oled::BrowserRow& row : list.rows) {
		if (row.selected && !row.scrolls) {
			row_scroll_ = {};
		}
	}
	deluge::ui::views::oled::browser_list(f, list, edit, row_scroll_);
}

deluge::ui::views::grid::KeyboardPads SongLoadScene::present_keys() const {
	return {.layout = layout_, .home_row = deluge::ui::widgets::grid::kTextKeyboardHomeRow, .dark = false};
}

void SongLoadScene::render_grid(deluge::ui::widgets::grid::GridFrame& f) {
	if (!browse_.shown()) {
		return; // the screen beneath shows until the first folder lands
	}
	grid_pass_ = true;
	last_render_ms_ = f.now_ms();
	if (std::exchange(vertical_due_, false)) {
		// What the frame holds before this scene paints is the root beneath.
		const gfx::grid::PadGrid root = peek_all(f);
		if (state_ == State::Leaving) {
			gfx::grid::PadGrid& to =
			    widgets::grid::begin_vertical(vertical_, last_pads_.value_or(root), -1, last_render_ms_);
			to = root;
		}
		else {
			gfx::grid::PadGrid& to = widgets::grid::begin_vertical(vertical_, root, 1, last_render_ms_);
			to = preview_;
		}
	}
	if (widgets::grid::vertical_transition(f, vertical_)) {
		return;
	}
	if (state_ == State::Leaving) {
		return; // the root shows: the browser is closing
	}
	if (widgets::grid::scroll_transition(f, horizontal_)) {
		last_pads_ = peek_all(f);
		return;
	}
	if (keys_visible_ || keys_drawn_) {
		// The keys take the main pads; the sidebar keeps the preview's, as `QwertyUI::drawKeys` leaves it.
		deluge::ui::views::grid::grid_image(f, preview_);
		resp_ = deluge::ui::views::grid::keyboard(f, present_keys(), kb_);
		favourites_.render(f, keys_visible_);
		keys_drawn_ = true;
		if (!keys_visible_) {
			// Drawn but hidden: a pad brings them up rather than typing.
			resp_ = {};
			reveal_press_ = f.first_press_in(
			    deluge::ui::gfx::grid::Rect{0, 0, gfx::grid::kDelugeGrid.main_cols, gfx::grid::kDelugeGrid.rows});
		}
	}
	else {
		deluge::ui::views::grid::grid_image(f, preview_);
		reveal_press_ = f.first_press_in(
		    deluge::ui::gfx::grid::Rect{0, 0, gfx::grid::kDelugeGrid.main_cols, gfx::grid::kDelugeGrid.rows});
	}
	if (backspace_due_ms_.has_value()) {
		const int32_t due = static_cast<int32_t>(*backspace_due_ms_ - last_render_ms_);
		f.gate().request_repaint_after(static_cast<uint32_t>(due > 0 ? due : 0), last_render_ms_);
	}
	last_pads_ = peek_all(f);
}

void SongLoadScene::leds(deluge::ui::widgets::core::LedFrame& f) {
	// `QwertyUI::opened`'s BACK and `LoadUI::focusRegained`'s LOAD, blinking together; SAVE off; and the view LEDs
	// `LoadSongUI::onBrowserOpened` turns off.
	if (std::exchange(back_blink_restart_, false)) {
		f.restart(deluge::ui::widgets::core::BlinkRate::Normal);
	}
	using deluge::ui::widgets::core::LedId;
	using deluge::ui::widgets::core::LedState;
	const auto shared = LedState::shared(deluge::ui::widgets::core::BlinkRate::Normal);
	const LedState off{LedState::Kind::Off, 0, 0};
	const LedState on{LedState::Kind::On, 0, 0};
	// A load under way has them out (`LoadSongUI::performLoad`).
	const LedState back_load = state_ == State::Staging ? off : shared;
	(void)f.set(static_cast<LedId>(ButtonId::Back), back_load);
	(void)f.set(static_cast<LedId>(ButtonId::Load), back_load);
	(void)f.set(static_cast<LedId>(ButtonId::Save), off);
	for (const ButtonId b : {ButtonId::Synth, ButtonId::Kit, ButtonId::Midi, ButtonId::CrossScreen, ButtonId::Clip,
	                         ButtonId::Session, ButtonId::Scale}) {
		(void)f.set(static_cast<LedId>(b), off);
	}
	if (keyboard_led_touched_) {
		(void)f.set(static_cast<LedId>(ButtonId::Keyboard), keys_always_visible_ ? on : off);
	}
}

SongLoadScene& song_load_scene() {
	static SongLoadScene scene;
	return scene;
}

} // namespace deluge::ui::scenes::song_load
