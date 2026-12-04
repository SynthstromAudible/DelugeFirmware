#include "ui/scenes/automation/automation_scene.h"

#include "project/device_settings.h"
#include "project/track_kind.h"
#include "ui/scenes/bind/device_reader.h"
#include "ui/scenes/bind/ports/automation_facts.h"
#include "ui/scenes/bind/ports/clip_commands.h"
#include "ui/scenes/bind/ports/clip_edits.h"
#include "ui/scenes/bind/ports/clip_facts.h"
#include "ui/scenes/bind/ports/note_row_edits.h"
#include "ui/scenes/services/note_edit_session.h"

#include <utility>

namespace deluge::ui::scenes::automation {

namespace {

using bind::ParamSource;
using shell::ButtonId;
using shell::Result;
using shell::UiContext;
using shell::UiEvent;
using widgets::core::EncoderRole;

constexpr uint8_t kMainColumns = static_cast<uint8_t>(views::grid::kAutomationColumns);

Result handled() {
	Result r;
	r.handled = true;
	return r;
}

/// @brief Handled, with every surface drawn again: a gesture can change the pads, the sidebar and the screen.
Result repainted() {
	Result r = handled();
	(void)r.actions.push_back(shell::Action{.kind = shell::Action::Kind::RepaintAll});
	return r;
}

/// @brief The context a model owner plays in: the arrangement's, an audio clip's, or an instrument clip's.
constexpr ContextKind context_of(const bind::LaneOwner& owner, bool arrangement) {
	if (arrangement) {
		return ContextKind::ARRANGEMENT;
	}
	return owner.source == ParamSource::AUDIO_CLIP ? ContextKind::AUDIO_CLIP : ContextKind::INSTRUMENT_CLIP;
}

constexpr bool kit_source(ParamSource source) {
	return source == ParamSource::KIT_ROW || source == ParamSource::KIT_AFFECT_ENTIRE;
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
}

void AutomationScene::reset() {
	mode_ = Mode::OVERVIEW;
	selected_.reset();
	selection_ = {};
	pad_selection_mode_ = false;
	menu_view_ = false;
	blink_anchor_ms_.reset();
	blink_fired_step_ = UINT32_MAX;
	pending_entry_.reset();
}

std::optional<project::ClipAddress> AutomationScene::clip() const {
	return clip_;
}

void AutomationScene::open(std::optional<project::ClipAddress> clip, const project::Song* model) {
	const bind::AutomationEntry entry = pending_entry_.value_or(bind::AutomationEntry{});
	pending_entry_.reset();
	open(entry, clip, model);
}

void AutomationScene::open(const bind::AutomationEntry& entry, std::optional<project::ClipAddress> clip,
                           const project::Song* model) {
	model_ = model;
	const bool arrangement = entry.from == bind::AutomationEntry::From::ARRANGEMENT;
	clip_ = arrangement ? std::nullopt : clip;
	context_.kind = arrangement ? ContextKind::ARRANGEMENT : ContextKind::INSTRUMENT_CLIP;
	refresh();
	// Each opening starts from the device's interpolation default with pad selection off, as legacy's
	// `initializeView` does.
	interpolation_ = bind::read_device_flag(ports_ != nullptr ? ports_->device : nullptr,
	                                        project::device_path::kAutomationInterpolate);
	pad_selection_mode_ = false;
	selection_ = {};
	blink_anchor_ms_.reset();
	blink_fired_step_ = UINT32_MAX;
	selected_.reset();
	mode_ = Mode::OVERVIEW;
	switch (entry.mode) {
	case bind::AutomationEntry::Mode::RESUME:
		if (const bind::AutomationFacts* f = facts()) {
			if (const std::optional<project::ParamTarget> target = f->selected(context_.owner)) {
				selected_ = project::ParamAddress::of(context_.owner.owner, *target, context_.owner.clip_id);
				mode_ = Mode::PARAM;
			}
		}
		break;
	case bind::AutomationEntry::Mode::OVERVIEW:
		to_overview();
		break;
	case bind::AutomationEntry::Mode::PARAM:
		if (entry.param) {
			select(entry.param->target());
		}
		break;
	case bind::AutomationEntry::Mode::NOTE_VELOCITY:
		if (context_.allows(Mode::NOTE)) {
			mode_ = Mode::NOTE;
		}
		break;
	}
}

void AutomationScene::refresh() {
	const bind::AutomationFacts* f = facts();
	if (f == nullptr) {
		return;
	}
	const bool arrangement = context_.kind == ContextKind::ARRANGEMENT;
	context_.owner = f->owner_of(clip_, arrangement);
	context_.kind = context_of(context_.owner, arrangement);
	context_.clip = clip_;
	if (selected_) {
		selected_ = project::ParamAddress::of(context_.owner.owner, selected_->target(), context_.owner.clip_id);
	}
}

std::optional<project::ParamAddress> AutomationScene::lane_address() const {
	return mode_ == Mode::PARAM ? selected_ : std::nullopt;
}

bind::LaneWindow AutomationScene::window() const {
	if (context_.caps().timeline == Timeline::ARRANGEMENT) {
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

void AutomationScene::select(project::ParamTarget target) {
	if (ports_ != nullptr && ports_->automation_selection != nullptr) {
		ports_->automation_selection->select_param(context_.owner, target);
	}
	selected_ = project::ParamAddress::of(context_.owner.owner, target, context_.owner.clip_id);
	mode_ = Mode::PARAM;
	blink_anchor_ms_.reset();
	blink_fired_step_ = UINT32_MAX;
}

void AutomationScene::to_overview() {
	if (ports_ != nullptr && ports_->automation_selection != nullptr) {
		ports_->automation_selection->clear_param(context_.owner);
	}
	selected_.reset();
	selection_ = {};
	pad_selection_mode_ = false;
	mode_ = Mode::OVERVIEW;
	blink_anchor_ms_.reset();
	blink_fired_step_ = UINT32_MAX;
}

bool AutomationScene::idle() const {
	const services::NoteEditSession* session = ports_ != nullptr ? ports_->note_session : nullptr;
	return session == nullptr || (session->count() == 0 && !session->auditioning());
}

void AutomationScene::on_resume() {
	refresh();
}

std::optional<uint32_t> AutomationScene::next_timer() const {
	return std::nullopt;
}

Result AutomationScene::handle(const UiEvent& event, const UiContext& ctx) {
	refresh();
	switch (event.kind) {
	case UiEvent::Kind::Pad:
		return pad(event, ctx);
	case UiEvent::Kind::Button:
	case UiEvent::Kind::EncoderButton:
		return button(event, ctx);
	case UiEvent::Kind::Encoder:
		return turn(event, ctx);
	default:
		return Result::unhandled();
	}
}

Result AutomationScene::pad(const UiEvent& event, const UiContext& ctx) {
	const bool on = event.velocity != 0;
	if (event.x >= kMainColumns) {
		// The audio clip's sidebar shows nothing to press.
		return handled();
	}
	if (!on) {
		return handled();
	}
	// A press on the overview, or with SHIFT anywhere, selects the pad's param.
	if (mode_ != Mode::OVERVIEW && !ctx.shift) {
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
	select(*target);
	return repainted();
}

Result AutomationScene::type_button(project::TrackKind kind, bool on, const UiContext& ctx) {
	if (!context_.caps().type_buttons) {
		return handled();
	}
	if (!on || !idle() || !clip_) {
		return handled();
	}
	to_overview();
	track_ops_.type_button(*clip_, kind, ctx.held.has(ButtonId::Load));
	refresh();
	return repainted();
}

Result AutomationScene::button(const UiEvent& event, const UiContext& ctx) {
	const bool on = event.on;
	switch (event.button) {
	case ButtonId::Synth:
		return type_button(project::TrackKind::SYNTH, on, ctx);
	case ButtonId::Kit:
		return type_button(project::TrackKind::KIT, on, ctx);
	case ButtonId::Midi:
		return type_button(project::TrackKind::MIDI_OUT, on, ctx);
	case ButtonId::Cv:
		return type_button(project::TrackKind::CV, on, ctx);
	case ButtonId::Scale:
		// The scale button is the instrument clip screen's; a context without type buttons refuses it.
		return context_.caps().type_buttons ? Result::unhandled() : handled();
	case ButtonId::Keyboard:
		return context_.caps().keyboard_button == Leave::REFUSED ? handled() : Result::unhandled();
	case ButtonId::Clip:
	case ButtonId::Session:
		// SHIFT with either: the overview.
		if (on && ctx.shift) {
			to_overview();
			return repainted();
		}
		return Result::unhandled();
	case ButtonId::AffectEntire:
		if (!on) {
			return Result::unhandled();
		}
		// A kit's affect-entire toggles; whatever the context, the selection goes back to the overview.
		if (context_.kind == ContextKind::INSTRUMENT_CLIP && kit_source(context_.owner.source) && idle() && clip_
		    && ports_ != nullptr && ports_->clip_edits != nullptr) {
			ports_->clip_edits->set_affect_entire(*clip_, context_.owner.source != ParamSource::KIT_AFFECT_ENTIRE);
		}
		refresh();
		to_overview();
		return repainted();
	default:
		return Result::unhandled();
	}
}

Result AutomationScene::turn(const UiEvent& event, const UiContext& ctx) {
	switch (event.encoder) {
	case EncoderRole::Horizontal:
		// The overview's layout is fixed: a horizontal turn there moves nothing.
		return mode_ == Mode::OVERVIEW ? handled() : Result::unhandled();
	case EncoderRole::Vertical: {
		if (context_.kind == ContextKind::ARRANGEMENT) {
			// The arrangement's lanes have no rows to scroll; Y_ENC held transposes the song.
			return ctx.held.has(ButtonId::YEnc) ? Result::unhandled() : handled();
		}
		if (context_.kind != ContextKind::INSTRUMENT_CLIP || !clip_ || ports_ == nullptr) {
			// The audio clip's lanes have no rows.
			return handled();
		}
		if (!idle()) {
			return handled();
		}
		if (ctx.held.has(ButtonId::YEnc)) {
			if (!kit_source(context_.owner.source) && ports_->clip_commands != nullptr) {
				(void)ports_->clip_commands->transpose_key(*clip_, event.delta);
			}
		}
		else if (ctx.shift) {
			if (ports_->clip_edits != nullptr) {
				ports_->clip_edits->shift_colour(*clip_, event.delta);
			}
		}
		else if (ports_->note_row_edits != nullptr) {
			ports_->note_row_edits->scroll_rows(*clip_, event.delta);
		}
		refresh();
		return repainted();
	}
	default:
		return Result::unhandled();
	}
}

} // namespace deluge::ui::scenes::automation
