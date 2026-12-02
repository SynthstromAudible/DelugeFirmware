#include "ui/scenes/session/session_scene.h"

#include "base/notify/notice_queue.h"
#include "gui/l10n/strings.h"
#include "project/track_kind.h"
#include "ui/scenes/context_menu/context_menu_scene.h"
#include "ui/scenes/menu/context.h"
#include "ui/scenes/services/midi_learn.h"
#include "ui/views/grid/session_rows.h"
#include "ui/views/oled/session_main.h"
#include "ui/widgets/core/led_frame.h"

#include <algorithm>
#include <format>
#include <string>

namespace deluge::ui::scenes::session {

namespace {

using shell::ButtonId;
using shell::Result;
using shell::UiContext;
using shell::UiEvent;

[[nodiscard]] Result handled() {
	Result r;
	r.handled = true;
	return r;
}

[[nodiscard]] Result repaint() {
	Result r = handled();
	(void)r.actions.push_back(shell::Action{.kind = shell::Action::Kind::RepaintAll});
	return r;
}

[[nodiscard]] std::optional<project::TrackKind> type_button_kind(ButtonId b) {
	switch (b) {
	case ButtonId::Synth:
		return project::TrackKind::SYNTH;
	case ButtonId::Kit:
		return project::TrackKind::KIT;
	case ButtonId::Midi:
		return project::TrackKind::MIDI_OUT;
	case ButtonId::Cv:
		return project::TrackKind::CV;
	default:
		return std::nullopt;
	}
}

} // namespace

void SessionScene::open(const project::Song* model) {
	model_ = model;
}

void SessionScene::reset() {
	launch_.release_all();
	held_.reset();
	x_enc_held_ = false;
	record_held_ = false;
	session_held_ = false;
	session_used_ = false;
	grid_first_.reset();
	grid_second_.reset();
	grid_mode_ = widgets::grid::GridMode::Edit;
	grid_mode_selected_ = widgets::grid::GridMode::Edit;
	grid_mode_used_ = false;
	pulse_clip_.reset();
	pulse_colour_ = RGB{};
	pulse_progress_ = 0;
	pulse_forward_ = false;
	learning_from_menu_ = false;
	selected_macro_ = -1;
	macro_pads_held_ = {};
}

bool SessionScene::on_enter(const shell::SceneId& /*id*/) {
	reset();
	name_scroll_ = {};
	info_scroll_ = {};
	return true;
}

std::optional<bind::SessionClipFact> SessionScene::clip_on_row(uint8_t y) const {
	const bind::SessionFacts* f = facts();
	if (f == nullptr) {
		return std::nullopt;
	}
	const auto clips = f->clips();
	const int32_t index = y + f->rows_scroll();
	if (index < 0 || index >= std::ssize(clips)) {
		return std::nullopt;
	}
	return clips[index];
}

services::ClipLaunch::Around SessionScene::around() const {
	return services::ClipLaunch::Around{.clip_held = held_.has_value()};
}

void SessionScene::hold(const HeldClip& held) {
	held_ = held;
	if (edits() != nullptr) {
		edits()->focus_clip(held.clip);
	}
}

void SessionScene::end_held_clip() {
	if (held_ && edits() != nullptr) {
		edits()->focus_clip(std::nullopt);
	}
	held_.reset();
}

bool SessionScene::idle() const {
	return !held_ && !launch_.held_section() && !launch_.status_held() && !launch_.arming_view() && !x_enc_held_
	       && !learning();
}

void SessionScene::enter_held_clip() {
	const project::ClipAddress clip = held_->clip;
	// The hold becomes the way in: the knobs stay on the clip (legacy's release leaves `clipPressEnded` unrun).
	held_.reset();
	if (const bind::SessionFacts* f = facts(); f != nullptr && f->screen().recording_arrangement) {
		base::notify::notice_string(static_cast<uint16_t>(l10n::String::STRING_FOR_RECORDING_TO_ARRANGEMENT));
		if (edits() != nullptr) {
			edits()->focus_clip(std::nullopt);
		}
		return;
	}
	if (bind::RootViews* views = root_views(); views != nullptr) {
		views->to_clip_view(clip);
	}
}

Result SessionScene::handle(const UiEvent& event, const UiContext& ctx) {
	now_ms_ = ctx.now_ms;
	// Learn starts only from no mode, or over itself (`View::startMIDILearn`'s guard).
	if (learn_ != nullptr) {
		learn_->set_other_mode_active(!idle());
	}
	switch (event.kind) {
	case UiEvent::Kind::Pad:
		return pad(event.x, event.y, event.on, ctx);
	case UiEvent::Kind::Button:
	case UiEvent::Kind::EncoderButton:
		return button(event, ctx);
	case UiEvent::Kind::Encoder:
		return turn(event, ctx);
	default:
		return Result::unhandled();
	}
}

Result SessionScene::pad(uint8_t x, uint8_t y, bool on, const UiContext& ctx) {
	if (const bind::SessionFacts* f = facts(); f != nullptr && f->grid_layout()) {
		return grid_pad(x, y, on, ctx);
	}
	if (learning()) {
		return learn_rows_pad(x, y, on);
	}
	if (x < kMainColumns) {
		return main_pad(x, y, on, ctx);
	}
	const bind::SessionFacts* f = facts();
	bind::LaunchActions* launch = ports_ != nullptr ? ports_->launch : nullptr;
	if (f == nullptr || launch == nullptr) {
		return handled();
	}
	// While the arrangement plays, a sidebar press with nothing held hands playback to the session.
	if (f->arrangement_playing()) {
		if (on && !held_ && !launch_.held_section() && !launch_.status_held()) {
			launch->switch_to_session();
		}
		return repaint();
	}
	const std::optional<bind::SessionClipFact> clip = clip_on_row(y);
	// A pending overdub's sidebar pad, pressed with nothing held, removes it.
	if (clip && clip->pending_overdub) {
		if (on && !held_ && !launch_.held_section() && !launch_.status_held() && !launch_.arming_view()
		    && edits() != nullptr) {
			(void)edits()->remove_clip(clip->clip);
		}
		return repaint();
	}
	if (x == kStatusColumn) {
		if (clip) {
			(void)launch_.status_pad(clip->clip, on, ctx, around());
			if (on && held_) {
				held_->release_acts = false;
			}
		}
		return repaint();
	}
	// The section column. RECORD held (and nothing else, or the arming view up) makes a pending overdub that layers.
	if (on && ctx.held.has(ButtonId::Record) && !held_ && !launch_.held_section() && !launch_.status_held()) {
		if (const std::optional<bind::SessionClipFact> above = clip_on_row(static_cast<uint8_t>(y + 1));
		    above && edits() != nullptr && f->session_playing()) {
			if (edits()->pending_overdub(above->clip, y + f->rows_scroll() + 1, true)) {
				launch_.end_arming_view();
			}
		}
		return repaint();
	}
	if (clip) {
		(void)launch_.section_pad(clip->section, clip->clip, on, ctx, around());
		if (on && held_) {
			held_->release_acts = false;
		}
	}
	return repaint();
}

Result SessionScene::main_pad(uint8_t x, uint8_t y, bool on, const UiContext& ctx) {
	bind::SessionEdits* const e = edits();
	const bind::SessionFacts* const f = facts();
	if (e == nullptr || f == nullptr) {
		return handled();
	}
	const std::optional<bind::SessionClipFact> clip = clip_on_row(y);
	if (on) {
		const bool idle = !held_ && !launch_.held_section() && !launch_.status_held();
		// RECORD held, or the arming view up: a pending overdub below the clip above.
		if ((idle && ctx.held.has(ButtonId::Record)) || launch_.arming_view()) {
			if (const std::optional<bind::SessionClipFact> above = clip_on_row(static_cast<uint8_t>(y + 1));
			    above && f->session_playing()) {
				if (e->pending_overdub(above->clip, y + f->rows_scroll() + 1, false)) {
					launch_.end_arming_view();
				}
			}
			return repaint();
		}
		if (idle) {
			if (clip) {
				if (clip->pending_overdub) {
					(void)e->remove_clip(clip->clip);
					return repaint();
				}
				hold(HeldClip{.clip = clip->clip, .x = x, .y = y, .since_ms = ctx.now_ms, .with_shift = ctx.shift});
				return repaint();
			}
			// An empty row: a new clip of the kind the settings choose.
			const project::TrackKind kind = f->new_clip_kind(last_created_);
			if (const auto made = e->create_clip(kind, bind::ClipPlace{.row = y + f->rows_scroll()}); made) {
				last_created_ = kind;
				hold(HeldClip{.clip = *made, .x = x, .y = y, .since_ms = ctx.now_ms, .with_shift = ctx.shift});
			}
			return repaint();
		}
		// A clip held and another row pressed: the clip cloned there.
		if (held_ && held_->y != y && held_->release_acts) {
			(void)e->clone_clip(held_->clip, bind::ClipPlace{.row = y + f->rows_scroll()});
			end_held_clip();
		}
		return repaint();
	}
	// A tap on the held clip's column enters it (legacy reads only the column); the press's own pad let go later ends
	// the hold.
	if (held_ && x == held_->x && held_->release_acts && ctx.now_ms - held_->since_ms < kShortPressMs) {
		enter_held_clip();
		return repaint();
	}
	if (held_ && x == held_->x && y == held_->y) {
		end_held_clip();
		return repaint();
	}
	return handled();
}

Result SessionScene::button(const UiEvent& event, const UiContext& ctx) {
	const ButtonId b = event.button;
	const bool on = event.on;
	switch (b) {
	case ButtonId::Session:
		if (ctx.shift) {
			return Result::unhandled();
		}
		return session_button(on, ctx);
	case ButtonId::Clip:
		// The clip view of the current clip, from no mode, or from the grid with a clip held; not while the
		// arrangement records.
		if (on && root_views() != nullptr && facts() != nullptr && !facts()->screen().recording_arrangement
		    && (idle() || (held_ && facts()->grid_layout() && !launch_.status_held() && !launch_.held_section()))) {
			held_.reset();
			root_views()->to_clip_view(std::nullopt);
		}
		return handled();
	case ButtonId::Keyboard:
		if (on && idle() && root_views() != nullptr) {
			root_views()->to_performance();
		}
		return handled();
	case ButtonId::XEnc: {
		// The rows layout shows its zoom while X is held, nothing else held (legacy's `displayZoomLevel`), and takes
		// it down on the release; the grid has no zoom to show.
		const bool was_held = x_enc_held_;
		x_enc_held_ = on;
		const bind::SessionFacts* const f = facts();
		if (f != nullptr && !f->grid_layout()) {
			if (on && !held_ && !launch_.held_section() && !launch_.status_held() && !launch_.arming_view()) {
				base::notify::Notice n{.kind = base::notify::Notice::Kind::Text,
				                       .severity = base::notify::Notice::Severity::Warn};
				const std::string zoom = f->screen().zoom;
				std::copy_n(zoom.data(), std::min(zoom.size(), sizeof(n.text) - 1), n.text);
				(void)base::notify::notices().push(n);
			}
			else if (!on && was_held) {
				base::notify::notice_kind(base::notify::Notice::Kind::CancelPopup);
			}
		}
		return Result::unhandled();
	}
	case ButtonId::Record:
		record_held_ = on;
		if (launch_.record_button(on, ctx)) {
			return repaint();
		}
		return Result::unhandled();
	case ButtonId::SelectEnc:
		if (on && !ctx.shift) {
			return select_press(ctx);
		}
		return on ? Result::unhandled() : handled();
	case ButtonId::Save:
		if (on && held_ && edits() != nullptr) {
			const project::ClipAddress clip = held_->clip;
			end_held_clip();
			(void)edits()->remove_clip(clip);
			return repaint();
		}
		return Result::unhandled();
	default:
		break;
	}
	if (const std::optional<project::TrackKind> kind = type_button_kind(b); kind && held_) {
		if (on && !ctx.shift) {
			held_->release_acts = false;
			tracks_.type_button(held_->clip, *kind, ctx.held.has(ButtonId::Load));
		}
		return repaint();
	}
	return Result::unhandled();
}

Result SessionScene::session_button(bool on, const UiContext& ctx) {
	const bool was_held = session_held_;
	session_held_ = on;
	bind::SessionEdits* const e = edits();
	const bind::SessionFacts* const f = facts();
	if (e == nullptr || f == nullptr) {
		return handled();
	}
	if (on) {
		session_used_ = false;
		// RECORD held: the arrangement recorded, from stopped (playing, nothing happens, and the release still goes to
		// the arranger).
		if (ctx.held.has(ButtonId::Record)) {
			if (e->record_arrangement()) {
				session_used_ = true;
			}
			return repaint();
		}
		if (!held_ || launch_.status_held() || launch_.held_section()) {
			return handled();
		}
		if (f->screen().recording_arrangement) {
			base::notify::notice_string(static_cast<uint16_t>(l10n::String::STRING_FOR_RECORDING_TO_ARRANGEMENT));
			return handled();
		}
		// A clip held in the grid cannot go to the arrangement: its rows do not line up with the arranger's.
		if (f->grid_layout()) {
			base::notify::notice_string(static_cast<uint16_t>(l10n::String::STRING_FOR_IMPOSSIBLE_FROM_GRID));
			return handled();
		}
		// A clip held in the rows: its instance placed where the finger is, held there in the arranger.
		const HeldClip held = *held_;
		if (const auto placed = e->insert_into_arrangement(held.clip, held.x, held.y); placed) {
			held_.reset(); // the arranger holds it now, the knobs still on it
			session_held_ = false;
			if (root_views() != nullptr) {
				root_views()->to_arranger_holding(held.clip, held.x, held.y, *placed);
			}
		}
		return repaint();
	}
	// The release, nothing held and the press used for nothing: the arrangement record ends, or the arranger opens.
	if (was_held && !session_used_ && idle() && !grid_first_) {
		if (!e->end_arrangement_record() && root_views() != nullptr) {
			root_views()->to_arranger();
		}
		return repaint();
	}
	return handled();
}

Result SessionScene::select_press(const UiContext& /*ctx*/) {
	if (launch_.select_press()) {
		return repaint();
	}
	if (launch_.status_held()) {
		if (const std::optional<project::ClipAddress> clip = launch_.held_status_clip(); clip && ports_ != nullptr) {
			menu::MenuContext ctx{};
			ctx.ports = *ports_;
			ctx.model = model_;
			ctx.addresses.clip = *clip;
			context_menu::context_menu_scene().open(ctx);
			Result r = handled();
			(void)r.actions.push_back(
			    shell::Action{.kind = shell::Action::Kind::Push,
			                  .id = shell::SceneId{context_menu::kContextMenuSceneKind,
			                                       static_cast<uint16_t>(context_menu::DescriptorId::ClipSettings)}});
			return r;
		}
		return handled();
	}
	if (held_ && edits() != nullptr) {
		held_->release_acts = false;
		(void)edits()->convert_to_audio(held_->clip);
		return repaint();
	}
	// Nothing held: a queued launch is cancelled; with none, the song menu is the menu's own (unhandled here).
	if (const bind::SessionFacts* f = facts(); f != nullptr && f->launch_countdown() && ports_->launch != nullptr) {
		ports_->launch->cancel_arming();
		return repaint();
	}
	return Result::unhandled();
}

Result SessionScene::turn(const UiEvent& event, const UiContext& ctx) {
	const int8_t offset = static_cast<int8_t>(event.delta);
	switch (event.encoder) {
	case widgets::core::EncoderRole::Select:
		// Learn is a mode of its own: SELECT turns nothing under it.
		if (learning()) {
			return handled();
		}
		if (launch_.select_turn(offset)) {
			return repaint();
		}
		// SESSION held with no other mode up (no hold, no arming view, X not held): the other layout (legacy's
		// `selectLayout`, reached from `selectEncoderAction` in `UI_MODE_NONE` only), its name popped up.
		if (session_held_ && idle() && edits() != nullptr && facts() != nullptr) {
			session_used_ = true;
			grid_default_mode();
			if (!grid_first_ || !ctx.held_pads.test(grid_first_->x, grid_first_->y)) {
				grid_first_.reset();
			}
			grid_second_.reset();
			grid_mode_ = grid_mode_selected_;
			if (ctx.held_pads.test(kSectionColumn, widgets::grid::kLaunchModeRow)) {
				grid_mode_ = widgets::grid::GridMode::Launch;
			}
			else if (ctx.held_pads.test(kSectionColumn, widgets::grid::kEditModeRow)) {
				grid_mode_ = widgets::grid::GridMode::Edit;
			}
			const bool to_grid = !facts()->grid_layout();
			edits()->set_layout(to_grid);
			if (!to_grid) {
				pulse_clip_.reset(); // the rows have no pulse (legacy's `gridStopSelectedClipPulsing`)
			}
			base::notify::notice_text(to_grid ? "Grid" : "Rows");
			return repaint();
		}
		if (held_) {
			held_->release_acts = false;
			(void)tracks_.select_turn(held_->clip, offset);
			return repaint();
		}
		if (ports_ != nullptr && ports_->launch != nullptr) {
			ports_->launch->next_section_command(offset);
		}
		return repaint();
	case widgets::core::EncoderRole::Horizontal:
		if (const bind::SessionFacts* f = facts(); f != nullptr && f->grid_layout() && edits() != nullptr) {
			grid_end_press();
			edits()->scroll_grid(offset, 0);
			return repaint();
		}
		return Result::unhandled();
	case widgets::core::EncoderRole::Vertical: {
		bind::SessionEdits* const e = edits();
		const bind::SessionFacts* const f = facts();
		// Held LEARN holds the view still; the song menu's learn scrolls it.
		if (learning() && !learning_from_menu_) {
			return handled();
		}
		if (f != nullptr && f->grid_layout() && e != nullptr) {
			// A held clip's track takes the colour (a hue step a detent with Y_ENC held); otherwise the grid scrolls.
			if (held_ && grid_first_) {
				if (const std::optional<uint32_t> track = grid_track_at(grid_first_->x)) {
					tracks_.colour_turn(*track, offset, ctx.held.has(ButtonId::YEnc));
				}
				return repaint();
			}
			grid_end_press();
			e->scroll_grid(0, offset);
			return repaint();
		}
		if (e == nullptr || f == nullptr || launch_.held_section() || launch_.status_held()) {
			return handled();
		}
		if (held_ && (ctx.shift || held_->with_shift)) {
			e->shift_clip_colour(held_->clip, offset);
			return repaint();
		}
		const int32_t scroll = f->rows_scroll();
		const int32_t count = static_cast<int32_t>(f->clips().size());
		const int32_t direction = offset > 0 ? 1 : -1;
		if ((direction == 1 && scroll >= count - 1) || (direction == -1 && scroll <= 1 - kRows)) {
			return handled();
		}
		if (held_) {
			// The held clip is dragged along with the scroll, staying under the finger.
			held_->release_acts = false;
			if (!e->move_clip(held_->clip, static_cast<int8_t>(direction))) {
				return handled();
			}
		}
		e->set_rows_scroll(scroll + direction);
		return repaint();
	}
	default:
		return Result::unhandled();
	}
}

std::optional<uint32_t> SessionScene::next_timer() const {
	std::optional<uint32_t> due = launch_.next_due_ms();
	if (held_ && pulse_clip_ && facts() != nullptr && facts()->grid_layout()) {
		due = due ? std::min(*due, pulse_due_ms_) : pulse_due_ms_;
	}
	if (!due) {
		return std::nullopt;
	}
	const int32_t in = static_cast<int32_t>(*due - now_ms_);
	return static_cast<uint32_t>(std::max(in, 0));
}

void SessionScene::tick(uint32_t dt_ms) {
	now_ms_ += dt_ms;
	(void)launch_.tick(now_ms_, record_held_);
	while (held_ && pulse_clip_ && static_cast<int32_t>(now_ms_ - pulse_due_ms_) >= 0) {
		pulse_step();
		pulse_due_ms_ += 50;
	}
}

void SessionScene::leds(widgets::core::LedFrame& frame) {
	(void)frame.set(static_cast<widgets::core::LedId>(ButtonId::Session),
	                widgets::core::LedState{widgets::core::LedState::Kind::On, 0, 0});
}

bool SessionScene::claims_live_pad(uint8_t x, uint8_t /*y*/) const {
	// The grid's launch pads, and its section column, launch at the press; in the rows layout, the status and section
	// columns.
	if (const bind::SessionFacts* f = facts(); f != nullptr && f->grid_layout()) {
		return x == kStatusColumn || (x < kMainColumns && grid_mode_ == widgets::grid::GridMode::Launch);
	}
	return x == kStatusColumn || x == kSectionColumn;
}

widgets::grid::GreyoutMask SessionScene::greyout_mask() const {
	const bind::SessionFacts* const f = facts();
	if (f == nullptr) {
		return {};
	}
	if (launch_.arming_view()) {
		widgets::grid::GreyoutMask mask{.cols = 0xFFFFFFFDu, .rows = 0};
		for (uint8_t y = 0; y < kRows; ++y) {
			if (const std::optional<bind::SessionClipFact> clip = clip_on_row(y); clip && !clip->armed_for_recording) {
				mask.rows |= 1u << y;
			}
		}
		return mask;
	}
	if (f->arrangement_playing()) {
		return {.cols = 0b11u, .rows = 0};
	}
	return {};
}

SessionScene& session_scene() {
	static SessionScene scene;
	return scene;
}

} // namespace deluge::ui::scenes::session
