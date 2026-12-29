/// @file
/// @brief What the automation view's screen shows, through `views::oled::value_editor`: the overview's line or the
///        kit's "select a row" popup, and the param and note editors' three lines. Main's screens, word for word.

#include "project/param_address.h"
#include "project/topology/ids.h"
#include "project/track_kind.h"
#include "ui/scenes/automation/automation_scene.h"

#include "gui/l10n/strings.h"
#include "ui/scenes/automation/context.h"
#include "ui/scenes/bind/ports/arrangement_scroll.h"
#include "ui/scenes/bind/ports/automation_facts.h"
#include "ui/scenes/bind/ports/automation_types.h"
#include "ui/scenes/bind/ports/clip_facts.h"
#include "ui/scenes/bind/ports/keyboard_facts.h"
#include "ui/scenes/bind/ports/velocity_edits.h"
#include "ui/scenes/l10n_bridge.h"
#include "ui/scenes/services/note_edit_session.h"
#include "ui/shell/profile.h"
#include "ui/views/oled/value_editor.h"
#include "ui/widgets/core/knob_indicator.h"
#include "ui/widgets/core/led_frame.h"
#include "ui/widgets/oled/frame.h"
#include "ui/widgets/oled/misc.h"

import std.compat;

namespace deluge::ui::scenes::automation {

namespace {

std::string_view text(l10n::String id) {
	return text_lookup(static_cast<uint16_t>(id));
}

/// @brief The type button whose LED stands for @p kind; none for audio.
constexpr std::optional<shell::ButtonId> type_button_of(project::TrackKind kind) {
	switch (kind) {
	case project::TrackKind::SYNTH:
		return shell::ButtonId::Synth;
	case project::TrackKind::KIT:
		return shell::ButtonId::Kit;
	case project::TrackKind::MIDI_OUT:
		return shell::ButtonId::Midi;
	case project::TrackKind::CV:
		return shell::ButtonId::Cv;
	default:
		return std::nullopt;
	}
}

} // namespace

void AutomationScene::render_oled(shell::SurfaceRole role, widgets::oled::OledFrame& frame) {
	if (role != shell::SurfaceRole::Main) {
		return;
	}
	refresh();
	if (track_audition_) {
		// An arrangement row's audition held: its track's type and name, as the press drew them.
		widgets::oled::output_name(frame, frame.bounds(),
		                           {.type_text = track_audition_->screen.type_text,
		                            .name = track_audition_->screen.name,
		                            .slot = 0,
		                            .sub_slot = -1,
		                            .name_empty = false,
		                            .edited = true});
		return;
	}
	// A track the arranger holds under this context: its names likewise, while it is held.
	if (ports_ != nullptr && ports_->automation_arrangement != nullptr) {
		if (const std::optional<project::TrackId> held = ports_->automation_arrangement->arranger_held_track()) {
			const bind::TrackScreen screen = ports_->automation_arrangement->track_screen(*held);
			widgets::oled::output_name(frame, frame.bounds(),
			                           {.type_text = screen.type_text,
			                            .name = screen.name,
			                            .slot = 0,
			                            .sub_slot = -1,
			                            .name_empty = false,
			                            .edited = true});
			return;
		}
	}
	const bind::AutomationFacts* f = facts();
	if (const NoteEditor* notes = note_editor()) {
		const bind::VelocityFacts* velocity = ports_ != nullptr ? ports_->velocity_facts : nullptr;
		if (velocity == nullptr || !context_.clip) {
			return;
		}
		const std::optional<services::SelectedRow> selected = selected_row();
		const bool kit = context_.owner.source == bind::ParamSource::KitRow
		                 || context_.owner.source == bind::ParamSource::KitAffectEntire;
		const std::string name =
		    folded() ? std::string{text(kit ? l10n::String::STRING_FOR_ALL_DRUMS : l10n::String::STRING_FOR_ALL_NOTES)}
			         : velocity->row_name(*context_.clip, selected ? std::optional{selected->row} : std::nullopt);
		std::string left;
		std::string right;
		if (notes->ramp) {
			left = "L: " + std::to_string(notes->ramp->left_velocity());
			right = "R: " + std::to_string(notes->ramp->right_velocity());
		}
		else {
			// The velocity the last press drew while it is held, else the instrument's default velocity.
			left = std::to_string(notes->shown.value_or(velocity->default_velocity(*context_.clip)));
		}
		views::oled::value_editor(
		    frame, {.screen = views::oled::ValueEditor::Note{.param = text(l10n::String::STRING_FOR_VELOCITY),
			                                                 .note = name,
			                                                 .value = {.left = left, .right = right}}});
		return;
	}
	const std::optional<project::ParamAddress> address = lane_address();
	if (f == nullptr || !address) {
		// A kit with no row selected and affect-entire off has no lanes: the popup asks for one.
		const bool no_row = context_.kind == ContextKind::InstrumentClip
		                    && context_.owner.source == bind::ParamSource::KitRow
		                    && context_.owner.owner.kind != project::OwnerId::Kind::DRUM;
		if (no_row) {
			views::oled::value_editor(frame,
			                          {.screen = views::oled::ValueEditor::SelectRow{
			                               .text = text(l10n::String::STRING_FOR_SELECT_A_ROW_OR_AFFECT_ENTIRE)}});
		}
		else {
			views::oled::value_editor(frame, {.screen = views::oled::ValueEditor::Overview{
			                                      .text = text(l10n::String::STRING_FOR_AUTOMATION_OVERVIEW)}});
		}
		return;
	}
	const std::optional<bind::LaneFacts> lane = f->lane(*address, window());
	if (!lane) {
		// No lane to show: the owner holds no such param (a kit's MIDI or gate drum). The screen stays clear. A lane
		// only a write makes (a MIDI clip's CC, a cable its sound does not hold, #5425) shows its starting value.
		return;
	}
	// While a pad or range is held the screen and the knob indicators stay as the scene's own input last left them,
	// whatever writes the lane meanwhile.
	const services::NoteEditSession* s = session();
	const bool held = ending_hold_ || (s != nullptr && s->count() != 0);
	// A press's value drawn straight while the song plays stays until the playhead changes the lane, the hold over.
	if (press_screen_
	    && (press_screen_->address != *address || (!held && f->shown_knob(*address) != press_screen_->playing_knob))) {
		press_screen_.reset();
	}
	if (press_screen_) {
		held_screen_ = ParamScreen{.address = *address,
		                           .value = f->value_text(*address, press_screen_->knob, std::nullopt),
		                           .automated = lane->automated};
	}
	// A screen kept for another lane (a selection from outside while the pad is held) is not this lane's.
	else if (!held || !held_screen_ || held_screen_->address != *address) {
		// `main`'s view sets the knob indicators each time its screen draws afresh while it is current (`renderOLED` →
		// main's `View::displayOutputName` → `displayAutomation(true, ...)`): its `padSelected` passes the gate; a
		// range in pad selection keeps each end on its own knob indicator (#5459's `displaySelectedAutomation`), an
		// undo included. Stopped with no position selected that value is the clip value
		// (`displayed_knob`, #5425's 79a4fd966), so a return from the clip view shows what a turn edits. A held press's
		// own gesture draws its screen straight instead, and leaves the knob indicators as it set them. Under a menu
		// its screen does not draw; the automation timer moves the knob indicators there.
		if (!held || !indicators_by_input_) {
			show_lane_knobs(true);
		}
		held_screen_ = ParamScreen{.address = *address, .value = shown_value(*address), .automated = lane->automated};
	}
	draw_param_screen(frame, *address, *held_screen_);
	if (!held) {
		held_screen_.reset();
	}
}

void AutomationScene::draw_param_screen(widgets::oled::OledFrame& frame, const project::ParamAddress& address,
                                        const ParamScreen& screen) const {
	const bind::AutomationFacts* f = facts();
	if (f == nullptr) {
		return;
	}
	const bind::ParamLabel label = f->label(address);
	const bool automated = screen.automated;
	const bind::ValueText& value = screen.value;
	views::oled::value_editor(frame,
	                          {.screen = views::oled::ValueEditor::Param{
	                               .name = label.name,
	                               .status = text(automated ? l10n::String::STRING_FOR_AUTOMATION_ON
								                            : l10n::String::STRING_FOR_AUTOMATION_OFF),
	                               .value = {.left = value.left, .right = value.right.value_or(std::string{})}}});
}

void AutomationScene::leds(widgets::core::LedFrame& frame) {
	refresh();
	constexpr widgets::core::LedState kOn{widgets::core::LedState::Kind::On, 0, 0};
	constexpr widgets::core::LedState kOff{widgets::core::LedState::Kind::Off, 0, 0};
	const auto led = [](shell::ButtonId b) { return static_cast<widgets::core::LedId>(b); };
	const bind::ParamSource source = context_.owner.source;
	const bool instrument = context_.kind == ContextKind::InstrumentClip;
	const bool kit = source == bind::ParamSource::KitRow || source == bind::ParamSource::KitAffectEntire;
	(void)frame.set(led(shell::ButtonId::Synth), instrument && source == bind::ParamSource::Sound ? kOn : kOff);
	(void)frame.set(led(shell::ButtonId::Kit), instrument && kit ? kOn : kOff);
	(void)frame.set(led(shell::ButtonId::Midi), instrument && source == bind::ParamSource::Midi ? kOn : kOff);
	(void)frame.set(led(shell::ButtonId::Cv), instrument && source == bind::ParamSource::Cv ? kOn : kOff);
	(void)frame.set(led(shell::ButtonId::Back), kOff);
	// The song's triplets view on a clip, read live as an undo may put it back; the arrangement has none.
	const std::optional<bind::ClipNavigation> navigation =
	    context_.caps().timeline != Timeline::Arrangement && ports_ != nullptr && ports_->clips != nullptr
	        ? ports_->clips->clip_navigation()
	        : std::nullopt;
	(void)frame.set(led(shell::ButtonId::Triplets), navigation.has_value() && navigation->triplets_on ? kOn : kOff);
	// An instrument clip's scale mode, as the clip screens light it; a kit has none.
	if (const std::optional<bind::KeyboardClip> clip =
	        instrument && ports_ != nullptr && ports_->keyboard != nullptr ? ports_->keyboard->current() : std::nullopt;
	    clip.has_value()) {
		(void)frame.set(led(shell::ButtonId::Scale),
		                clip->in_scale_mode && clip->kind != project::TrackKind::KIT ? kOn : kOff);
	}
	// The clip's wrap editing, as the clip screens light it
	if (context_.caps().cross_screen == CrossScreen::NoteEditorWrap && instrument && context_.clip && ports_ != nullptr
	    && ports_->clip_screen != nullptr) {
		(void)frame.set(led(shell::ButtonId::CrossScreen),
		                ports_->clip_screen->wrap_editing(*context_.clip) ? kOn : kOff);
	}
	// The arrangement's follow mode, as the arrangement lights it (`ArrangerView::setLedStates`).
	if (context_.caps().cross_screen == CrossScreen::Follow && ports_ != nullptr
	    && ports_->arrangement_scroll != nullptr) {
		(void)frame.set(led(shell::ButtonId::CrossScreen), ports_->arrangement_scroll->follow_mode() ? kOn : kOff);
	}
	// The clip's own affect-entire, as the clip screens light it; lit over the whole song's params. The note editor's
	// shows its fold.
	const bind::AutomationFacts* f = facts();
	const bool affect_entire =
	    mode() == Mode::Note ? folded()
		                     : context_.caps().affect_entire_lit || (f != nullptr && f->affect_entire(context_.clip));
	(void)frame.set(led(shell::ButtonId::AffectEntire), affect_entire ? kOn : kOff);
	if (kit_alerting(frame.now_ms())) {
		// SCALE refused on a kit: KIT blinks fast from the press, its phase starting there.
		if (kit_alert_from_ms_ == frame.now_ms()) {
			frame.restart(widgets::core::BlinkRate::Fast);
		}
		(void)frame.set(led(shell::ButtonId::Kit), widgets::core::LedState::shared(widgets::core::BlinkRate::Fast));
	}
	if (track_audition_) {
		// The auditioned track's type blinks; an audio track has no type button.
		const std::optional<shell::ButtonId> type = type_button_of(track_audition_->kind);
		if (type) {
			if (frame.now_ms() == track_audition_->pressed_ms) {
				frame.restart(widgets::core::BlinkRate::Normal);
			}
			(void)frame.set(led(*type), widgets::core::LedState::shared(widgets::core::BlinkRate::Normal));
		}
	}
	if (std::exchange(restart_normal_blink_, false)) {
		frame.restart(widgets::core::BlinkRate::Normal);
	}
	if (const std::optional<bind::KnobIndicators> indicators = std::exchange(pending_indicators_, std::nullopt)) {
		indicators_shown_ = indicators;
	}
	// The param editor owns the knobs' columns (`ModKnobs` leaves them to it): the levels a gesture last set stay
	// declared, as legacy's `setKnobIndicatorLevel` left them drawn.
	if (indicators_shown_.has_value() && f != nullptr && f->param_editor_selected()) {
		for (size_t k = 0; k < indicators_shown_->levels.size(); ++k) {
			(void)frame.indicator(
			    static_cast<widgets::core::IndicatorId>(k),
			    widgets::core::knob_indicator_levels(indicators_shown_->levels[k], indicators_shown_->bipolar));
		}
	}
	// A named MIDI or gate drum's flash, over the type LEDs above.
	if (const services::NoteEditSession* s = edit_session(); s != nullptr) {
		s->drum_alert().leds(frame);
	}
}

} // namespace deluge::ui::scenes::automation
