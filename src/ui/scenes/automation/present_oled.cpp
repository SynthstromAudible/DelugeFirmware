/// @file
/// @brief What the automation view's screen shows, through `views::oled::value_editor`: the overview's line or the
///        kit's "select a row" popup, and the param editor's three lines. Main's screens, word for word.

#include "ui/scenes/automation/automation_scene.h"

#include "gui/l10n/strings.h"
#include "ui/scenes/bind/ports/automation_facts.h"
#include "ui/scenes/bind/ports/keyboard_facts.h"
#include "ui/scenes/l10n_bridge.h"
#include "ui/views/oled/value_editor.h"

#include <optional>
#include <string>
#include <string_view>

namespace deluge::ui::scenes::automation {

namespace {

std::string_view text(l10n::String id) {
	return text_lookup(static_cast<uint16_t>(id));
}

} // namespace

void AutomationScene::render_oled(shell::SurfaceRole role, widgets::oled::OledFrame& frame) {
	if (role != shell::SurfaceRole::Main) {
		return;
	}
	refresh();
	const bind::AutomationFacts* f = facts();
	const std::optional<project::ParamAddress> address = lane_address();
	if (f == nullptr || !address) {
		// A kit with no row selected and affect-entire off has no lanes: the popup asks for one.
		const bool no_row = context_.kind == ContextKind::INSTRUMENT_CLIP
		                    && context_.owner.source == bind::ParamSource::KIT_ROW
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
	const bind::ParamLabel label = f->label(*address);
	const std::optional<bind::LaneFacts> lane = f->lane(*address, window());
	const bool automated = lane && lane->automated;
	bind::ValueText value{};
	if (const std::optional<int32_t> knob = f->shown_knob(*address)) {
		value = f->value_text(*address, *knob, std::nullopt);
	}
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
	const bool instrument = context_.kind == ContextKind::INSTRUMENT_CLIP;
	const bool kit = source == bind::ParamSource::KIT_ROW || source == bind::ParamSource::KIT_AFFECT_ENTIRE;
	(void)frame.set(led(shell::ButtonId::Synth), instrument && source == bind::ParamSource::SOUND ? kOn : kOff);
	(void)frame.set(led(shell::ButtonId::Kit), instrument && kit ? kOn : kOff);
	(void)frame.set(led(shell::ButtonId::Midi), instrument && source == bind::ParamSource::MIDI ? kOn : kOff);
	(void)frame.set(led(shell::ButtonId::Cv), instrument && source == bind::ParamSource::CV ? kOn : kOff);
	(void)frame.set(led(shell::ButtonId::Back), kOff);
	// The instrument clip's own affect-entire, which a melodic clip keeps too; an audio clip edits its whole clip.
	bool affect_entire = context_.kind == ContextKind::AUDIO_CLIP;
	if (instrument && ports_ != nullptr && ports_->keyboard != nullptr) {
		if (const std::optional<bind::KeyboardClip> clip = ports_->keyboard->current()) {
			affect_entire = clip->affect_entire;
		}
	}
	(void)frame.set(led(shell::ButtonId::AffectEntire), affect_entire ? kOn : kOff);
}

} // namespace deluge::ui::scenes::automation
