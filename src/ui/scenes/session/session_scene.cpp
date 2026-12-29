#include "ui/scenes/session/session_scene.h"
#include "project/topology/ids.h"
#include "ui/scenes/bind/ports/audio_facts.h"
#include "ui/scenes/bind/ports/clip_writes.h"
#include "ui/scenes/bind/ports/launch_actions.h"
#include "ui/scenes/bind/ports/ports.h"
#include "ui/scenes/bind/ports/preset_load.h"
#include "ui/scenes/bind/ports/root_steps.h"
#include "ui/scenes/bind/ports/root_views.h"
#include "ui/scenes/bind/ports/session_edits.h"
#include "ui/scenes/bind/ports/session_facts.h"
#include "ui/scenes/bind/ports/vu_meter.h"
#include "ui/scenes/root_scene.h"
#include "ui/shell/profile.h"
#include "ui/shell/profiles/deluge.h"
#include "ui/shell/scene.h"
#include "ui/widgets/core/input.h"
#include "ui/widgets/grid/effects.h"
#include "ui/widgets/grid/mode_column.h"

#include "base/notify/dirty_set.h"
#include "base/notify/notice_queue.h"
#include "gui/l10n/strings.h"
#include "project/song.h"
#include "project/track_kind.h"
#include "ui/scenes/context_menu/context_menu_scene.h"
#include "ui/scenes/menu/context.h"
#include "ui/scenes/services/global_controls.h"
#include "ui/scenes/services/midi_learn.h"
#include "ui/scenes/services/song_notices.h"
#include "ui/scenes/timeline/timeline.h"
#include "ui/widgets/core/led_frame.h"

import std.compat;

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
	(void)r.actions.try_push_back(shell::Action{.kind = shell::Action::Kind::RepaintAll});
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
	grid_mode_used_ = false;
	pulse_running_ = false;
	pulse_clip_.reset();
	pulse_colour_ = gfx::Color{};
	pulse_progress_ = 0;
	pulse_forward_ = false;
	learning_from_menu_ = false;
	type_led_clip_.reset();
	picker_.reset();
	pending_grid_track_.reset();
	pending_track_.reset();
	selected_macro_ = -1;
	macro_pads_held_ = {};
}

bool SessionScene::on_enter(const shell::SceneId& /*id*/) {
	reset();
	// `focusRegained`'s `selectLayout(0)`: the settings' default mode, or the one last selected (a member of the view a
	// visit elsewhere leaves alone), active.
	grid_default_mode();
	grid_mode_ = grid_mode_selected_;
	name_scroll_ = {};
	info_scroll_ = {};
	return true;
}

uint32_t SessionScene::rows_not_showing(std::optional<project::TrackId> track) const {
	uint32_t rows = 0xFFFFFFFFu;
	if (!track) {
		return rows; // a track with no name greys every row
	}
	for (uint8_t y = 0; y < kRows; ++y) {
		if (const std::optional<bind::SessionClipFact> c = clip_on_row(y);
		    c && c->output_id == std::to_underlying(*track)) {
			rows &= ~(1u << y);
		}
	}
	return rows;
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
	type_led_clip_ = held.clip;
	blink_restart_ = true; // `blinkLed` restarts the shared phase where it is called
	if (edits() != nullptr) {
		edits()->focus_clip(held.clip);
	}
}

void SessionScene::end_held_clip() {
	if (held_ && edits() != nullptr) {
		edits()->focus_clip(std::nullopt);
	}
	held_.reset();
	type_led_clip_.reset(); // `clipPressEnded`'s `setCentralLEDStates`
}

void SessionScene::on_resume() {
	// The pads' holds as well: their releases may have gone to the UI over the view.
	launch_.release_all();
	grid_end_press();
}

bool SessionScene::stem_export_running() const {
	const bind::AudioFacts* const audio = bind::port_of(ports_, &bind::Ports::audio);
	return audio != nullptr && audio->stem_export().value_or(bind::StemExportProgress{.running = false}).running;
}

bool SessionScene::idle() const {
	// LOAD or SAVE held are the global controls' modes, legacy's `UI_MODE_HOLDING_LOAD_BUTTON` and its twin.
	const bool controls_mode = controls_ != nullptr && (controls_->holding_load() || controls_->holding_save());
	// A record count-in and a stem export were modes of their own.
	return !held_ && !launch_.held_section() && !launch_.status_held() && !launch_.arming_view() && !x_enc_held_
	       && !learning() && !controls_mode && !picker_ && !pending_grid_track_ && !bind::engine_mode_active(ports_);
}

void SessionScene::land_pending_track() {
	// A grid new track's synth or kit, landed: a clip in its section on a track that was not there.
	if (pending_grid_track_ && facts() != nullptr) {
		for (const bind::SessionClipFact& c : facts()->clips()) {
			if (c.section == pending_grid_track_->section
			    && std::ranges::find(pending_grid_track_->tracks_before, c.output_id)
			           == pending_grid_track_->tracks_before.end()) {
				const PendingGridTrack p = *pending_grid_track_;
				pending_grid_track_.reset();
				last_created_ = p.kind;
				land_grid_track(c.clip, p.enter, p.shift, p.x, p.y);
				if (p.released) {
					grid_end_press();
				}
				break;
			}
		}
		// The load over and no clip of it (no preset the song leaves unused): nothing is made, and the press ends
		// (`createGridNewTrackClip`'s refusal).
		const bind::PresetLoad* const load = ports_ != nullptr ? ports_->preset_load : nullptr;
		if (pending_grid_track_ && (load == nullptr || !load->in_flight())) {
			pending_grid_track_.reset();
			grid_end_press();
		}
	}
	if (!pending_track_) {
		return;
	}
	// It lands at the session index pressed, clamped into the session (`completeNewTrack`): a clip there on a track
	// that was not there at the press. Until the load is over it may still come; once it is, nothing there means
	// nothing was made, and the press is forgotten (`completeNewTrack`'s refusal), whatever else the song gained.
	const bind::PresetLoad* const load = ports_ != nullptr ? ports_->preset_load : nullptr;
	const bool loading = load != nullptr && load->in_flight();
	const bind::SessionFacts* const f = facts();
	const std::vector<bind::SessionClipFact> clips = f != nullptr ? f->clips() : std::vector<bind::SessionClipFact>{};
	const size_t at = clips.empty() ? 0
	                                : std::clamp<size_t>(static_cast<size_t>(std::max(pending_track_->index, 0)), 0,
	                                                     clips.size() - 1);
	if (clips.empty()
	    || std::ranges::find(pending_track_->tracks_before, clips[at].output_id)
	           != pending_track_->tracks_before.end()) {
		if (!loading) {
			pending_track_.reset();
		}
		return;
	}
	const bind::SessionClipFact& candidate = clips[at];
	const std::optional<bind::SessionClipFact> clip = candidate;
	const PendingTrack press = *pending_track_;
	pending_track_.reset();
	last_created_ = press.kind;
	const int32_t landed_row = static_cast<int32_t>(at) - f->rows_scroll();
	if (press.down) {
		hold(HeldClip{.clip = clip->clip,
		              .x = press.x,
		              .y = press.y,
		              .row = landed_row,
		              .since_ms = now_ms_,
		              .with_shift = press.with_shift});
		return;
	}
	// Let go within a tap: what the press and its quick release would have done, onto an idle session only.
	if (press.tapped && idle()) {
		hold(HeldClip{.clip = clip->clip,
		              .x = press.x,
		              .y = press.y,
		              .row = landed_row,
		              .since_ms = now_ms_,
		              .with_shift = press.with_shift});
		enter_held_clip();
	}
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

RootFacts SessionScene::root_facts() const {
	const bind::SessionFacts* const f = facts();
	const bool transitioning = f != nullptr && f->transitioning();
	return {.mode = idle() && !transitioning ? RootMode::None : RootMode::Other,
	        .song_or_arranger = true,
	        .song_screen = true};
}

void SessionScene::root_focus_regained() {
	if (ports_ != nullptr && ports_->root_steps != nullptr) {
		ports_->root_steps->session_focus(held_.has_value());
	}
}

void SessionScene::root_frame() {
	if (ports_ != nullptr && ports_->root_steps != nullptr) {
		ports_->root_steps->session_frame();
	}
	bind::VuMeter* const vu = vu_port();
	if (const std::optional<std::pair<int32_t, int32_t>> rows = vu != nullptr ? vu->sample() : std::nullopt;
	    rows != vu_rows_) {
		vu_rows_ = rows;
		base::notify::raise(base::notify::Dirty::GridSidebar);
	}
}

Result SessionScene::handle(const UiEvent& event, const UiContext& ctx) {
	return dispatch(event, ctx);
}

Result SessionScene::dispatch(const UiEvent& event, const UiContext& ctx) {
	now_ms_ = ctx.now_ms;
	// A new track's preset landed since the last event: its clip is taken before this event reads the session.
	land_pending_track();
	// While a stem export runs only BACK acts, and it offers the export's cancel (`SessionView::buttonAction`'s first
	// arm and its BACK arm in `origin/main:src/deluge/gui/views/session_view.cpp`).
	if (const bool button = event.kind == UiEvent::Kind::Button || event.kind == UiEvent::Kind::EncoderButton;
	    button && stem_export_running()) {
		if (event.button == ButtonId::Back && event.on && root_views() != nullptr) {
			root_views()->open_stem_export_cancel();
		}
		return handled();
	}
	// Under the host's transition into a clip or back, nothing reaches the session (legacy's transition modes) but
	// the two arms legacy runs in any mode: X_ENC, and SESSION pressed with RECORD held (the arrangement record).
	if (const bind::SessionFacts* f = facts(); f != nullptr && f->transitioning()) {
		const bool button = event.kind == UiEvent::Kind::Button || event.kind == UiEvent::Kind::EncoderButton;
		const bool x_enc = button && event.button == ButtonId::XEnc;
		const bool record_session =
		    button && event.button == ButtonId::Session && event.on && !ctx.shift && ctx.held.has(ButtonId::Record);
		if (!x_enc && !record_session) {
			return handled();
		}
	}
	if (learn_ != nullptr) {
		learn_->set_other_mode_active(!idle());
	}
	if (picker_) {
		return picker_event(event, ctx);
	}
	// A grid new track's pad let go before its clip landed: the hold the landing enters ends.
	if (pending_grid_track_ && event.kind == UiEvent::Kind::Pad && !event.on && event.x == pending_grid_track_->x
	    && event.y == pending_grid_track_->y) {
		pending_grid_track_->released = true;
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
	// The sidebar shows the VU meter and the knobs are on level and pan: its pads do nothing.
	if (x >= kMainColumns && vu_port() != nullptr && vu_port()->takes_pads()) {
		return handled();
	}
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
	// A record count-in is a mode of its own: the status pads (`View::clipStatusPadAction`'s switch) and the section
	// pads (`SessionView::sectionPadAction`, from no mode) do nothing under it.
	if (bind::engine_mode_active(ports_)) {
		return handled();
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
		const bool idle = this->idle();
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
			// An empty row: a new clip of the kind the settings choose. A synth or kit lands when its preset has
			// been read, and takes this press then.
			const project::TrackKind kind = f->new_clip_kind(last_created_);
			const auto made = e->create_clip(kind, bind::ClipPlace{.row = y + f->rows_scroll()});
			if (made) {
				last_created_ = kind;
				hold(HeldClip{.clip = *made, .x = x, .y = y, .since_ms = ctx.now_ms, .with_shift = ctx.shift});
			}
			else if (made.error() == bind::EditRefusal::Pending) {
				PendingTrack press{.x = x,
				                   .y = y,
				                   .index = y + f->rows_scroll(),
				                   .since_ms = ctx.now_ms,
				                   .with_shift = ctx.shift,
				                   .kind = kind};
				for (const bind::SessionClipFact& c : f->clips()) {
					press.tracks_before.push_back(c.output_id);
				}
				pending_track_ = std::move(press);
			}
			return repaint();
		}
		// A clip held and another row pressed: the clip cloned there.
		if (held_ && held_->clip_row() != y && held_->release_acts) {
			(void)e->clone_clip(held_->clip, bind::ClipPlace{.row = y + f->rows_scroll()});
			end_held_clip();
		}
		return repaint();
	}
	// A pending synth or kit's pad let go: a tap, or a long press that leaves the clip unheld when it lands.
	if (pending_track_ && pending_track_->down && x == pending_track_->x && y == pending_track_->y) {
		pending_track_->down = false;
		pending_track_->tapped = ctx.now_ms - pending_track_->since_ms < kShortPressMs;
		return handled();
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
	case ButtonId::YEnc:
		// The root note and scale go up as a popup only where the session's screen does not show them already
		// (legacy's arm: never in the session view itself).
		if (ctx.shift) {
			return Result::unhandled();
		}
		return handled();
	case ButtonId::AffectEntire:
		// From no mode: the song's affect-entire flips, and the knobs take the song again.
		if (on && idle() && edits() != nullptr) {
			edits()->toggle_affect_entire();
		}
		return handled();
	case ButtonId::XEnc: {
		// The rows layout shows its zoom while X is held, nothing else held (legacy's `displayZoomLevel`), and takes
		// it down on the release; the grid has no zoom to show.
		const bool was_held = x_enc_held_;
		x_enc_held_ = on;
		const bind::SessionFacts* const f = facts();
		if (f != nullptr && !f->grid_layout()) {
			if (on && !held_ && !launch_.held_section() && !launch_.status_held() && !launch_.arming_view()
			    && !learning() && !f->transitioning()) {
				show_zoom();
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
			(void)edits()->delete_clip(clip);
			return repaint();
		}
		return Result::unhandled();
	default:
		break;
	}
	if (const std::optional<project::TrackKind> kind = type_button_kind(b); kind && held_) {
		if (on && !ctx.shift) {
			held_->release_acts = false;
			const bool browse = ctx.held.has(ButtonId::Load)
			                    && (*kind == project::TrackKind::SYNTH || *kind == project::TrackKind::KIT);
			tracks_.type_button(held_->clip, *kind, ctx.held.has(ButtonId::Load));
			if (browse) {
				// The preset browser opens over the view and takes the pad's release: the hold is over, as main's
				// clip press mode ends with the browser's open, the knobs left on the clip.
				held_.reset();
			}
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

Result SessionScene::open_clip_settings(project::ClipAddress clip) {
	if (ports_ == nullptr) {
		return handled();
	}
	// The popup up goes as the menu opens over it.
	base::notify::notice_kind(base::notify::Notice::Kind::CancelPopup);
	menu::MenuContext ctx{};
	ctx.ports = *ports_;
	ctx.model = model_;
	ctx.addresses.clip = clip;
	context_menu::context_menu_scene().open(ctx);
	Result r = handled();
	(void)r.actions.try_push_back(
	    shell::Action{.kind = shell::Action::Kind::Push,
		              .id = shell::SceneId{.kind = context_menu::kContextMenuSceneKind,
		                                   .arg = static_cast<uint16_t>(context_menu::DescriptorId::ClipSettings)}});
	return r;
}

Result SessionScene::select_press(const UiContext& /*ctx*/) {
	if (learning()) {
		return handled();
	}
	if (launch_.select_press()) {
		return repaint();
	}
	if (launch_.status_held()) {
		if (const std::optional<project::ClipAddress> clip = launch_.held_status_clip()) {
			return open_clip_settings(*clip);
		}
		return handled();
	}
	const bind::SessionFacts* const f = facts();
	if (held_ && edits() != nullptr && f != nullptr) {
		held_->release_acts = false;
		// The grid opens the held clip's settings; the rows convert an empty instrument clip to audio.
		if (f->grid_layout()) {
			return open_clip_settings(held_->clip);
		}
		// The new audio clip takes the hold (its track's name shows, its knobs on the encoders).
		if (const auto audio = edits()->convert_to_audio(held_->clip); audio) {
			held_->clip = *audio;
			edits()->focus_clip(*audio);
		}
		return repaint();
	}
	// Nothing held (from no mode): a queued launch is cancelled, and nothing else; with none queued, the song's menu
	// opens (main #5422).
	if (!idle()) {
		return handled();
	}
	if (f != nullptr && f->launch_countdown() && ports_->launch != nullptr) {
		ports_->launch->cancel_arming();
		return repaint();
	}
	if (root_views() != nullptr) {
		root_views()->open_song_menu();
	}
	return repaint();
}

void SessionScene::show_zoom() const {
	const bind::SessionFacts* const f = facts();
	if (f == nullptr) {
		return;
	}
	base::notify::Notice n{.kind = base::notify::Notice::Kind::Text, .persistent = true};
	const std::string zoom = f->screen().zoom;
	std::copy_n(zoom.data(), std::min(zoom.size(), sizeof(n.text) - 1), n.text);
	(void)base::notify::notices().push(n);
}

void SessionScene::show_scroll_position(int32_t x_scroll) const {
	// `TimelineView::displayScrollPos`: the scroll as bars, beats and sixteenths, counted from one.
	if (model_ == nullptr || x_scroll < 0) {
		return;
	}
	timeline::show_bars_and_beats(static_cast<uint32_t>(x_scroll), /*count_from_one=*/true,
	                              model_->playing_input_tick_magnitude());
}

Result SessionScene::rows_horizontal(int8_t offset, const UiContext& ctx) {
	const bind::SessionFacts* const f = facts();
	bind::ClipWrites* const writes = ports_ != nullptr ? ports_->clip_writes : nullptr;
	if (f == nullptr || writes == nullptr) {
		return handled();
	}
	const bind::SessionNavigation nav = f->navigation();
	timeline_.adopt(nav.clip);
	timeline_.stop_following();
	const bool x_alone = x_enc_held_ && !held_ && !launch_.held_section() && !launch_.status_held()
	                     && !launch_.arming_view() && !learning();
	if (x_alone) {
		// X held: the zoom, its level shown.
		if (timeline_.zoom(offset, nav.max_zoom, ctx.now_ms) == timeline::ZoomOutcome::Zoomed) {
			writes->set_clip_navigation(timeline_.x_scroll, timeline_.x_zoom);
			show_zoom();
		}
		return repaint();
	}
	if (!idle()) {
		return handled();
	}
	// SHIFT: the session cannot be resized (legacy blinks the CLIP LED).
	if (ctx.shift) {
		return handled();
	}
	if (timeline_.scroll(offset, nav.max_length)) {
		writes->set_clip_navigation(timeline_.x_scroll, timeline_.x_zoom);
	}
	// The position shows even when the turn moved nothing.
	show_scroll_position(timeline_.x_scroll);
	return repaint();
}

Result SessionScene::turn(const UiEvent& event, const UiContext& ctx) {
	const int8_t offset = static_cast<int8_t>(event.delta);
	switch (event.encoder) {
	case widgets::core::EncoderRole::Select:
		// Learn is a mode of its own, as are a record count-in and a stem export, and X held makes any hold another:
		// SELECT turns nothing under any of them (legacy's switch on the exact mode).
		if (learning() || x_enc_held_ || bind::engine_mode_active(ports_)) {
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
				stop_pulse(); // the rows have no pulse (legacy's `gridStopSelectedClipPulsing`)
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
		return rows_horizontal(offset, ctx);
	case widgets::core::EncoderRole::Vertical: {
		bind::SessionEdits* const e = edits();
		const bind::SessionFacts* const f = facts();
		if (e == nullptr || f == nullptr) {
			return handled();
		}
		// Y_ENC held with no mode up: the song transposed.
		if (idle() && ctx.held.has(ButtonId::YEnc)) {
			if (!e->transpose(offset, ctx.shift)) {
				services::cant_transpose();
			}
			return repaint();
		}
		// Legacy scrolls from no mode, a held clip or the arming view, and under the song menu's learn; X held, a
		// status or section hold, or held LEARN hold the view still.
		if (x_enc_held_ || launch_.held_section() || launch_.status_held() || (learning() && !learning_from_menu_)
		    || bind::engine_mode_active(ports_)) {
			return handled();
		}
		if (f->grid_layout()) {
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
		if (held_ && (ctx.shift || held_->with_shift)) {
			e->shift_clip_colour(held_->clip, offset);
			return repaint();
		}
		// Legacy's `verticalScrollOneSquare(offset)`: the end it checks is the top for +1 and the bottom for any other
		// turn, and the scroll moves by the whole turn.
		const int32_t scroll = f->rows_scroll();
		const auto count = static_cast<int32_t>(f->clips().size());
		const bool up = offset == 1;
		if (up ? scroll >= count - 1 : scroll <= 1 - kRows) {
			return handled();
		}
		if (held_) {
			// The held clip is dragged along with the scroll, staying under the finger.
			held_->release_acts = false;
			if (f->screen().recording_arrangement) {
				base::notify::notice_string(static_cast<uint16_t>(l10n::String::STRING_FOR_RECORDING_TO_ARRANGEMENT));
				return handled();
			}
			const int32_t index = held_->clip_row() + scroll;
			if (up ? index >= count - 1 : index <= 0) {
				return handled();
			}
			(void)e->move_clip(held_->clip, offset);
		}
		e->set_rows_scroll(scroll + offset);
		return repaint();
	}
	default:
		return Result::unhandled();
	}
}

Result SessionScene::performance_sidebar_pad(uint8_t x, uint8_t y, bool on, const UiContext& ctx) {
	now_ms_ = ctx.now_ms;
	if (x < kMainColumns) {
		return Result::unhandled();
	}
	const bind::SessionFacts* const f = facts();
	// The grid's mode column is the view's to leave by; its other pads do nothing under it.
	if (f != nullptr && f->grid_layout() && x == kSectionColumn) {
		return handled();
	}
	return dispatch(
	    UiEvent{.kind = UiEvent::Kind::Pad, .x = x, .y = y, .velocity = static_cast<uint8_t>(on ? 64 : 0), .on = on},
	    ctx);
}

Result SessionScene::performance_turn(const UiEvent& event, const UiContext& ctx) {
	now_ms_ = ctx.now_ms;
	if (event.kind != UiEvent::Kind::Encoder
	    || (event.encoder != widgets::core::EncoderRole::Select
	        && event.encoder != widgets::core::EncoderRole::Vertical)) {
		return Result::unhandled();
	}
	// SESSION is the view's here: its select is never the layout switch.
	const bool session_held = std::exchange(session_held_, false);
	const Result r = dispatch(event, ctx);
	session_held_ = session_held;
	return r;
}

std::optional<uint32_t> SessionScene::next_timer() const {
	std::optional<uint32_t> due = launch_.next_due_ms();
	if (pulse_running_) {
		due = due ? std::min(*due, pulse_due_ms_) : pulse_due_ms_;
	}
	else if (const bind::SessionFacts* f = facts(); f != nullptr && f->grid_layout() && f->frontmost()) {
		due = now_ms_; // the grid showing with the view current: the pulse starts at once (`focusRegained`)
	}
	// A new track's preset being read (the rows' or the grid's): looked for each graphics routine, so its clip is taken
	// (held, named) and drawn as it lands, as legacy's completion took it; found only at the next press, a hold that
	// began at the landing would read that press's release as a tap.
	if (pending_grid_track_ || pending_track_) {
		const uint32_t poll = now_ms_ + shell::kGraphicsRoutineMs;
		due = due ? std::min(*due, poll) : poll;
	}
	if (!due) {
		return std::nullopt;
	}
	const int32_t in = static_cast<int32_t>(*due - now_ms_);
	return static_cast<uint32_t>(std::max(in, 0));
}

void SessionScene::follow_linear_recording() {
	// `SessionView::graphicsRoutine`'s auto-scroll: with no linear recording's square on this screen, one just past its
	// right edge moves the screen on a screen's width (from no mode); with none there either, a follow under way goes
	// back to where it started. Legacy ran it only while the session was the current UI: not under the performance view
	// or a menu.
	const bind::SessionFacts* const f = facts();
	bind::ClipWrites* const writes = ports_ != nullptr ? ports_->clip_writes : nullptr;
	if (f == nullptr || writes == nullptr || f->grid_layout() || !f->frontmost()) {
		return;
	}
	const bind::SessionNavigation nav = f->navigation();
	timeline_.adopt(nav.clip);
	const auto clips = f->clips();
	const int32_t scroll = f->rows_scroll();
	bool on_this_screen = false;
	bool on_next_screen = false;
	for (int32_t y = 0; y < kRows; ++y) {
		const int32_t index = y + scroll;
		if (index < 0 || index >= std::ssize(clips)) {
			continue;
		}
		const bind::RowPlay play = f->row_play(clips[index].clip);
		if (!play.shown || play.tempoless || !play.recording_linearly) {
			continue;
		}
		const int32_t square = timeline_.square_from_pos(play.live_pos, nullptr, play.local_scroll, timeline_.x_zoom);
		if (square >= 0 && (!play.armed || timeline_.scroll_before_following != timeline::kNotFollowing)) {
			on_this_screen = on_this_screen || square < kMainColumns;
			on_next_screen = on_next_screen || square == kMainColumns;
		}
	}
	if (on_this_screen) {
		return;
	}
	if (on_next_screen) {
		if (idle()) {
			if (timeline_.scroll_before_following == timeline::kNotFollowing) {
				timeline_.scroll_before_following = timeline_.x_scroll;
			}
			const int32_t next = timeline_.x_scroll + static_cast<int32_t>(timeline_.x_zoom) * kMainColumns;
			if (timeline_.scroll_for_linear_recording(next, nav.max_length)) {
				writes->set_clip_navigation(timeline_.x_scroll, timeline_.x_zoom);
			}
		}
		return;
	}
	if (timeline_.scroll_before_following != timeline::kNotFollowing) {
		const int32_t back = std::exchange(timeline_.scroll_before_following, timeline::kNotFollowing);
		// Legacy compares the scroll it goes back to with the zoom, not the scroll (the defect `TimelineState::
		// tick_square` records): ported as it is.
		if (back != static_cast<int32_t>(timeline_.x_zoom)
		    && timeline_.scroll_for_linear_recording(back, nav.max_length)) {
			writes->set_clip_navigation(timeline_.x_scroll, timeline_.x_zoom);
		}
	}
}

bool SessionScene::frame_driven() const {
	const bind::SessionFacts* const f = facts();
	// Main's graphics routine runs whether or not the song plays: the VU meter moves with the audio in either.
	return f != nullptr
	       && (f->session_playing() || f->arrangement_playing() || (vu_port() != nullptr && vu_port()->shows()));
}

void SessionScene::tick_at(uint32_t now_ms, uint32_t /*dt_ms*/) {
	// The shell's own clock: the interval since the last tick would count again the time an input routed at this
	// tick's time already set, or lose what passed after an input routed between ticks (a hold landing then reads a
	// long press as a tap).
	now_ms_ = now_ms;
	advance();
}

void SessionScene::tick(uint32_t dt_ms) {
	now_ms_ += dt_ms;
	advance();
}

void SessionScene::advance() {
	land_pending_track();
	follow_linear_recording();
	// The arming view opens from a held RECORD, not during a record count-in or a stem export (each a mode in `main`,
	// whose timer opened it from no mode).
	(void)launch_.tick(now_ms_, record_held_ && !bind::engine_mode_active(ports_));
	advance_pulse();
}

void SessionScene::leds(widgets::core::LedFrame& frame) {
	using widgets::core::LedId;
	using widgets::core::LedState;
	constexpr LedState kOff{LedState::Kind::Off, 0, 0};
	constexpr LedState kBlink = LedState::shared(widgets::core::BlinkRate::Normal);
	// SESSION is the knobs' LED, not the view's: `ModKnobs::leds` lights it with the knobs on the song, puts it
	// out with them on a held clip and blinks it while the arrangement records, and the scene leaves it to that. A held
	// clip's track type blinks (legacy's `displayOutputName` with its blink, an audio track's none); with no clip held
	// the type LEDs are out (`setCentralLEDStates`). KEYBOARD, SCALE and CROSS SCREEN are out either way. The hold's
	// clip, or the clip a tap went into (legacy's transition leaves the blink up).
	const std::optional<project::ClipAddress> blinking = held_ ? std::optional{held_->clip} : type_led_clip_;
	std::optional<project::TrackKind> held_kind;
	if (blinking && facts() != nullptr) {
		for (const bind::SessionClipFact& c : facts()->clips()) {
			if (c.clip == *blinking && !c.audio) {
				held_kind = c.kind;
			}
		}
	}
	for (const auto& [b, kind] :
	     {std::pair{ButtonId::Synth, project::TrackKind::SYNTH}, std::pair{ButtonId::Kit, project::TrackKind::KIT},
	      std::pair{ButtonId::Midi, project::TrackKind::MIDI_OUT}, std::pair{ButtonId::Cv, project::TrackKind::CV}}) {
		(void)frame.set(static_cast<LedId>(b), held_kind == kind ? kBlink : kOff);
	}
	for (const ButtonId b : {ButtonId::Keyboard, ButtonId::Scale, ButtonId::CrossScreen}) {
		(void)frame.set(static_cast<LedId>(b), kOff);
	}
	// New Clip Type: its option's type blinks (audio's none), and BACK.
	if (picker_) {
		constexpr std::array<std::optional<ButtonId>, 5> kOptionLeds{std::nullopt, ButtonId::Synth, ButtonId::Kit,
		                                                             ButtonId::Midi, ButtonId::Cv};
		for (const ButtonId b : {ButtonId::Synth, ButtonId::Kit, ButtonId::Midi, ButtonId::Cv}) {
			(void)frame.set(static_cast<LedId>(b), kOptionLeds[picker_->option] == b ? kBlink : kOff);
		}
		(void)frame.set(static_cast<LedId>(ButtonId::Back), kBlink);
	}
	if (blink_restart_) {
		frame.restart(widgets::core::BlinkRate::Normal);
		blink_restart_ = false;
	}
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
