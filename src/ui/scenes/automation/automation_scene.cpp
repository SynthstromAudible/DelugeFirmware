#include "ui/scenes/automation/automation_scene.h"
#include "base/notify/dirty_set.h"
#include "base/notify/notice_queue.h"
#include "project/clip_address.h"
#include "project/device_settings.h"
#include "project/note_params.h"
#include "project/param_address.h"
#include "project/track_kind.h"
#include "ui/scenes/automation/context.h"
#include "ui/scenes/bind/device_reader.h"
#include "ui/scenes/bind/ports/arrangement_rows.h"
#include "ui/scenes/bind/ports/arrangement_scroll.h"
#include "ui/scenes/bind/ports/automation_facts.h"
#include "ui/scenes/bind/ports/automation_root.h"
#include "ui/scenes/bind/ports/automation_types.h"
#include "ui/scenes/bind/ports/clip_commands.h"
#include "ui/scenes/bind/ports/clip_edits.h"
#include "ui/scenes/bind/ports/clip_facts.h"
#include "ui/scenes/bind/ports/clip_screen.h"
#include "ui/scenes/bind/ports/keyboard_facts.h"
#include "ui/scenes/bind/ports/note_row_edits.h"
#include "ui/scenes/bind/ports/ports.h"
#include "ui/scenes/bind/ports/root_views.h"
#include "ui/scenes/bind/ports/session_edits.h"
#include "ui/scenes/bind/ports/transport.h"
#include "ui/scenes/bind/ports/velocity_edits.h"
#include "ui/scenes/bind/ports/view_actions.h"
#include "ui/scenes/follow_current_clip.h"
#include "ui/scenes/menu/context.h"
#include "ui/scenes/rename/rename_scene.h"
#include "ui/scenes/root_scene.h"
#include "ui/scenes/services/clip_notices.h"
#include "ui/scenes/services/clip_transition.h"
#include "ui/scenes/services/global_controls.h"
#include "ui/scenes/services/midi_learn.h"
#include "ui/scenes/services/note_code_notice.h"
#include "ui/scenes/services/note_edit_session.h"
#include "ui/scenes/services/row_edit_notices.h"
#include "ui/scenes/services/scale_outcome.h"
#include "ui/scenes/services/song_notices.h"
#include "ui/scenes/timeline/timeline.h"
#include "ui/shell/gesture.h"
#include "ui/shell/input_lowering.h"
#include "ui/shell/profile.h"
#include "ui/shell/profiles/deluge.h"
#include "ui/shell/scene.h"
#include "ui/views/grid/automation.h"
#include "ui/widgets/core/input.h"

import std.compat;
import deluge.base.numeric.int_limits;

namespace deluge::ui::scenes::automation {

namespace {

using bind::ParamSource;
using shell::ButtonId;
using shell::Result;
using shell::UiContext;
using shell::UiEvent;
using widgets::core::EncoderRole;

/// @brief @p r with its screen repaint narrowed to the grid: under the menu, `main`'s view draws no screen for a pad
///        (its display draw returns while the menu is current), and the menu shows the write when the automation
///        timer reads its value again.
Result grid_only(const Result& r) {
	Result out;
	out.handled = r.handled;
	for (const shell::Action& a : r.actions) {
		if (a.kind == shell::Action::Kind::RepaintAll) {
			base::notify::raise(base::notify::Dirty::GridMain);
			base::notify::raise(base::notify::Dirty::GridSidebar);
			continue;
		}
		(void)out.actions.try_push_back(a);
	}
	return out;
}

constexpr uint8_t kMainColumns = static_cast<uint8_t>(views::grid::kAutomationColumns);
/// @brief SHIFT + this pad over a MIDI clip's lane renames its CC.
constexpr uint8_t kRenameX = 11;
constexpr uint8_t kRenameY = 5;

Result handled() {
	Result r;
	r.handled = true;
	return r;
}

/// @brief Handled, with every surface drawn again: a gesture can change the pads, the sidebar and the screen.
Result repainted() {
	Result r = handled();
	(void)r.actions.try_push_back(shell::Action{.kind = shell::Action::Kind::RepaintAll});
	return r;
}

/// @brief The context a model owner plays in: the arrangement's, an audio clip's, or an instrument clip's.
constexpr ContextKind context_of(const bind::LaneOwner& owner, bool arrangement) {
	if (arrangement) {
		return ContextKind::Arrangement;
	}
	return owner.source == ParamSource::AudioClip ? ContextKind::AudioClip : ContextKind::InstrumentClip;
}

constexpr bool kit_source(ParamSource source) {
	return source == ParamSource::KitRow || source == ParamSource::KitAffectEntire;
}

} // namespace

AutomationScene& automation_scene() {
	static AutomationScene scene;
	return scene;
}

void AutomationScene::set_ports(const bind::Ports* ports) {
	ports_ = ports;
	track_ops_.set_ports(ports);
	launch_.set_ports(ports);
	launch_.share_arming(ports != nullptr ? ports->record_arming : nullptr);
}

void AutomationScene::reset() {
	editor_ = Overview{};
	fold_presses_ = {};
	folded_melodic_ = false;
	pad_selection_mode_ = false;
	menu_view_ = false;
	pending_indicators_.reset();
	indicators_shown_.reset();
	restart_normal_blink_ = false;
	x_holding_ = false;
	held_screen_.reset();
	press_screen_.reset();
	// A zoom held at the clip's maximum is held on a clock a fresh start may begin again.
	timeline_.delay_zoom_until_ms = 0;
	restart_blink();
	stop_toggle_blinks();
	interpolation_blink_off_ = false;
	row_blink_.stop();
	quantize_.reset();
	pending_entry_.reset();
	resume_from_ = bind::AutomationEntry::From::CLIP;
	probability_popup_until_ms_.reset();
	seen_drum_.reset();
	end_track_audition();
	cross_screen_alone_ = false;
	next_frame_ms_.reset();
	const bool was = arming();
	launch_.release_all();
	arming_follows(was);
}

std::optional<project::ClipAddress> AutomationScene::clip() const {
	return context_.clip;
}

Mode AutomationScene::mode() const {
	if (std::holds_alternative<ParamEditor>(editor_)) {
		return Mode::Param;
	}
	return std::holds_alternative<NoteEditor>(editor_) ? Mode::Note : Mode::Overview;
}

void AutomationScene::open(std::optional<project::ClipAddress> clip, const project::Song* model) {
	const bind::AutomationEntry entry = pending_entry_.value_or(bind::AutomationEntry{.from = resume_from_});
	pending_entry_.reset();
	open(entry, clip, model);
}

void AutomationScene::open(const bind::AutomationEntry& entry, std::optional<project::ClipAddress> clip,
                           const project::Song* model) {
	model_ = model;
	x_holding_ = false;
	// A SCALE press the view was left under has no release here.
	scale_pressed_ms_.reset();
	root_flash_.stop();
	held_screen_.reset();
	press_screen_.reset();
	// Fold presses left from the last visit are stale.
	end_fold_presses();
	const bool arrangement = entry.from == bind::AutomationEntry::From::ARRANGEMENT;
	resume_from_ = entry.from;
	pending_entry_.reset();
	probability_popup_until_ms_.reset();
	context_.clip = arrangement ? std::nullopt : clip;
	context_.kind = arrangement ? ContextKind::Arrangement : ContextKind::InstrumentClip;
	// Each opening starts from the device's interpolation default with pad selection off, as legacy's
	// `initializeView` does.
	interpolation_ = bind::read_device_flag(ports_ != nullptr ? ports_->device : nullptr,
	                                        project::device_path::kAutomationInterpolate);
	pad_selection_mode_ = false;
	editor_ = Overview{};
	row_blink_.stop();
	restart_blink();
	stop_toggle_blinks();
	seen_drum_.reset();
	refresh();
	switch (entry.mode) {
	case bind::AutomationEntry::Mode::RESUME:
		break;
	case bind::AutomationEntry::Mode::OVERVIEW:
		to_overview();
		break;
	case bind::AutomationEntry::Mode::PARAM:
		if (entry.param) {
			select(entry.param->target(), std::nullopt);
		}
		break;
	case bind::AutomationEntry::Mode::NOTE_VELOCITY:
		if (context_.allows(Mode::Note) && ports_ != nullptr && ports_->automation_selection != nullptr) {
			if (mode() == Mode::Param) {
				// Out of the param editor its popup goes, as `main`'s entry clears its param selection.
				base::notify::notice_kind(base::notify::Notice::Kind::CancelPopup);
			}
			ports_->automation_selection->select_note_velocity(
			    context_.owner, entry.velocity_shortcut.value_or(bind::kVelocityShortcut));
			editor_ = NoteEditor{};
			row_blink_.stop();
		}
		break;
	}
	// `main`'s opening ends in `focusRegained`, whose `blinkShortcuts` sets the toggles' blinks going.
	blink_shortcuts();
	// The root takes note edits for the editor it opened on.
	if (services::NoteEditSession* s = edit_session()) {
		s->take(mode() == Mode::Note ? services::NoteSurface::AUTOMATION_NOTES
		                             : services::NoteSurface::AUTOMATION_PARAMS);
	}
	// The note editor's screen names its selected row from its first frame, and main makes a pitch's row to name it:
	// here, as the view opens, since a frame never writes the model.
	make_selected_row();
}

void AutomationScene::refresh() {
	const bind::AutomationFacts* f = facts();
	if (f == nullptr) {
		return;
	}
	const Editor was = editor_;
	follow_facts(*f);
	// Another editor, or the param editor on another lane, starts its blinks over; the note editor's row blinks afresh.
	const auto* was_param = std::get_if<ParamEditor>(&was);
	const auto* param = param_editor();
	if (was.index() != editor_.index()
	    || (was_param != nullptr && param != nullptr && was_param->address != param->address)) {
		restart_blink();
		if (mode() == Mode::Note) {
			row_blink_.stop();
		}
	}
	// A melodic clip's note editor edits the row its selected pad row shows: a scroll made under it (an undo putting
	// the clip's scroll back) moves it to the row now there, as `main` reads the row from the pad row each time. A
	// kit's follows its selected drum instead.
	if (services::NoteEditSession* s = edit_session(); s != nullptr && mode() == Mode::Note && context_.clip
	                                                   && !kit_source(context_.owner.source)
	                                                   && ports_->velocity_facts != nullptr) {
		if (const std::optional<services::SelectedRow> selected = s->selected_row()) {
			const project::RowAddress there = ports_->velocity_facts->row_at(*context_.clip, selected->y);
			if (there != selected->row) {
				s->select_row(selected->y, there);
			}
		}
	}
	if (services::NoteEditSession* s = edit_session();
	    s != nullptr && std::holds_alternative<NoteEditor>(was) != (mode() == Mode::Note)) {
		s->take(mode() == Mode::Note ? services::NoteSurface::AUTOMATION_NOTES
		                             : services::NoteSurface::AUTOMATION_PARAMS);
	}
}

void AutomationScene::follow_facts(const bind::AutomationFacts& f) {
	const bool arrangement = context_.kind == ContextKind::Arrangement;
	context_.owner = f.owner_of(context_.clip, arrangement);
	context_.kind = context_of(context_.owner, arrangement);
	sync_timeline();
	// A selected param is the param editor's lane, whatever selected it.
	if (const std::optional<project::ParamTarget> target = f.selected(context_.owner)) {
		const project::ParamAddress address =
		    project::ParamAddress::of(context_.owner.owner, *target, context_.owner.clip_id);
		const auto* editor = std::get_if<ParamEditor>(&editor_);
		if (editor == nullptr || editor->address != address) {
			// A lane change from another lane keeps the pad selection's cursor, the range and the middle press, as
			// `main`'s `handleParameterSelection` leaves them.
			ParamEditor next{.address = address, .selection = {}, .middle_y = {}};
			if (editor != nullptr) {
				next.selection = editor->selection;
				next.middle_y = editor->middle_y;
			}
			editor_ = next;
		}
	}
	else if (std::holds_alternative<ParamEditor>(editor_)) {
		editor_ = Overview{};
		pad_selection_mode_ = false;
	}
	// The velocity shortcut remembered with no param selected is the note editor, whatever selected it.
	const bool notes = remembers_note_editor();
	if (notes && std::holds_alternative<Overview>(editor_)) {
		editor_ = NoteEditor{};
	}
	else if (!notes && std::holds_alternative<NoteEditor>(editor_)) {
		editor_ = Overview{};
	}
}

void AutomationScene::follow_model() {
	// Another drum of the same kit clip selected under its row's param editor (an audition on another row): back to
	// the overview, the clip's selection cleared. Only the scene's own input does it, as legacy resets only while the
	// view is the UI in use: a frame drawn never writes the model.
	if (const bind::AutomationFacts* f = facts(); f != nullptr) {
		const bool arrangement = context_.kind == ContextKind::Arrangement;
		const bind::LaneOwner owner = f->owner_of(context_.clip, arrangement);
		const bool kit_row = owner.source == ParamSource::KitRow;
		const bool another =
		    kit_row && seen_drum_ && seen_drum_->clip_id == owner.clip_id && seen_drum_->owner != owner.owner;
		seen_drum_ = kit_row ? std::optional{owner} : std::nullopt;
		if (another && mode() == Mode::Param) {
			context_.owner = owner;
			context_.kind = context_of(owner, arrangement);
			to_overview();
			return;
		}
	}
	refresh();
}

std::optional<project::ParamAddress> AutomationScene::lane_address() const {
	const auto* editor = std::get_if<ParamEditor>(&editor_);
	return editor != nullptr ? std::optional{editor->address} : std::nullopt;
}

void AutomationScene::restart_blink() {
	blink_anchor_ms_.reset();
	blink_fired_step_ = base::numeric::kMaxOf<uint32_t>;
	pad_selection_flash_ms_.reset();
}

void AutomationScene::blink_shortcuts() {
	if (interpolation_blink_off_) {
		interpolation_flash_ms_.reset();
		interpolation_blink_off_ = false;
	}
	pad_selection_flash_ms_.reset();
}

bind::LaneWindow AutomationScene::window() const {
	if (context_.caps().timeline == Timeline::Arrangement) {
		if (ports_ != nullptr && ports_->arrangement != nullptr) {
			const bind::ArrangementNavigation nav = ports_->arrangement->navigation();
			return {.x_scroll = nav.x_scroll, .x_zoom = nav.x_zoom};
		}
		return {};
	}
	if (ports_ != nullptr && ports_->clips != nullptr) {
		if (const std::optional<bind::ClipNavigation> nav = ports_->clips->clip_navigation()) {
			return {.x_scroll = nav->x_scroll,
			        .x_zoom = nav->x_zoom,
			        .triplets_on = nav->triplets_on,
			        .triplets_level = nav->triplets_level};
		}
	}
	return {};
}

void AutomationScene::select(project::ParamTarget target, std::optional<bind::ShortcutPad> pad) {
	end_fold_presses();
	if (ports_ != nullptr && ports_->automation_selection != nullptr) {
		ports_->automation_selection->select_param(context_.owner, target, pad);
	}
	refresh();
	// `main`'s `handleParameterSelection` restarts the shortcut's blink on every selection, the lane already shown
	// included, and sets the toggles' blinks going.
	restart_blink();
	blink_shortcuts();
}

void AutomationScene::to_overview() {
	end_fold_presses();
	if (ports_ != nullptr && ports_->automation_selection != nullptr) {
		ports_->automation_selection->clear_param(context_.owner);
	}
	base::notify::notice_kind(base::notify::Notice::Kind::CancelPopup);
	if (services::NoteEditSession* s = edit_session(); s != nullptr && mode() == Mode::Note) {
		s->take(services::NoteSurface::AUTOMATION_PARAMS);
	}
	editor_ = Overview{};
	pad_selection_mode_ = false;
	// `main`'s `initParameterSelection` resets every shortcut blink and unsets the toggles' timers: they stay dark
	// until a `blinkShortcuts` (`blink_shortcuts`) or the toggle starts them again.
	reset_shortcut_blinking();
	interpolation_blink_off_ = true;
	refresh();
}

void AutomationScene::end_editor_hold() {
	if (ports_ == nullptr || ports_->automation_edits == nullptr) {
		return;
	}
	ending_hold_ = true;
	ports_->automation_edits->end_hold();
	ending_hold_ = false;
}

void AutomationScene::end_editor_presses() {
	ParamEditor* editor = param_editor();
	services::NoteEditSession* s = edit_session();
	if (editor == nullptr || s == nullptr) {
		return;
	}
	if (s->count() != 0) {
		const auto presses = s->presses();
		for (size_t i = 0; i < presses.size(); ++i) {
			if (presses[i]) {
				(void)s->release(static_cast<services::PressSlot>(i));
			}
		}
		end_editor_hold();
	}
	editor->selection = std::monostate{};
	editor->middle_y.reset();
}

void AutomationScene::release_editor_press(uint8_t x, uint8_t y) {
	services::NoteEditSession* s = edit_session();
	if (s == nullptr || s->count() == 0) {
		return;
	}
	const auto presses = s->presses();
	for (size_t i = 0; i < presses.size(); ++i) {
		const auto& press = presses[i];
		if (press.has_value() && press->x == x && press->y == y) {
			(void)s->release(static_cast<services::PressSlot>(i));
			if (s->count() == 0) {
				end_editor_hold();
			}
			return;
		}
	}
}

Result AutomationScene::leave(Leave to) {
	const services::NoteEditSession* s = session();
	const bool pressed = s != nullptr && s->count() != 0;
	const bool auditioning = s != nullptr && s->auditioning();
	// Pads held in pad selection are let go; anything else held refuses the leave.
	const bool selecting = pad_selection_mode_ && mode() == Mode::Param && pressed && !auditioning;
	if (to == Leave::Refused || track_audition_ || scale_pressed_ms_ || (!idle() && !selecting) || ports_ == nullptr) {
		return handled();
	}
	if (pad_selection_mode_) {
		end_editor_presses();
		pad_selection_mode_ = false;
	}
	bind::RootViews* views = ports_->root_views;
	bind::AutomationLeaves* leaves = ports_->automation_leaves;
	switch (to) {
	case Leave::InstrumentClip:
		if (views != nullptr) {
			views->to_instrument_clip();
		}
		break;
	case Leave::SessionOrArranger:
		if (views != nullptr) {
			views->to_session_or_arranger();
		}
		break;
	case Leave::Performance:
		if (views != nullptr) {
			views->to_performance();
		}
		break;
	case Leave::Arranger:
		if (leaves != nullptr) {
			leaves->back_to_arranger();
		}
		break;
	case Leave::AudioClip:
		if (leaves != nullptr) {
			leaves->to_audio_clip();
		}
		break;
	case Leave::Keyboard:
		if (views != nullptr) {
			views->to_keyboard();
		}
		break;
	case Leave::Refused:
		break;
	}
	// The blinks start afresh when the view comes back.
	restart_blink();
	stop_toggle_blinks();
	return handled();
}

bool AutomationScene::idle() const {
	// A record count-in was a mode of its own in `main`.
	const services::NoteEditSession* s = session();
	return !track_audition_ && !arranger_row_held() && (s == nullptr || (s->count() == 0 && !s->auditioning()))
	       && !bind::engine_mode_active(ports_);
}

bool AutomationScene::idle_but_auditions() const {
	const services::NoteEditSession* s = session();
	return !x_holding_ && !arranger_row_held() && (s == nullptr || s->count() == 0);
}

bool AutomationScene::arranger_row_held() const {
	return ports_ != nullptr && ports_->automation_arrangement != nullptr
	       && ports_->automation_arrangement->row_audition_held();
}

void AutomationScene::on_exit() {
	const bool was = arming();
	launch_.release_all();
	arming_follows(was);
}

void AutomationScene::on_model_changed(const base::notify::DirtySet& dirty) {
	using base::notify::Dirty;
	if (dirty.has(Dirty::CurrentClip)) {
		(void)follow_current_clip(*this, ports_, model_);
	}
	// The squares go at once when the pad driver's are cleared (a keyboard or a waveform over the view), and when
	// playback stops, as `PlaybackHandler::endPlayback` clears them.
	if (dirty.has(Dirty::TickSquares)
	    || (dirty.has(Dirty::PlaybackState) && ports_ != nullptr && ports_->transport != nullptr
	        && !ports_->transport->playing())) {
		shown_ticks_ = {};
	}
	if (!keeps_held_screen(dirty)) {
		held_screen_.reset();
		indicators_by_input_ = false;
		press_screen_.reset();
	}
}

bool AutomationScene::keeps_held_screen(const base::notify::DirtySet& dirty) {
	using base::notify::Dirty;
	// `main` draws its screen afresh on most changes (`renderUIsForOled` → `displayAutomation(true)`, which a held pad
	// passes), but a param's write alone only through the gated `displayAutomation`: a held press's screen stays as it
	// was through a write, through the redraws a write asks for, through the knobs' notice of it, and through the
	// play cursor's start of an arrangement clip instance (which `main` answers only for the arranger's held row). The
	// battery's level moving draws nothing either.
	constexpr std::array kWriteOnly{Dirty::GridMain,        Dirty::GridSidebar,       Dirty::Oled,
	                                Dirty::ParamAutomation, Dirty::ModTarget,         Dirty::PlayedAutomation,
	                                Dirty::TickSquares,     Dirty::ActiveClipChanged, Dirty::BatteryLed};
	for (uint8_t i = 0; i < std::to_underlying(Dirty::Count); ++i) {
		const auto fact = static_cast<Dirty>(i);
		if (dirty.has(fact) && std::ranges::find(kWriteOnly, fact) == kWriteOnly.end()) {
			return false;
		}
	}
	return true;
}

void AutomationScene::on_resume() {
	// Back over the view, as `main`'s focus coming back (`focusRegained` → `blinkShortcuts`, every blink flag cleared
	// first): the selected param's shortcut blinks afresh, the note editor's row blinks afresh, on, the toggles'
	// shortcuts flash at once, and the mod LEDs are set again.
	// An instrument clip's view comes back through `InstrumentClipMinder::focusRegained`, which draws its screen
	// afresh, so no press's straight-drawn value stays; an audio clip's or the arrangement's draws nothing.
	if (context_.kind == ContextKind::InstrumentClip) {
		held_screen_.reset();
		press_screen_.reset();
	}
	row_blink_.stop();
	restart_blink();
	stop_toggle_blinks();
	blink_shortcuts();
	refresh();
	make_selected_row();
	if (ports_ != nullptr && ports_->automation_selection != nullptr) {
		ports_->automation_selection->view_resumed();
	}
}

std::optional<uint32_t> AutomationScene::next_timer() const {
	std::optional<uint32_t> next;
	// Difference form: the clock wraps.
	const auto consider = [this, &next](uint32_t due_ms) {
		const auto in = static_cast<uint32_t>(std::max(static_cast<int32_t>(due_ms - now_ms_), 0));
		next = next ? std::min(*next, in) : in;
	};
	if (kit_alert_from_ms_) {
		consider(*kit_alert_from_ms_ + services::GlobalControls::kAlertMs);
	}
	if (context_.caps().timeline == Timeline::Arrangement) {
		if (const std::optional<uint32_t> due = launch_.next_due_ms()) {
			consider(*due);
		}
	}
	return next;
}

bool AutomationScene::kit_alerting(uint32_t now_ms) const {
	return kit_alert_from_ms_
	       && static_cast<int32_t>(now_ms - *kit_alert_from_ms_)
	              < static_cast<int32_t>(services::GlobalControls::kAlertMs);
}

void AutomationScene::tick_at(uint32_t now_ms, uint32_t /*dt_ms*/) {
	now_ms_ = now_ms;
	// KIT's alert ends; the LEDs, derived every tick, give the LED back.
	if (kit_alert_from_ms_ && !kit_alerting(now_ms)) {
		kit_alert_from_ms_.reset();
	}
	// A probability or iterance popup the select turn left up comes down half a second after the last turn.
	if (probability_popup_until_ms_ && static_cast<int32_t>(now_ms - *probability_popup_until_ms_) >= 0) {
		probability_popup_until_ms_.reset();
		base::notify::notice_kind(base::notify::Notice::Kind::CancelPopup);
	}
	if (context_.caps().timeline != Timeline::Arrangement) {
		next_frame_ms_.reset();
		return;
	}
	// RECORD's 500 ms and the arming view's blink run at any tick, as the arranger's do: `next_timer` wakes the
	// shell for them.
	arming_tick(now_ms);
	// Difference form: the clock wraps.
	const int32_t late = next_frame_ms_ ? static_cast<int32_t>(now_ms - *next_frame_ms_) : 0;
	if (late < 0) {
		return;
	}
	next_frame_ms_ = next_frame_ms_ && late < static_cast<int32_t>(shell::kGraphicsRoutineMs)
	                     ? *next_frame_ms_ + shell::kGraphicsRoutineMs
	                     : now_ms + shell::kGraphicsRoutineMs;
	follow_tick();
}

void AutomationScene::navigation_restored() {
	const int32_t before_scroll = timeline_.x_scroll;
	const uint32_t before_zoom = timeline_.x_zoom;
	refresh();
	timeline::slide_to(slides_, before_scroll, before_zoom, timeline_.x_scroll, timeline_.x_zoom);
	base::notify::raise(base::notify::Dirty::GridMain);
	base::notify::raise(base::notify::Dirty::GridSidebar);
}

Result AutomationScene::handle(const UiEvent& event, const UiContext& ctx) {
	// Under a clip transition into the view or out of it, the view takes no press or turn: `main`'s allowed modes
	// leave the transition's out.
	if (services::transition_refuses(ports_, event)) {
		return handled();
	}
	// The scene's own input may move a held press's screen: the next draw reads it again, the knob indicators as the
	// input's gesture left them. MIDI reaches the scene only for learning, never as the view's input (`main`'s learned
	// CC writes its param from outside the view), so a held screen stays through it.
	using Kind = UiEvent::Kind;
	const bool midi = event.kind == Kind::MidiNoteOn || event.kind == Kind::MidiCc
	                  || event.kind == Kind::MidiProgramChange || event.kind == Kind::MidiPitchBend;
	if (!midi) {
		held_screen_.reset();
		indicators_by_input_ = true;
		// A pad let go leaves a value its press drew straight up, as `main`'s release draws nothing.
		if (event.kind != Kind::Pad || event.on) {
			press_screen_.reset();
		}
	}
	follow_model();
	Result r = Result::unhandled();
	switch (event.kind) {
	case UiEvent::Kind::Pad:
		r = pad(event, ctx);
		if (menu_view_) {
			r = grid_only(r);
		}
		break;
	case UiEvent::Kind::Button:
	case UiEvent::Kind::EncoderButton:
		r = button(event, ctx);
		break;
	case UiEvent::Kind::Encoder:
		r = turn(event, ctx);
		break;
	default:
		break;
	}
	// The note editor's screen names its selected row, and main makes a pitch's row to name it each time the view
	// draws the screen: after the input, here, never in the frame.
	make_selected_row();
	// What MIDI learn reads of the view's mode, the event having been taken.
	publish_mode();
	return r;
}

void AutomationScene::publish_mode() const {
	// `main`'s view holds a mode while a pad or audition is held or the record-arming view is open: SAVE and LOAD
	// open nothing then, and LEARN starts no learn (`View::startMIDILearn`).
	const bool mode_held = !idle() || arming();
	if (learn_ != nullptr) {
		learn_->set_other_mode_active(mode_held && !learn_->active());
	}
}

RootFacts AutomationScene::root_facts() const {
	const bool arrangement = context_.kind == ContextKind::Arrangement;
	const bind::AutomationFacts* const f = facts();
	RootContext context = RootContext::InstrumentClip;
	if (arrangement) {
		context = RootContext::Arranger;
	}
	else if (context_.kind == ContextKind::AudioClip) {
		context = RootContext::AudioClip;
	}
	return {
	    // `main`'s view holds a mode while a pad or audition is held or the record-arming view is open.
	    .mode = !idle() || arming() ? RootMode::Other : RootMode::None,
	    .view = context,
	    .knobs = arrangement ? KnobsOn::Song : KnobsOn::Clip,
	    .affect_entire = arrangement ? AffectEntireFrom::Always : AffectEntireFrom::KitMenuOrClip,
	    .clip_minder = !arrangement,
	    .timeline = true,
	    .automation_editor = f != nullptr && f->param_editor_selected(),
	    .automation_on_arranger = arrangement,
	    // The settings menu SHIFT + SELECT opens greys the view as `main`'s sound editor does over it
	    // (`SoundEditor::getGreyoutColsAndRows`): nothing while the editor shows a param, all but the sidebar
	    // otherwise.
	    .greyout = mode() == Mode::Param ? menu::MenuContext::RootGreyout::Nothing
		                                 : menu::MenuContext::RootGreyout::SpareSidebar,
	};
}

bind::AutomationRoot* AutomationScene::host() const {
	return ports_ != nullptr ? ports_->automation_root : nullptr;
}

void AutomationScene::root_opening() {
	if (bind::AutomationRoot* const h = host()) {
		h->opening(next_from() == bind::AutomationEntry::From::ARRANGEMENT);
	}
}

void AutomationScene::root_focus_regained() {
	if (bind::AutomationRoot* const h = host()) {
		h->focus();
	}
}

void AutomationScene::root_frame() {
	if (bind::AutomationRoot* const h = host(); h == nullptr || h->frame()) {
		frame_ticks();
	}
}

bool AutomationScene::root_knob_turn_claimed(int32_t which, int32_t offset) {
	bind::AutomationRoot* const h = host();
	return mode() == Mode::Param && h != nullptr && h->param_knob_turned(which, offset);
}

bool AutomationScene::root_knob_push_claimed(uint8_t which, bool on) {
	// The param editor's press (copy, paste, delete) is the scene's, its release and every push elsewhere the knobs'.
	if (bind::AutomationRoot* const h = host(); h != nullptr && h->knob_pushed(which, on)) {
		return true;
	}
	return on && mode() == Mode::Param;
}

bool AutomationScene::root_pad_claimed(int32_t x, int32_t y, int32_t velocity) {
	// The arrangement overview's audition column: a row with no track is the arranger's.
	bind::AutomationRoot* const h = host();
	return x == kMainColumns + 1 && h != nullptr && h->audition_pad(y, velocity, mode() == Mode::Overview && !arming());
}

Result AutomationScene::pad(const UiEvent& event, const UiContext& ctx) {
	const bool on = event.velocity != 0;
	make_selected_row();
	if (event.x >= kMainColumns) {
		switch (context_.caps().sidebar) {
		case SidebarKind::AudioClip:
			// The audio clip's sidebar shows nothing to press.
			return handled();
		case SidebarKind::Tracks:
			return track_pad(event, ctx);
		case SidebarKind::Clip:
			return clip_sidebar(event, ctx);
		}
		return Result::unhandled();
	}
	// An arrangement row's audition held, the view's or the arranger's on an empty row: the main pads do nothing.
	if (track_audition_ || arranger_row_held()) {
		return handled();
	}
	// The velocity shortcut with a row auditioned: the note editor, from any mode.
	const services::NoteEditSession* held = session();
	if (on && context_.allows(Mode::Note) && held != nullptr && held->auditioning() && event.x == 15 && event.y == 1) {
		return enter_note_editor();
	}
	// SHIFT, or a clip's row held under its audition while the device setting leaves the audition shortcuts on, makes
	// a pad a shortcut, as `main`'s `shortcutPadAction` reads them.
	const bool shortcut =
	    ctx.shift
	    || (on && context_.kind == ContextKind::InstrumentClip && held != nullptr && held->auditioning()
	        && !bind::read_device_flag(ports_ != nullptr ? ports_->device : nullptr,
	                                   project::device_path::kAutomationNoAuditionShortcuts));
	// The record-arming view open: an editor's pads wait, as legacy's edit pads wait for no UI mode; the overview's
	// shortcuts and SHIFT's still select.
	if (arming() && mode() != Mode::Overview && (!shortcut || !on)) {
		return handled();
	}
	// A slide running, SCALE held or a record count-in: an editor's pads take no press, as `main`'s edit pads take none
	// in the scroll, zoom, scale-button and count-in modes (`editPadActionUIModes`); the shortcuts still select.
	if (on && (sliding() || scale_pressed_ms_ || bind::engine_mode_active(ports_)) && mode() != Mode::Overview
	    && !shortcut) {
		return handled();
	}
	if (mode() == Mode::Param && (!shortcut || !on)) {
		return editor_pad(event, ctx);
	}
	if (mode() == Mode::Note && (!shortcut || !on)) {
		return folded() ? fold_pad(event) : note_pad(event, ctx);
	}
	if (on && shortcut && mode() == Mode::Param && event.x == kRenameX && event.y == kRenameY
	    && context_.owner.source == ParamSource::Midi) {
		// SHIFT + the name shortcut over a MIDI clip's lane: its CC's name, once nothing else is held.
		return idle() ? open_cc_rename() : handled();
	}
	if (!on) {
		// A pad the param editor held, let go after the editor went: its hold ends.
		release_editor_press(event.x, event.y);
		return handled();
	}
	// SHIFT + the interpolation or pad-selection shortcut toggles it.
	if (shortcut) {
		if (std::optional<Result> toggled = toggle_shortcut(event.x, event.y)) {
			return *toggled;
		}
	}
	// A press on the overview, or with SHIFT anywhere, selects the pad's param.
	if (mode() != Mode::Overview && !shortcut) {
		return handled();
	}
	const bind::AutomationFacts* f = facts();
	if (f == nullptr) {
		return handled();
	}
	const std::optional<project::ParamTarget> target = f->param_at(context_.owner, event.x, event.y);
	if (!target) {
		return handled();
	}
	// A note held in the note editor ends with the switch, as `main`'s `handleParameterSelection` ends the note
	// editor's pad presses first.
	if (mode() == Mode::Note) {
		end_note_presses(ctx);
	}
	select(*target, bind::ShortcutPad{.x = event.x, .y = event.y});
	return repainted();
}

Result AutomationScene::open_cc_rename() {
	const auto* editor = std::get_if<ParamEditor>(&editor_);
	if (editor == nullptr || ports_ == nullptr || !context_.clip) {
		return handled();
	}
	namespace rename = scenes::rename;
	menu::MenuContext ctx{};
	ctx.model = model_;
	ctx.ports = *ports_;
	ctx.addresses.clip = context_.clip;
	if (editor->address.space == project::ParamSpace::MIDI_CC
	    && editor->address.id.value <= base::numeric::kMaxOf<uint8_t>) {
		ctx.midi_cc = static_cast<uint8_t>(editor->address.id.value);
	}
	restart_normal_blink_ = true;
	if (!rename::target(rename::TargetId::MidiCc).can(ctx)) {
		// `main` hands the view its focus back after the refusal (`AutomationView::focusRegained`): its shortcuts
		// flash afresh, and the knobs' indicators and the mod LEDs are set again.
		restart_blink();
		stop_toggle_blinks();
		blink_shortcuts();
		show_lane_knobs(false);
		if (ports_->automation_selection != nullptr) {
			ports_->automation_selection->view_resumed();
		}
		return repainted();
	}
	rename::rename_scene().open(ctx, true);
	Result r = handled();
	(void)r.actions.try_push_back(shell::Action{
	    .kind = shell::Action::Kind::Push,
	    .id = shell::SceneId{.kind = rename::kRenameSceneKind, .arg = std::to_underlying(rename::TargetId::MidiCc)}});
	return r;
}

Result AutomationScene::type_button(project::TrackKind kind, bool on) {
	if (!context_.caps().type_buttons) {
		return handled();
	}
	if (!on || !context_.clip) {
		return handled();
	}
	if (const bind::SaveLoadHold hold = save_load_hold(); hold != bind::SaveLoadHold::None) {
		// `main`'s view leaves SYNTH to the instrument clip screen's arm while SAVE or LOAD is held, which ends the
		// hold and opens the preset save (on a synth clip) or a synth's preset load; KIT, MIDI and CV keep their own
		// arms, which act only with no UI mode.
		bind::ClipScreen* const screen = ports_ != nullptr ? ports_->clip_screen : nullptr;
		if (kind == project::TrackKind::SYNTH && screen != nullptr) {
			end_save_load_hold();
			if (hold == bind::SaveLoadHold::Load) {
				(void)screen->open_preset_load(project::TrackKind::SYNTH);
			}
			else if (const std::optional<bind::KeyboardClip> current =
			             ports_->keyboard != nullptr ? ports_->keyboard->current() : std::nullopt;
			         current && current->kind == project::TrackKind::SYNTH) {
				(void)screen->open_preset_save();
			}
		}
		return handled();
	}
	if (!idle()) {
		return handled();
	}
	to_overview();
	blink_shortcuts();
	// `main`'s view changes the type; LOAD browses no presets outside its hold.
	track_ops_.type_button(*context_.clip, kind, false);
	refresh();
	return repainted();
}

Result AutomationScene::scale_button(bool on, const UiContext& ctx) {
	// The arrangement and an audio clip refuse it, as they refuse the type buttons.
	if (!context_.caps().type_buttons || !context_.clip || ports_ == nullptr || ports_->clip_edits == nullptr
	    || ports_->keyboard == nullptr) {
		return handled();
	}
	const std::optional<bind::KeyboardClip> clip = ports_->keyboard->current();
	if (!clip) {
		return handled();
	}
	// A kit has no scale: KIT's LED alerts.
	if (clip->kind == project::TrackKind::KIT) {
		if (on) {
			kit_alert_from_ms_ = ctx.now_ms;
		}
		return handled();
	}
	// Held note pads are tied to their screen rows, which a scale change moves notes across: the presses end.
	if (const services::NoteEditSession* s = session(); on && s != nullptr && s->count() != 0) {
		end_note_presses(ctx);
	}
	if (on) {
		scale_press(*context_.clip, clip->in_scale_mode, ctx);
	}
	else {
		scale_release(*context_.clip, clip->in_scale_mode, ctx);
	}
	follow_model();
	return repainted();
}

std::optional<uint8_t> AutomationScene::sole_auditioned_y() const {
	const services::NoteEditSession* s = session();
	if (s == nullptr) {
		return std::nullopt;
	}
	const std::bitset<services::kNoteRowsOnScreen> rows = s->auditioned_rows();
	if (rows.count() != 1) {
		return std::nullopt;
	}
	uint8_t y = 0;
	while (!rows[y]) {
		++y;
	}
	return y;
}

void AutomationScene::scale_press(project::ClipAddress clip, bool in_scale, const UiContext& ctx) {
	bind::ClipEdits& scale = *ports_->clip_edits;
	if (ctx.held.has(ButtonId::Learn)) {
		services::show_scale_outcome(scale.learn_user_scale(clip), ports_->clip_screen);
		return;
	}
	if (in_scale && ctx.shift) {
		if (ports_->clip_screen != nullptr) {
			(void)ports_->clip_screen->open_scale_list();
		}
		return;
	}
	if (const std::optional<uint8_t> y = sole_auditioned_y()) {
		// The auditioned row's pitch the root, the audition ended first.
		if (ports_->view_actions != nullptr) {
			ports_->view_actions->end_audition(bind::AuditionEnd::ClipViewWhenAuditioning);
		}
		if (in_scale) {
			services::show_scale_outcome(scale.root_from_row(clip, *y), ports_->clip_screen);
		}
		else {
			services::show_scale_outcome(scale.enter_scale_mode(clip, bind::ScaleEntry::clip_screen_on(y)),
			                             ports_->clip_screen);
		}
		return;
	}
	scale_pressed_ms_ = ctx.now_ms;
	if (scale.hold_scale_button(clip)) {
		root_flash_.start(ctx.now_ms);
	}
	if (in_scale && ports_->clip_screen != nullptr) {
		services::show_key(*ports_->clip_screen);
	}
}

void AutomationScene::scale_release(project::ClipAddress clip, bool in_scale, const UiContext& ctx) {
	bind::ClipEdits& scale = *ports_->clip_edits;
	root_flash_.stop();
	const uint32_t hold_ms = ctx.lowering != nullptr ? ctx.lowering->hold_time_ms() : 100;
	const std::optional<uint32_t> pressed = std::exchange(scale_pressed_ms_, std::nullopt);
	if (!pressed || ctx.now_ms - *pressed >= hold_ms) {
		return;
	}
	// A short press toggles scale mode.
	if (in_scale) {
		base::notify::notice_kind(base::notify::Notice::Kind::CancelPopup);
		(void)scale.exit_scale_mode(clip, bind::ScalePresentation::ClipScreen);
	}
	else {
		services::show_scale_outcome(scale.enter_scale_mode(clip, bind::ScaleEntry::clip_screen_on(std::nullopt)),
		                             ports_->clip_screen);
	}
}

Result AutomationScene::button(const UiEvent& event, const UiContext& ctx) {
	const bool on = event.on;
	if (on && event.button != ButtonId::CrossScreen) {
		// Another button pressed while CROSS_SCREEN is held: its release toggles nothing.
		cross_screen_alone_ = false;
	}
	switch (event.button) {
	case ButtonId::Synth:
		return type_button(project::TrackKind::SYNTH, on);
	case ButtonId::Kit:
		return type_button(project::TrackKind::KIT, on);
	case ButtonId::Midi:
		return type_button(project::TrackKind::MIDI_OUT, on);
	case ButtonId::Cv:
		return type_button(project::TrackKind::CV, on);
	case ButtonId::Scale:
		return scale_button(on, ctx);
	case ButtonId::Keyboard:
		// The record-arming view open refuses the leave, as legacy's leaves wait for no UI mode.
		return on && !arming() ? leave(context_.caps().keyboard_button) : handled();
	case ButtonId::Record:
		return record_button(on, ctx);
	case ButtonId::Clip:
	case ButtonId::Session: {
		if (arming()) {
			return handled();
		}
		// SHIFT with either, or CLIP with a clip's row auditioned: the overview, any held note let go.
		const services::NoteEditSession* s = session();
		const bool auditioning = context_.kind == ContextKind::InstrumentClip && s != nullptr && s->auditioning();
		if (on && (ctx.shift || (event.button == ButtonId::Clip && auditioning))) {
			if (mode() == Mode::Note) {
				end_note_presses(ctx);
			}
			to_overview();
			blink_shortcuts();
			return repainted();
		}
		if (!on) {
			return handled();
		}
		return leave(event.button == ButtonId::Clip ? context_.caps().clip_button : context_.caps().session_button);
	}
	case ButtonId::CrossScreen:
		return cross_screen(on, ctx);
	case ButtonId::XEnc:
		return x_enc_button(on, ctx);
	case ButtonId::YEnc:
		// In the note editor its push shows the held note's repeats, or the auditioned row's Euclidean events.
		if (on && mode() == Mode::Note && !idle()) {
			return vertical(0, ctx);
		}
		return Result::unhandled();
	case ButtonId::SelectEnc:
		return mode() == Mode::Note ? Result::unhandled() : select_push(on, ctx);
	case ButtonId::Back:
		return x_holding_ ? clear_button(on) : Result::unhandled();
	case ButtonId::ModEnc0:
	case ButtonId::ModEnc1:
		// The gold knobs' pushes are the param editor's; the overview leaves them to the knobs.
		return mode() == Mode::Param ? knob_push(on, ctx) : Result::unhandled();
	case ButtonId::AffectEntire:
		if (!on) {
			return Result::unhandled();
		}
		// In the note editor it folds or unfolds the editor.
		if (mode() == Mode::Note) {
			return toggle_fold();
		}
		// A kit's affect-entire toggles; whatever the context, the selection goes back to the overview.
		if (context_.kind == ContextKind::InstrumentClip && kit_source(context_.owner.source) && idle() && !x_holding_
		    && context_.clip && ports_ != nullptr && ports_->clip_edits != nullptr) {
			ports_->clip_edits->set_affect_entire(*context_.clip,
			                                      context_.owner.source != ParamSource::KitAffectEntire);
		}
		refresh();
		to_overview();
		blink_shortcuts();
		return repainted();
	default:
		return Result::unhandled();
	}
}

Result AutomationScene::turn(const UiEvent& event, const UiContext& ctx) {
	switch (event.encoder) {
	case EncoderRole::Horizontal:
		// The overview's layout is fixed: a horizontal turn there moves nothing; nor does one while a slide runs.
		if (mode() == Mode::Overview || sliding()) {
			return handled();
		}
		if (mode() == Mode::Note) {
			return note_horizontal(event.delta, ctx);
		}
		return mode() == Mode::Param ? editor_horizontal(event.delta, ctx) : Result::unhandled();
	case EncoderRole::GoldLower:
	case EncoderRole::GoldUpper:
		// The gold knobs are the param editor's; the overview and the note editor leave them to the knobs.
		return mode() == Mode::Param ? editor_knob(event.encoder, event.delta, ctx) : Result::unhandled();
	case EncoderRole::Vertical:
		return vertical(event.delta, ctx);
	case EncoderRole::Select:
		return select_turn(event.delta, ctx);
	case EncoderRole::Tempo:
		return note_tempo(event.delta, ctx);
	default:
		return Result::unhandled();
	}
}

Result AutomationScene::vertical(int8_t offset, const UiContext& ctx) {
	switch (context_.caps().vertical) {
	case Vertical::SongKey:
		// The song's lanes have no rows to scroll; Y_ENC held transposes the song.
		if (!ctx.held.has(ButtonId::YEnc) || ports_ == nullptr || ports_->session_edits == nullptr) {
			return handled();
		}
		if (!ports_->session_edits->transpose(offset, ctx.shift)) {
			services::cant_transpose();
		}
		return repainted();
	case Vertical::Nothing:
		return handled();
	case Vertical::ClipRows:
		break;
	}
	if (!context_.clip || ports_ == nullptr) {
		return handled();
	}
	const project::ClipAddress clip = *context_.clip;
	const services::NoteEditSession* s = session();
	const bool pressed = s != nullptr && s->count() != 0;
	const bool auditioning = s != nullptr && s->auditioning();
	const bool blocked = s != nullptr && s->turns_blocked(services::TurnAxis::VERTICAL);
	const bool kit = kit_source(context_.owner.source);
	if (ctx.held.has(ButtonId::YEnc)) {
		if (mode() == Mode::Note && !idle()) {
			// A held note's repeats, or the auditioned row's Euclidean events.
			if (pressed && !auditioning && ports_->note_row_edits != nullptr) {
				for (const std::optional<services::EditPress>& press : s->presses()) {
					if (press.has_value()) {
						services::show_note_repeats(ports_->note_row_edits->change_note_repeat(press->row, offset));
						break;
					}
				}
			}
			else if (auditioning && !pressed && !bind::engine_mode_active(ports_)
			         && ports_->note_row_edits != nullptr) {
				if (const std::optional<services::SelectedRow> selected = selected_row()) {
					services::show_events(ports_->note_row_edits->change_euclidean_events(selected->row, offset));
				}
			}
		}
		// With nothing pressed, the key moves (a kit has none).
		else if (idle() && !kit && ports_->clip_commands != nullptr) {
			(void)ports_->clip_commands->transpose_key(clip, offset);
		}
	}
	else if (ctx.shift) {
		// A colour turn under an audition is a row edit, whether or not it moves anything: the audition's release
		// closes the nudge step it began.
		if (auditioning && ports_->note_session != nullptr) {
			ports_->note_session->mark_row_edited();
		}
		// The clip's colours with nothing pressed; with a row auditioned, a melodic clip's too unless the press has
		// taken the turn. A kit's auditioned rows have colours of their own, which move instead.
		const bool whole = (!pressed && !auditioning) || (auditioning && !blocked && !kit);
		if (whole && ports_->clip_edits != nullptr) {
			ports_->clip_edits->shift_colour(clip, offset);
		}
		else if (auditioning && !blocked && kit && ports_->note_row_edits != nullptr) {
			for (uint8_t y = 0; y < services::kNoteRowsOnScreen; ++y) {
				if (const std::optional<project::RowAddress> row = s->auditioned_row(y)) {
					ports_->note_row_edits->shift_colour(*row, offset);
				}
			}
		}
	}
	else if ((!blocked || (!pressed && !auditioning)) && (!pressed || mode() != Mode::Note)
	         && ports_->note_row_edits != nullptr) {
		// The rows scroll unless a press has taken the turn, or a note is held in the note editor.
		const bind::RowScroll scrolled = ports_->note_row_edits->scroll_rows(clip, offset);
		services::show_error(scrolled.error);
		if (services::NoteEditSession* named = edit_session(); named != nullptr) {
			services::show_shown(*named, scrolled.shown);
		}
	}
	follow_model();
	return repainted();
}

Result AutomationScene::cross_screen(bool on, const UiContext& /*ctx*/) {
	if (on) {
		cross_screen_alone_ = true;
		return handled();
	}
	if (context_.caps().cross_screen == CrossScreen::NoteEditorWrap) {
		// Wrap editing is the note editor's, a row longer than the clip counting; the overview and the param editor
		// refuse it.
		bind::ClipEdits* edits = ports_ != nullptr ? ports_->clip_edits : nullptr;
		if (std::exchange(cross_screen_alone_, false) && mode() == Mode::Note && idle() && context_.clip
		    && edits != nullptr) {
			const std::optional<services::SelectedRow> selected = selected_row();
			edits->toggle_wrap_editing(*context_.clip, selected ? std::optional{selected->row} : std::nullopt);
			return repainted();
		}
		return handled();
	}
	// A release with nothing else pressed since its press, and nothing held: the follow mode toggled.
	bind::ArrangementScroll* scroll = ports_ != nullptr ? ports_->arrangement_scroll : nullptr;
	if (std::exchange(cross_screen_alone_, false) && idle() && !x_holding_ && scroll != nullptr) {
		scroll->set_follow_mode(!scroll->follow_mode());
	}
	return handled();
}

shell::Gestures AutomationScene::gestures() const {
	shell::Gestures held;
	held.set(shell::Gesture::Quantizing, quantize_.running());
	held.set(shell::Gesture::XEncoderHeld, x_holding_);
	held.set(shell::Gesture::ScaleButtonHeld, root_flash_.blinking());
	held.set(shell::Gesture::ArrangementRowHeld, track_audition_.has_value());
	held.set(shell::Gesture::ViewingRecordArming, launch_.arming_view());
	return held;
}

} // namespace deluge::ui::scenes::automation
