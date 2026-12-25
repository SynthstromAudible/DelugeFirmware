#include "ui/scenes/keyboard/keyboard_scene.h"
#include "base/notify/dirty_set.h"
#include "base/notify/notice_queue.h"
#include "gui/l10n/strings.h"
#include "project/device_settings.h"
#include "project/keyboard_state.h"
#include "project/track_kind.h"
#include "ui/scenes/bind/device_reader.h"
#include "ui/scenes/bind/ports/clip_edits.h"
#include "ui/scenes/bind/ports/clip_notes.h"
#include "ui/scenes/bind/ports/clip_screen.h"
#include "ui/scenes/bind/ports/keyboard_facts.h"
#include "ui/scenes/bind/ports/ports.h"
#include "ui/scenes/bind/ports/root_steps.h"
#include "ui/scenes/bind/ports/root_views.h"
#include "ui/scenes/follow_current_clip.h"
#include "ui/scenes/keyboard/columns/sidebar.h"
#include "ui/scenes/keyboard/layout.h"
#include "ui/scenes/keyboard/layouts/chords.h"
#include "ui/scenes/keyboard/notes.h"
#include "ui/scenes/menu/context.h"
#include "ui/scenes/root_scene.h"
#include "ui/scenes/services/clip_notices.h"
#include "ui/scenes/services/clip_transition.h"
#include "ui/scenes/services/global_controls.h"
#include "ui/scenes/services/scale_outcome.h"
#include "ui/shell/input_lowering.h"
#include "ui/shell/profile.h"
#include "ui/shell/scene.h"
#include "ui/views/grid/note_keyboard.h"
#include "ui/views/grid/playhead.h"
#include "ui/views/oled/clip_name.h"
#include "ui/widgets/core/input.h"
#include "ui/widgets/core/led_frame.h"
#include "ui/widgets/grid/columns.h"
#include "ui/widgets/grid/frame.h"
#include "ui/widgets/oled/frame.h"

import std.compat;

import deluge.music.core;
import deluge.ui.gfx.color;

namespace deluge::ui::scenes::keyboard {

namespace {

using shell::ButtonId;
using shell::Result;
using shell::UiContext;
using shell::UiEvent;
using widgets::core::EncoderRole;

constexpr widgets::core::LedState kOn{widgets::core::LedState::Kind::On, 0, 0};

Result handled() {
	Result r;
	r.handled = true;
	return r;
}

Result repainted() {
	Result r = handled();
	// The pads, the sidebar and the screen: a gesture can change any of them.
	(void)r.actions.try_push_back(shell::Action{.kind = shell::Action::Kind::RepaintAll});
	return r;
}

} // namespace

KeyboardScene& keyboard_scene() {
	static KeyboardScene scene;
	return scene;
}

void KeyboardScene::reset() {
	pressed_ = {};
	notes_ = {};
	last_notes_ = {};
	keyboard_held_ = false;
	keyboard_used_ = false;
	x_enc_held_ = false;
	scale_held_ = false;
	scale_toggle_ = false;
	for (Layout* l : layouts_) {
		l->velocity = 64;
	}
}

bool KeyboardScene::refresh(const UiContext* ctx) {
	const bind::KeyboardFacts* facts = ports_ != nullptr ? ports_->keyboard : nullptr;
	const std::optional<bind::KeyboardClip> clip = facts != nullptr ? facts->current() : std::nullopt;
	if (!clip) {
		return false;
	}
	const std::optional<project::KeyboardState> state = facts->keyboard_state(clip->clip);
	if (!state) {
		return false;
	}
	state_ = *state;
	stored_ = *state;
	ctx_.clip = *clip;
	ctx_.state = &state_;
	ctx_.facts = facts;
	ctx_.settings = facts->settings();
	ctx_.notes = ports_->clip_notes;
	ctx_.edits = ports_->clip_edits;
	if (ctx != nullptr) {
		ctx_.now_ms = ctx->now_ms;
		ctx_.hold_ms = ctx->lowering != nullptr ? ctx->lowering->hold_time_ms() : 100;
	}
	for (Layout* l : layouts_) {
		l->bind(ctx_);
		l->columns = &sidebar_;
	}
	bind_sidebar(ctx);
	return true;
}

void KeyboardScene::bind_sidebar(const UiContext* ctx) {
	if (ctx != nullptr) {
		shift_ = ctx->shift;
		affect_entire_ = ctx->held.has(ButtonId::AffectEntire);
	}
	sidebar_.bind(SidebarBinding{
	    .state = &state_,
	    .layout = &layout(),
	    .pressed = pressed_,
	    .port = ports_->keyboard_columns,
	    .edits = ports_->clip_edits,
	    .macros = ports_->macros,
	    .global = global_controls_,
	    .settings = ctx_.settings,
	    .scale = ctx_.clip.scale,
	    .shift = shift_,
	    .affect_entire = affect_entire_,
	    .now_ms = ctx_.now_ms,
	});
}

void KeyboardScene::exit_audition() {
	if (refresh(nullptr)) {
		release_pads();
		store();
	}
	else if (notes_.count != 0) {
		// The current clip is no longer one the view shows: the held notes still end, on the clip the last refresh
		// bound, which is the one they were played on.
		release_pads();
	}
	// Out of audition mode whether or not a note was held, as legacy's `exitAuditionMode` leaves it.
	if (ports_ != nullptr && ports_->clip_notes != nullptr) {
		ports_->clip_notes->set_auditioning(false);
	}
}

void KeyboardScene::scale_changed() {
	if (refresh(nullptr)) {
		layout().precalculate();
	}
}

void KeyboardScene::refresh_layout() {
	name_only_ = false; // the clip's kind changed: the view draws its whole screen
	if (!refresh(nullptr)) {
		return;
	}
	select_layout(0);
	store();
}

void KeyboardScene::opened_in_background() {
	if (!refresh(nullptr)) {
		return;
	}
	if (ports_->clip_edits != nullptr) {
		ports_->clip_edits->set_on_keyboard(ctx_.clip.clip, true);
	}
	layout().horizontal(0, false, pressed_, x_enc_held_);
	layout().precalculate();
	store();
}

void KeyboardScene::instrument_changed(bool synth, bool dx) {
	// A layout with columns follows the instrument; norns has none (legacy's `ColumnControlsKeyboard` override).
	if (!refresh(nullptr) || !layout().has_columns()) {
		return;
	}
	sidebar_.instrument_changed(synth, dx);
	store();
}

void KeyboardScene::store() {
	if (state_ != stored_ && ports_ != nullptr && ports_->clip_edits != nullptr) {
		ports_->clip_edits->set_keyboard_state(ctx_.clip.clip, state_);
		stored_ = state_;
	}
}

Layout& KeyboardScene::layout() {
	return *layouts_[std::min<size_t>(static_cast<size_t>(state_.layout), layouts_.size() - 1)];
}

void KeyboardScene::on_model_changed(const base::notify::DirtySet& dirty) {
	if (dirty.has(base::notify::Dirty::CurrentClip)) {
		(void)follow_current_clip(*this, ports_, model_);
	}
}

void KeyboardScene::open(std::optional<project::ClipAddress> clip, const project::Song* model) {
	clip_ = clip;
	model_ = model;
	clip_led_blinks_.reset();
	clip_led_restart_ = false;
	name_only_ = false;
	// The clip name's scrollers start over, as legacy's `renderOLED` set them up on each opening.
	name_scroll_ = {};
	info_scroll_ = {};
	if (!refresh(nullptr)) {
		return;
	}
	if (ports_->clip_edits != nullptr) {
		ports_->clip_edits->set_on_keyboard(ctx_.clip.clip, true);
	}
	// `focusRegained`: KEYBOARD's release after opening does not leave, and the clip's saved layout is made one its
	// kind can show.
	keyboard_used_ = true;
	select_layout(0);
	// `openedInBackground`: the scroll put in range.
	layout().horizontal(0, false, pressed_, x_enc_held_);
	layout().precalculate();
	store();
}

bool KeyboardScene::on_enter(const shell::SceneId& id) {
	(void)id;
	// The root host opened the scene on the current clip just before the shell entered it: the same clip again.
	open(clip_, model_);
	return true;
}

void KeyboardScene::select_layout(int8_t offset) {
	const auto count = static_cast<int32_t>(layouts_.size());
	const auto last = state_.layout;
	int32_t next = static_cast<int32_t>(state_.layout) + offset;
	int32_t searched = 0;
	const bool kit = ctx_.clip.kind == project::TrackKind::KIT;
	for (; searched < count; ++searched) {
		next = next < 0 ? count - 1 : next >= count ? 0 : next;
		const auto candidate = static_cast<project::KeyboardLayout>(next);
		const bool hidden =
		    (!ctx_.settings.norns_layout && candidate == project::KeyboardLayout::Norns)
		    || (!ctx_.settings.chord_layouts
		        && (candidate == project::KeyboardLayout::Chord || candidate == project::KeyboardLayout::ChordLibrary));
		if (!hidden && (kit ? layouts_[next]->supports_kit() : layouts_[next]->supports_instrument())) {
			break;
		}
		// One layout at a time whatever the turn's size, in the turn's direction.
		next += offset >= 0 ? 1 : -1;
	}
	state_.layout =
	    searched >= count ? project::KeyboardLayout::Isomorphic : static_cast<project::KeyboardLayout>(next);
	if (state_.layout != last) {
		deluge::base::notify::notice_string(static_cast<uint16_t>(layout().name()));
	}

	// The scale mode the new layout needs. The edits re-read the clip, so the new layout is stored first.
	store();
	if (!kit) {
		const RequiredScaleMode required = layout().required_scale_mode();
		if (required == RequiredScaleMode::Enabled && !ctx_.clip.in_scale_mode) {
			if (ports_->clip_edits != nullptr) {
				(void)ports_->clip_edits->enter_scale_mode(ctx_.clip.clip,
				                                           bind::ScaleEntry::scene_on(ctx_.clip.root_note));
			}
			(void)refresh(nullptr);
		}
		else if (required == RequiredScaleMode::Disabled) {
			// Legacy leaves scale mode here and again in its `exitScaleMode`.
			if (ports_->clip_edits != nullptr) {
				(void)ports_->clip_edits->exit_scale_mode(ctx_.clip.clip, bind::ScalePresentation::Scene);
			}
			exit_scale_mode();
		}
	}
	layout().horizontal(0, false, pressed_, x_enc_held_);
	layout().precalculate();
}

void KeyboardScene::enter_scale_mode(std::optional<int8_t> root) {
	if (layout().required_scale_mode() == RequiredScaleMode::Disabled) {
		return;
	}
	const project::KeyboardState kept = state_;
	if (ports_->clip_edits != nullptr) {
		(void)ports_->clip_edits->enter_scale_mode(ctx_.clip.clip, bind::ScaleEntry::scene_on(root));
	}
	if (ports_->clip_screen != nullptr) {
		services::show_key(*ports_->clip_screen);
	}
	(void)refresh(nullptr);
	state_ = kept;
	evaluate();
	play_changes();
}

void KeyboardScene::exit_scale_mode() {
	if (layout().required_scale_mode() == RequiredScaleMode::Enabled) {
		return;
	}
	const project::KeyboardState kept = state_;
	if (ports_->clip_edits != nullptr) {
		(void)ports_->clip_edits->exit_scale_mode(ctx_.clip.clip, bind::ScalePresentation::Scene);
	}
	(void)refresh(nullptr);
	state_ = kept;
	evaluate();
	play_changes();
}

void KeyboardScene::evaluate() {
	last_notes_ = notes_;
	layout().evaluate(pressed_);
	notes_ = layout().notes();
}

void KeyboardScene::play_changes() {
	bind::ClipNotes* const port = ports_ != nullptr ? ports_->clip_notes : nullptr;
	if (port == nullptr) {
		return;
	}
	const auto pad_note = [&](uint8_t note) {
		return bind::PadNote{.clip = ctx_.clip.clip, .note = note, .kit = ctx_.clip.kind == project::TrackKind::KIT};
	};
	// The index each note held now had last time, if it was held then.
	std::array<std::optional<uint8_t>, kMaxActiveNotes> was{};
	for (uint8_t i = 0; i < notes_.count; ++i) {
		if (!last_notes_.enabled(notes_.notes[i].note)) {
			continue;
		}
		for (uint8_t j = 0; j < last_notes_.count; ++j) {
			if (last_notes_.notes[j].note == notes_.notes[i].note) {
				was[i] = j;
				break;
			}
		}
	}
	// Retriggers end first.
	for (uint8_t i = 0; i < notes_.count; ++i) {
		if (was[i] && last_notes_.notes[*was[i]].activation_count < notes_.notes[i].activation_count) {
			port->note_off(pad_note(notes_.notes[i].note));
		}
	}
	for (uint8_t i = 0; i < notes_.count; ++i) {
		const NoteState& n = notes_.notes[i];
		bind::NoteOnCause cause = bind::NoteOnCause::Press;
		if (was[i]) {
			if (last_notes_.notes[*was[i]].activation_count >= n.activation_count) {
				continue;
			}
			cause = bind::NoteOnCause::Retrigger;
		}
		else if (notes_.count == 1 && !n.generated) {
			cause = bind::NoteOnCause::SolePress;
		}
		const bind::NoteOnResult played = port->note_on(pad_note(n.note), n.velocity, n.mpe, cause);
		if (played.alert_session && global_controls_ != nullptr) {
			global_controls_->alert_session(ctx_.now_ms);
		}
		if (!played.sounded) {
			continue; // its row is playing its sequence
		}
		if (cause != bind::NoteOnCause::Retrigger) {
			// The note's name, a melodic pad's own (the chord layouts name the chord instead), and none under a menu.
			if (!n.generated && ctx_.clip.kind != project::TrackKind::KIT
			    && state_.layout != project::KeyboardLayout::Chord
			    && state_.layout != project::KeyboardLayout::ChordLibrary && ctx_.facts->note_names_shown()) {
				note_popup(n.note, ctx_.clip.spelling);
			}
			port->set_auditioning(true);
		}
	}
	for (uint8_t j = 0; j < last_notes_.count; ++j) {
		if (!notes_.enabled(last_notes_.notes[j].note)) {
			port->note_off(pad_note(last_notes_.notes[j].note));
		}
	}
	if (last_notes_.count != 0 && notes_.count == 0) {
		port->set_auditioning(false);
		deluge::base::notify::notice_kind(deluge::base::notify::Notice::Kind::CancelPopup);
	}
}

Result KeyboardScene::pad(uint8_t x, uint8_t y, bool on, const UiContext& ctx) {
	// A SHIFT + pad menu shortcut goes first.
	if (ports_ != nullptr && ports_->root_views != nullptr && ports_->root_views->menu_shortcut_pad(x, y, on)) {
		return handled();
	}
	std::optional<size_t> dead;
	if (on) {
		std::optional<size_t> free;
		for (size_t i = 0; i < pressed_.size(); ++i) {
			PressedPad& p = pressed_[i];
			if (!p.active) {
				free = i;
				continue;
			}
			if (p.x == x && p.y == y) {
				free.reset(); // already down: no second entry
				if (ctx.now_ms - p.time_last_press > ctx_.hold_ms) {
					p.held = true;
				}
				break;
			}
		}
		if (free) {
			pressed_[*free] =
			    PressedPad{.x = x, .y = y, .time_last_press = ctx.now_ms, .held = false, .active = true, .dead = false};
		}
	}
	else {
		for (size_t i = 0; i < pressed_.size(); ++i) {
			if (pressed_[i].active && pressed_[i].x == x && pressed_[i].y == y) {
				pressed_[i].active = false;
				pressed_[i].held = false;
				dead = i;
				break;
			}
		}
	}
	evaluate();
	if (dead) {
		pressed_[*dead].dead = true;
	}
	if (scale_held_) {
		scale_root_from_pad(); // the notes are not played while SCALE is held
	}
	else {
		play_changes();
	}
	store();
	return repainted();
}

Result KeyboardScene::turn(const UiEvent& event, const UiContext& ctx) {
	switch (event.encoder) {
	case EncoderRole::Select:
		if (keyboard_held_) {
			keyboard_used_ = true;
			select_layout(static_cast<int8_t>(event.delta));
			store();
			return repainted();
		}
		if (scale_held_ && ctx_.clip.in_scale_mode && ctx_.clip.kind != project::TrackKind::KIT) {
			scale_toggle_ = false;
			// A fast turn can go more than an octave down: wrapped into 0-11.
			const auto root = static_cast<int8_t>(music::pitch_class(ctx_.clip.root_note + event.delta));
			if (ports_->clip_edits != nullptr) {
				(void)ports_->clip_edits->change_root_note(ctx_.clip.clip, root);
			}
			(void)refresh(nullptr);
			root_popup(root, ctx_.clip.spelling);
			layout().horizontal(0, false, pressed_, x_enc_held_);
			layout().precalculate();
			store();
			return repainted();
		}
		controls_.select_turn(static_cast<int8_t>(event.delta), ctx);
		name_only_ = true;
		layout().horizontal(0, false, pressed_, x_enc_held_);
		layout().precalculate();
		store();
		return repainted();
	case EncoderRole::Vertical:
		if (ctx.shift && !auditioning() && !scale_held_ && !bind::engine_mode_active(ports_)) {
			// SHIFT, from no mode: the clip's colours move instead.
			if (ports_->clip_edits != nullptr) {
				ports_->clip_edits->shift_colour(ctx_.clip.clip, event.delta);
			}
			(void)refresh(nullptr);
			layout().precalculate();
			return repainted();
		}
		layout().vertical(event.delta);
		if (pads_only()) {
			evaluate();
			play_changes();
		}
		store();
		return repainted();
	case EncoderRole::Horizontal:
		layout().horizontal(event.delta, ctx.shift && pads_only(), pressed_, x_enc_held_);
		if (pads_only()) {
			evaluate();
			play_changes();
		}
		store();
		return repainted();
	default:
		return {};
	}
}

Result KeyboardScene::button(const UiEvent& event, const UiContext& ctx) {
	switch (event.button) {
	case ButtonId::Keyboard:
		if (event.on) {
			keyboard_used_ = false;
		}
		keyboard_held_ = event.on;
		// Released unused, with nothing else going on (a record count-in included): back to the clip's own view.
		if (!event.on && !keyboard_used_ && !auditioning() && !scale_held_ && !bind::engine_mode_active(ports_)
		    && ports_->root_views != nullptr) {
			if (ctx_.clip.on_automation) {
				ports_->root_views->to_automation(deluge::ui::scenes::bind::AutomationEntry{});
			}
			else {
				ports_->root_views->to_instrument_clip();
			}
		}
		return handled();
	case ButtonId::Clip:
		// The view KEYBOARD goes back to: the clip view or its automation view, CLIP's LED blinking for the latter.
		if (event.on && ports_->clip_edits != nullptr) {
			const bool to_automation = !ctx_.clip.on_automation;
			ports_->clip_edits->set_on_automation(ctx_.clip.clip, to_automation);
			clip_led_blinks_ = to_automation;
			clip_led_restart_ = to_automation;
		}
		return repainted();
	case ButtonId::XEnc:
		x_enc_held_ = event.on;
		break;
	case ButtonId::Scale:
		return scale_button(event.on, ctx);
	case ButtonId::Session:
		if (event.on && !auditioning() && !scale_held_ && !bind::engine_mode_active(ports_)
		    && ports_->root_views != nullptr) {
			ports_->root_views->to_session_or_arranger();
			return handled();
		}
		break;
	case ButtonId::Back:
		// The keyboard keeps X_ENC to itself, so its hold is not the clip screens' "clear the clip": BACK goes on to
		// the shell's chain, as legacy's falls to the view.
		if (x_enc_held_) {
			return {};
		}
		break;
	case ButtonId::Load:
	case ButtonId::Kit:
		// A kit pad held: LOAD or KIT makes a new row for the auditioned drum, unless a recording counts in.
		if (auditioning()
		    && (ports_->transport == nullptr || !ports_->transport->clocks_active()
		        || ports_->transport->count_in_visual() == 0)) {
			if (event.on && ctx_.clip.kind == project::TrackKind::KIT && ports_->clip_edits != nullptr) {
				release_pads();
				services::show_error(ports_->clip_edits->add_kit_row(ctx_.clip.clip));
			}
			return repainted();
		}
		break;
	case ButtonId::SelectEnc:
		if (event.on && scale_held_ && ctx_.clip.in_scale_mode) {
			scale_toggle_ = false;
			if (ports_->clip_edits != nullptr) {
				(void)ports_->clip_edits->cycle_scale();
			}
			(void)refresh(nullptr);
			layout().precalculate();
			return repainted();
		}
		break;
	default:
		break;
	}
	if (controls_.button(event.button, event.on, ctx, ctx_.clip, !auditioning())) {
		return repainted();
	}
	return {};
}

Result KeyboardScene::scale_button(bool on, const UiContext& ctx) {
	if (ctx_.clip.kind == project::TrackKind::KIT) {
		deluge::base::notify::notice_string(
		    static_cast<uint16_t>(l10n::String::STRING_FOR_KEYBOARD_VIEW_CANT_ENTER_SCALE)); // kits have no scales
		return handled();
	}
	const bool in_scale = ctx_.clip.in_scale_mode;
	// Both press arms act from no mode or an audition alone, so neither during a record count-in.
	if (on && bind::engine_mode_active(ports_)) {
		return handled();
	}
	if (on) {
		if (!auditioning()) {
			if (ctx.shift && in_scale) {
				if (ports_->clip_screen != nullptr) {
					(void)ports_->clip_screen->open_scale_list();
				}
			}
			else {
				scale_held_ = true;
				scale_toggle_ = true;
				scale_pressed_ms_ = ctx.now_ms;
				if (in_scale && ports_->clip_screen != nullptr) {
					services::show_key(*ports_->clip_screen);
				}
			}
		}
		else if (notes_.count == 1 && !in_scale) {
			// One note held: scale mode straight away, on that note.
			const uint8_t root = notes_.notes[0].note;
			release_pads();
			enter_scale_mode(static_cast<int8_t>(root));
		}
	}
	else {
		scale_held_ = false;
		if (scale_toggle_ && ctx.now_ms - scale_pressed_ms_ < ctx_.hold_ms) {
			scale_toggle_ = false;
			if (in_scale) {
				deluge::base::notify::notice_kind(deluge::base::notify::Notice::Kind::CancelPopup);
				exit_scale_mode();
			}
			else {
				enter_scale_mode(static_cast<int8_t>(ctx_.clip.root_note));
			}
		}
	}
	store();
	return repainted();
}

void KeyboardScene::release_pads() {
	pressed_ = {};
	evaluate();
	play_changes();
}

void KeyboardScene::scale_root_from_pad() {
	if (ctx_.clip.kind == project::TrackKind::KIT || last_notes_.count != 0 || notes_.count != 1) {
		return;
	}
	scale_toggle_ = false;
	const auto root = static_cast<int8_t>(notes_.notes[0].note);
	if (!ctx_.clip.in_scale_mode) {
		enter_scale_mode(root);
		return;
	}
	if (ports_->clip_edits != nullptr) {
		(void)ports_->clip_edits->change_root_note(ctx_.clip.clip, root);
	}
	if (ports_->clip_screen != nullptr) {
		services::show_key(*ports_->clip_screen);
	}
	(void)refresh(nullptr);
}

Result KeyboardScene::handle(const UiEvent& event, const UiContext& ctx) {
	if (!refresh(&ctx)) {
		return {};
	}
	// Under a clip transition into the view or out of it, the view takes no press or turn, as legacy's modes made it.
	if (services::transition_refuses(ports_, event)) {
		Result taken;
		taken.handled = true;
		return taken;
	}
	switch (event.kind) {
	case UiEvent::Kind::Pad:
		return pad(event.x, event.y, event.on, ctx);
	case UiEvent::Kind::Encoder:
		return turn(event, ctx);
	case UiEvent::Kind::Button:
	case UiEvent::Kind::EncoderButton:
		return button(event, ctx);
	default:
		return {};
	}
}

views::grid::NoteKeyboardPads KeyboardScene::present_pads() {
	views::grid::NoteKeyboardPads out;
	if (!refresh(nullptr)) {
		return out;
	}
	layout().notes() = notes_;
	PadImage image{};
	layout().render(image);
	layout().render_sidebar(image);
	for (size_t y = 0; y < image.size(); ++y) {
		for (size_t x = 0; x < image[y].size(); ++x) {
			out.colour[x][y] = image[y][x];
		}
	}
	return out;
}

bool KeyboardScene::frame_driven() const {
	if (ports_ == nullptr || ports_->keyboard == nullptr) {
		return false;
	}
	const auto cursor = bind::read_device<project::FlashCursor>(ports_->device, project::device_path::kPlayCursor);
	return cursor != project::FlashCursor::OFF
	       && ports_->keyboard->recording_tick_square().x != widgets::grid::kNoTickSquare;
}

views::grid::Playhead KeyboardScene::present_playhead() const {
	const bind::TickSquare square = ports_ != nullptr && ports_->keyboard != nullptr
	                                    ? ports_->keyboard->recording_tick_square()
	                                    : bind::TickSquare{};
	const auto cursor = bind::read_device<project::FlashCursor>(ports_ != nullptr ? ports_->device : nullptr,
	                                                            project::device_path::kPlayCursor);
	views::grid::Playhead d{
	    .per_row = {},
	    .paint = cursor == project::FlashCursor::SLOW && square.x != widgets::grid::kNoTickSquare,
	    .muted = gfx::Color{}, // the muted colour is never asked for: legacy hands the keyboard's squares 0 or 2
	    .flash = true,         // legacy hands the squares over every frame; the latch flashes only a moved one
	    .fast = cursor == project::FlashCursor::FAST,
	};
	d.per_row[kHeight - 1] = widgets::grid::TickSquare{
	    .col = square.x,
	    .colour = square.linear ? widgets::grid::TickColour::Red : widgets::grid::TickColour::Normal,
	};
	return d;
}

views::grid::NoteKeyboardPads KeyboardScene::transition_pads() {
	if (refresh(nullptr)) {
		layout().horizontal(0, false, pressed_, x_enc_held_);
		layout().precalculate();
	}
	return present_pads();
}

void KeyboardScene::render_grid(widgets::grid::GridFrame& frame) {
	views::grid::note_keyboard_pads(frame, present_pads());
	// Last, over the whole image, as the driver applies legacy's tick squares on the way out.
	views::grid::playhead(frame, present_playhead(), flashed_ticks_);
}

void KeyboardScene::render_oled(shell::SurfaceRole role, widgets::oled::OledFrame& frame) {
	if (role != shell::SurfaceRole::Main || ports_ == nullptr || ports_->clip_screen == nullptr || !refresh(nullptr)) {
		return;
	}
	const bind::ClipScreenName name = ports_->clip_screen->name(ctx_.clip.clip);
	views::oled::clip_name_screen(frame,
	                              {.type_text = name.type_text,
	                               .name = name.name,
	                               .info = name_only_ ? std::string_view{} : std::string_view{name.info},
	                               .still = ports_->transport != nullptr && ports_->transport->clocks_active()},
	                              name_scroll_, info_scroll_);
}

void KeyboardScene::leds(widgets::core::LedFrame& frame) {
	(void)frame.set(static_cast<widgets::core::LedId>(ButtonId::Keyboard), kOn);
	if (clip_led_blinks_) {
		(void)frame.set(static_cast<widgets::core::LedId>(ButtonId::Clip),
		                *clip_led_blinks_ ? widgets::core::LedState::shared(widgets::core::BlinkRate::Normal) : kOn);
		if (std::exchange(clip_led_restart_, false)) {
			frame.restart(widgets::core::BlinkRate::Normal);
		}
	}
	if (refresh(nullptr)) {
		controls_.leds(frame, ctx_.clip);
	}
}

RootFacts KeyboardScene::root_facts() const {
	// The keyboard answers for the instrument clip it plays; its AFFECT ENTIRE is the song's.
	return {.view = RootContext::InstrumentClip,
	        .knobs = KnobsOn::Clip,
	        .clip_minder = true,
	        .greyout = menu::MenuContext::RootGreyout::Nothing};
}

void KeyboardScene::root_focus_regained() {
	if (ports_ != nullptr && ports_->root_steps != nullptr) {
		ports_->root_steps->keyboard_focus();
	}
}

} // namespace deluge::ui::scenes::keyboard
