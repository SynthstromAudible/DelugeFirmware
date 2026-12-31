/*
 * Copyright © 2026 Synthstrom Audible Limited
 *
 * This file is part of The Synthstrom Audible Deluge Firmware.
 *
 * The Synthstrom Audible Deluge Firmware is free software: you can redistribute it and/or modify it under the
 * terms of the GNU General Public License as published by the Free Software Foundation,
 * either version 3 of the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY;
 * without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along with this program.
 * If not, see <https://www.gnu.org/licenses/>.
 */

/// @file
/// @brief `ModKnobs`. See `mod_knobs.h` for the interface and the layering.

#include "ui/scenes/services/mod_knobs.h"
#include "base/notify/dirty_set.h"
#include "base/notify/notice_queue.h"
#include "effects/state.h"
#include "host/params/rows.h"
#include "instruments/classic/cables.h"
#include "plugin/types/display_mapping.h"
#include "plugin/types/param.h"
#include "project/device_settings.h"
#include "project/doc_output.h"
#include "project/edit_keep_alive.h"
#include "project/fx_chain.h"
#include "project/note_address.h"
#include "project/owner_key.h"
#include "project/owner_plugin.h"
#include "project/param_address.h"
#include "project/param_notices.h"
#include "project/song.h"
#include "project/track_kind.h"
#include "ui/controls/board.h"
#include "ui/controls/facts.h"
#include "ui/controls/follow.h"
#include "ui/controls/knob_focus.h"
#include "ui/controls/knob_math.h"
#include "ui/controls/pages.h"
#include "ui/controls/section.h"
#include "ui/controls/sink.h"
#include "ui/scenes/bind/device_reader.h"
#include "ui/scenes/bind/knob_assignment.h"
#include "ui/scenes/bind/knob_focus.h"
#include "ui/scenes/bind/page_sources.h"
#include "ui/scenes/bind/param_facts.h"
#include "ui/scenes/bind/ports/clip_screen.h"
#include "ui/scenes/bind/ports/midi_feedback.h"
#include "ui/scenes/bind/ports/played_automation.h"
#include "ui/scenes/bind/ports/ports.h"
#include "ui/scenes/bind/ports/sound_facts.h"
#include "ui/scenes/bind/ports/track_facts.h"
#include "ui/scenes/bind/ports/transport.h"
#include "ui/scenes/bind/ports/ui_facts.h"
#include "ui/scenes/bind/ports/view_leds.h"
#include "ui/scenes/bind/ports/write_sink.h"
#include "ui/scenes/menu/menu_scene.h"
#include "ui/scenes/menu/node.h"
#include "ui/scenes/overlay/param_popup_scene.h"
#include "ui/scenes/registry.h"
#include "ui/scenes/root_scene.h"
#include "ui/scenes/services/clip_notices.h"
#include "ui/scenes/services/knob_presentation.h"
#include "ui/scenes/services/knob_push.h"
#include "ui/scenes/services/mod_target.h"
#include "ui/shell/input_lowering.h"
#include "ui/shell/profile.h"
#include "ui/shell/scene.h"

import std.compat;
import deluge.ui.l10n.id;
import deluge.instruments.classic.params;
import deluge.instruments.classic.patch;
import deluge.ui.widgets.core.input;
import deluge.ui.widgets.core.knob_indicator;
import deluge.ui.widgets.core.led_frame;

namespace deluge::ui::scenes::services {

using deluge::project::ParamAddress;
using deluge::project::ParamSpace;
using deluge::ui::scenes::bind::port_of;
using deluge::ui::scenes::bind::Ports;
using deluge::ui::shell::ButtonId;
using deluge::ui::shell::Result;
using deluge::ui::shell::UiEvent;
using deluge::ui::widgets::core::EncoderRole;

bool is_clip_context(const bind::KnobFocus& focus) {
	// `View::knobsOnClipContext`: an owner, in a clip.
	if (const auto* sound = std::get_if<bind::SoundFocus>(&focus.owner)) {
		return sound->clip.has_value();
	}
	if (const auto* chain = std::get_if<bind::ChainFocus>(&focus.owner)) {
		return chain->clip.has_value();
	}
	if (const auto* midi = std::get_if<bind::MidiFocus>(&focus.owner)) {
		return midi->clip.has_value();
	}
	if (const auto* empty = std::get_if<bind::NoControlsFocus>(&focus.owner)) {
		return empty->clip_id.has_value();
	}
	return false;
}

// -- What the knobs point at -------------------------------------------------------------------

bool ModKnobs::bound() const {
	return model_ != nullptr && ports_ != nullptr;
}

bool ModKnobs::feedback_automation_on() const {
	return bind::read_device<project::FeedbackAutomation>(port_of(ports_, &Ports::device),
	                                                      project::device_path::kFollowFeedbackAutomation)
	       != project::FeedbackAutomation::DISABLED;
}

const effects::EffectStates* ModKnobs::owner_effects() const {
	const bind::TrackFacts* const tracks = port_of(ports_, &Ports::tracks);
	const bind::SoundFacts* const sound = port_of(ports_, &Ports::sound);
	return tracks != nullptr && sound != nullptr ? services::owner_effects(focus_, *tracks, *sound) : nullptr;
}

PushInputs ModKnobs::push_inputs(bool mode_held) const {
	return {.button_held = mode_held, .clip_context = is_clip_context(focus_), .board = board_, .ports = ports_};
}

bool ModKnobs::owner_stutter_quantized() const {
	const effects::EffectStates* fx = owner_effects();
	const bind::TrackFacts* const tracks = port_of(ports_, &Ports::tracks);
	const effects::EffectStates* song =
	    tracks != nullptr ? tracks->chain_effects(project::ChainAddress{.kind = project::ChainAddress::Kind::SONG})
		                  : nullptr;
	return fx != nullptr && song != nullptr && stutter_quantized(*fx, *song);
}

void ModKnobs::release_centres() {
	centre_holds_ = {};
}

void ModKnobs::set_focus(const bind::KnobFocus& focus, bool send_midi_feedback) {
	// The mod region, the compressor view and the VU meter are the knobs' own view state, which a new focus keeps.
	// `View::setActiveModControllable*`: the knobs point somewhere else, so no centre holds them.
	release_centres();
	focus_.owner = focus.owner;
	rewrite_leds();
	publish();
	selecting_cc_ = false;
	if (send_midi_feedback) {
		// `View::setActiveModControllableTimelineCounter`, `View::setActiveModControllableWithoutTimelineCounter`.
		send_midi_follow_feedback(std::nullopt, false);
	}
}

void ModKnobs::set_mod_region(uint32_t pos, uint32_t length, std::optional<project::NoteRowAddress> row) {
	focus_.region = {.pos = pos, .length = length, .row = row}; // `View::setModRegion`
	release_centres();
	publish();
	// Holding a note on a stopped clip grabs its params' values from there.
	const bind::Transport* const transport = port_of(ports_, &Ports::transport);
	const bool clocks = transport != nullptr && transport->clocks_active();
	if (length != 0 && is_clip_context(focus_) && !clocks && bound()) {
		if (ui::controls::Sink* const sink = port_of(ports_, &Ports::controls_sink)) {
			(void)sink->grab_region(focus_, pos);
		}
	}
	// Unless midi follow feedback automation is disabled.
	if (feedback_automation_on()) {
		send_midi_follow_feedback(std::nullopt, true);
	}
}

void ModKnobs::release() {
	focus_.owner = std::monostate{};
	publish();
}

void ModKnobs::publish() {
	if (owner_resolver_) {
		published_owner_ = owner_resolver_(focus_);
	}
	else if (const std::optional<ParamAddress> own = bind::knob_owner(focus_)) {
		published_owner_ = project::OwnerKey::of(*own);
	}
	else {
		published_owner_ = std::nullopt;
	}
	published_clip_ = focused_clip_id();
	const auto* sound = std::get_if<bind::SoundFocus>(&focus_.owner);
	published_drum_ = sound != nullptr && sound->slot.kind == project::SlotAddress::Kind::DRUM
	                      ? std::optional{sound->slot.id}
	                      : std::nullopt;
	if (publishing_) {
		project::edit_keep_alive().publish(published_owner_, published_clip_, published_drum_, model_);
	}
}

void ModKnobs::set_publishing(bool on) {
	publishing_ = on;
	if (on) {
		publish();
	}
}

bool ModKnobs::focus_kept() const {
	// Knobs that do not publish answer to nothing the model forgets.
	if (!publishing_) {
		return true;
	}
	const project::EditKeepAlive& kept = project::edit_keep_alive();
	return kept.owner() == published_owner_ && (!published_clip_ || kept.keeps_clip(*published_clip_))
	       && (!published_drum_ || kept.keeps_drum(*published_drum_));
}

std::optional<uint32_t> ModKnobs::clip_id() const {
	// A focus the model forgot is on no clip, though the knobs let go of it only on the next drain.
	return focus_kept() ? focused_clip_id() : std::nullopt;
}

std::optional<uint32_t> ModKnobs::focused_clip_id() const {
	return std::visit(
	    [](const auto& owner) -> std::optional<uint32_t> {
		    if constexpr (requires { owner.clip; }) {
			    return owner.clip ? std::optional{owner.clip->clip_id} : std::nullopt;
		    }
		    return std::nullopt;
	    },
	    focus_.owner);
}

bool ModKnobs::knobs_on_clip(uint32_t clip_id) const {
	return this->clip_id() == clip_id;
}

bool ModKnobs::knobs_on_drum(uint32_t drum_id) const {
	const auto* sound = std::get_if<bind::SoundFocus>(&focus_.owner);
	return focus_kept() && sound != nullptr && sound->slot.kind == project::SlotAddress::Kind::DRUM
	       && sound->slot.id == drum_id;
}

bool ModKnobs::on_clip_context() const {
	return is_clip_context(focus_);
}

bool ModKnobs::step_edit_region_holds(uint32_t clip_id) const {
	// A region is a clip's step edit: the song's own params never take one.
	return focus_.region.length != 0 && knobs_on_clip(clip_id);
}

bool ModKnobs::step_edit_region_holds(uint32_t clip_id, const project::NoteRowAddress& row) const {
	return focus_.region.row == row && step_edit_region_holds(clip_id);
}

void ModKnobs::on_model_changed(const deluge::base::notify::DirtySet& dirty) {
	// Only the knobs the firmware shows take a followed write: the cell holds one, for one taker.
	if (publishing_ && dirty.has(deluge::base::notify::Dirty::ParamAutomation)) {
		if (std::optional<project::FollowedWrite> write = project::take_followed_write()) {
			followed_ = write;
		}
	}
	if (publishing_ && dirty.has(deluge::base::notify::Dirty::PlayedAutomation)) {
		automation_noticed_ = true; // taken on the tick's clock, which this fact's drain runs just before
	}
	if (dirty.has(deluge::base::notify::Dirty::ViewLeds)) {
		rewrite_leds(); // from this tick's clock: the fact is drained a tick after it is raised at most
	}
	if (!dirty.has(deluge::base::notify::Dirty::ModTarget)) {
		return;
	}
	if (const std::optional<uint32_t> request = project::edit_keep_alive().take_focus_request();
	    request.has_value() && focus_request_handler_) {
		focus_request_handler_(*request);
	}
	if (!std::holds_alternative<std::monostate>(focus_.owner) && !focus_kept()) {
		release();
	}
}

int32_t ModKnobs::mode() const {
	// `View::getModKnobMode` (`origin/main:src/deluge/gui/views/view.cpp`).
	if (model_ == nullptr || bind::has_no_knobs(focus_) || !focus_kept()) {
		return -1;
	}
	return bind::knob_mode(*model_, focus_, board_);
}

// -- The turn ----------------------------------------------------------------------------------

Result ModKnobs::handle(const deluge::ui::shell::UiEvent& event, const deluge::ui::shell::UiContext& ctx) {
	now_ms_ = ctx.now_ms;
	KnobPresentation& out = presentation_now();
	const bool over_root = &out != &guest_;
	// The root view's gestures run on its focus as it stands now; one on nothing is taken all the same.
	const auto ready = [&] { return !over_root || out.begin_gesture(); };

	// A mod button: `Buttons::buttonAction` (`origin/main:src/deluge/hid/buttons.h`)'s mod-button loop ends in `goto
	// dealtWith`, so it is always claimed.
	if (event.kind == UiEvent::Kind::Button) {
		const int32_t which = static_cast<int32_t>(event.button) - static_cast<int32_t>(ButtonId::Mod0);
		if (which >= 0 && event.button <= ButtonId::Mod7) {
			// Claimed even when the board has no such section: the button is a mod button all the same.
			if (const std::optional<ui::controls::Logical> section =
			        ui::controls::map_input(board_, {.kind = ui::controls::Physical::Kind::SectionButton,
			                                         .index = static_cast<uint8_t>(which)});
			    section && ready()) {
				section_button(section->index, event.on, out);
			}
			Result r = guest_.take_result();
			r.handled = true;
			return r;
		}
		return Result::unhandled();
	}

	// A gold knob's push: `buttonAction`'s tail (`origin/main:src/deluge/hid/buttons.cpp`'s `buttonAction`).
	if (event.kind == UiEvent::Kind::EncoderButton) {
		if (event.button == ButtonId::ModEnc0 || event.button == ButtonId::ModEnc1) {
			const uint8_t physical = event.button == ButtonId::ModEnc0 ? 0 : 1;
			const int32_t current = mode();
			const bool mode_held =
			    current >= 0 && ctx.held.has(static_cast<ButtonId>(static_cast<uint8_t>(ButtonId::Mod0) + current));
			if (const std::optional<ui::controls::Logical> slot = ui::controls::map_input(
			        board_, {.kind = ui::controls::Physical::Kind::SlotPress, .index = physical});
			    slot && ready()) {
				push(slot->index, event.on,
				     {.shift = ctx.shift, .learn = ctx.held.has(ButtonId::Learn), .mode_held = mode_held}, out);
			}
			Result r = guest_.take_result();
			r.handled = true;
			return r;
		}
		return Result::unhandled();
	}

	if (event.kind != UiEvent::Kind::Encoder || event.delta == 0) {
		return Result::unhandled();
	}
	// The board numbers its encoders as `mod0` (the lower) and `mod1` (the upper).
	uint8_t physical = 0;
	if (event.encoder == EncoderRole::GoldLower) {
		physical = 0;
	}
	else if (event.encoder == EncoderRole::GoldUpper) {
		physical = 1;
	}
	else {
		return Result::unhandled();
	}

	// Legacy consumes a gold-knob turn unconditionally.
	const std::optional<ui::controls::Logical> slot =
	    ui::controls::map_input(board_, {.kind = ui::controls::Physical::Kind::SlotEncoder, .index = physical});
	int8_t delta = event.delta;
	if (slot && slot->index < centre_holds_.size() && centre_holds_[slot->index]) {
		// `ContinuousEncoder::take` (`origin/main:src/deluge/hid/encoders.h`): leaving a centre the knob was held at
		// spends one physical edge, before acceleration, which starts again from rest.
		centre_holds_[slot->index] = false;
		lowering_.reset_knob_acceleration(event.encoder);
		delta = static_cast<int8_t>(delta + (delta > 0 ? -1 : 1));
	}
	if (slot && delta != 0) {
		// `ContinuousEncoder::scaledOffset` (`origin/main:src/deluge/hid/encoders.cpp`), truncated toward zero.
		const double speed = lowering_.calc_next_knob_speed(event.encoder, delta, ctx.acceleration_clock_ms);
		if (ready()) {
			turning_raw_ = true;
			turn(slot->index, static_cast<int8_t>(static_cast<double>(delta) * speed), ctx.now_ms, out);
			turning_raw_ = false;
			if (over_root) {
				// `PerformanceView::modEncoderAction`'s tail and its kin: the view shows what the knobs wrote.
				static_cast<RootScene*>(stack_.root())->root_knob_turned();
			}
		}
	}
	Result r = guest_.take_result();
	r.handled = true;
	return r;
}

KnobPresentation& ModKnobs::presentation_now() {
	if (root_presentation_ != nullptr && root_takes_input(stack_)) {
		return *root_presentation_;
	}
	return guest_;
}

void ModKnobs::turn(int32_t knob, int32_t offset, uint32_t now_ms, KnobPresentation& out) {
	// `View::modEncoderAction` (`origin/main:src/deluge/gui/views/view.cpp`).
	if (!bound() || std::holds_alternative<std::monostate>(focus_.owner)) {
		return;
	}
	turn_knob(knob, offset, now_ms, out);
	// Every turn on a clip marks its instrument edited, whatever it wrote.
	if (ui::controls::Sink* const sink = port_of(ports_, &Ports::controls_sink);
	    sink != nullptr && is_clip_context(focus_)) {
		(void)sink->instrument_edited(focus_);
	}
}

void ModKnobs::turn_knob(int32_t which_encoder, int32_t offset, uint32_t now_ms, KnobPresentation& out) {
	if (which_encoder == kMeterKnob) {
		hold_meter(); // the turn sets the knob's own level, which holds the meter off
	}
	const ui::controls::Facts* const facts = port_of(ports_, &Ports::controls);
	ui::controls::Sink* const sink = port_of(ports_, &Ports::controls_sink);
	const bind::KnobAssignment assignment =
	    playing_assignment(*model_, focus_, which_encoder, board_, port_of(ports_, &Ports::sound));

	if (const auto* comp = std::get_if<bind::CompArm>(&assignment.target)) {
		// The song's compressor knobs edit settings, not params (`modEncoderActionForNonExistentParam`).
		const project::ChainAddress song_chain{.kind = project::ChainAddress::Kind::SONG};
		const bind::TrackFacts* const tracks = port_of(ports_, &Ports::tracks);
		const effects::EffectStates* fx = tracks != nullptr ? tracks->chain_effects(song_chain) : nullptr;
		if (fx != nullptr) {
			const CompTurn turn = comp_turn(*comp, *fx, offset);
			if (sink != nullptr && sink->write_effect(song_chain, turn.path, turn.value)) {
				out.notification(turn.title, turn.value_text);
			}
		}
		return;
	}
	const auto* address = std::get_if<ParamAddress>(&assignment.target);
	if (address == nullptr) {
		return;
	}

	// `View::modEncoderAction_existentParam` (`origin/main:src/deluge/gui/views/view.cpp`). A knob on a param its owner
	// does not hold yet reads 0: the write makes it.
	const deluge::project::PluginParam param = bind::plugin_param_of(assignment.plugin, *address);
	const deluge::plugin::ParamInfo* info = bind::info_of(param);
	const bool at_region = focus_.region.pos != 0xFFFFFFFF;
	const std::optional<int32_t> value =
	    facts != nullptr ? facts->param_value_at(*address, focus_.region.pos) : std::nullopt;
	ModTurn turn;
	turn.param = param;
	turn.old_knob_pos = ui::controls::knob_pos_of(*address, info, value.value_or(0));
	// main's `View::calculateKnobPosForModEncoderTurn`: a param that shows its middle stops a turn across it there.
	turn.should_indicate_middle_value = ui::controls::indicates_middle(*address, info, owner_stutter_quantized(),
	                                                                   facts != nullptr && facts->stutter_active());
	turn.new_knob_pos = ui::controls::turn(ui::controls::knob_kind(*address), turn.old_knob_pos, offset,
	                                       turn.should_indicate_middle_value);

	// The popup, unless the presentation shows the value its own way.
	if (!out.suppress_value_popup(turn)) {
		show_popup(turn, now_ms, out);
	}
	if (turn.new_knob_pos == turn.old_knob_pos) {
		return;
	}

	const auto* sound = std::get_if<bind::SoundFocus>(&focus_.owner);
	const auto allows_tails = [&] {
		return facts != nullptr && sound != nullptr && sound->clip
		       && facts->allows_note_tails(sound->slot, sound->clip);
	};
	const bool tails_before = allows_tails();
	const int32_t new_value = ui::controls::value_of_knob(*address, info, turn.new_knob_pos);
	const int32_t pos = at_region ? static_cast<int32_t>(focus_.region.pos) : 0;
	if (sink == nullptr
	    || !sink->write_param(*address, new_value, pos, static_cast<int32_t>(focus_.region.length),
	                          ui::controls::Resolution::Knob)) {
		return; // refused: nothing changed, so nothing is fed back
	}
	out.value_written();
	turn.value_changed = true;
	turn.note_tails_changed = sound != nullptr && sound->clip && tails_before != allows_tails();

	send_midi_follow_feedback(TurnedParam{turn.param, *address, turn.new_knob_pos}, false);
	if (turn.note_tails_changed) {
		out.note_tails_changed();
	}
	potentially_make_it_harder_to_turn_knob(which_encoder, turn);
}

void ModKnobs::show_popup(const ModTurn& turn, uint32_t now_ms, KnobPresentation& out) {
	// The two patch sources, then the popup itself.
	deluge::instruments::classic::patch::PatchSource source1 = deluge::instruments::classic::patch::PatchSource::None;
	deluge::instruments::classic::patch::PatchSource source2 = deluge::instruments::classic::patch::PatchSource::None;
	if (bind::is_cable(turn.param)) {
		const deluge::instruments::classic::patch::CableTarget descriptor{
		    deluge::instruments::classic::cable_word_of(turn.param.target.id)};
		source1 = descriptor.bottom_source();
		if (!descriptor.has_just_one_source()) {
			source2 = descriptor.top_source();
		}
	}

	// What the popup reads of the owner: its effects' filter modes, its stutter, a MIDI track's CC names.
	// Copied, not pointed at: the popup shows it on a later tick.
	overlay::PopupContext context;
	if (const effects::EffectStates* fx = owner_effects()) {
		context.filter = fx->filter;
	}
	if (const bind::SoundFacts* const sound = port_of(ports_, &Ports::sound)) {
		context.envelopes = services::owner_envelope_modes(focus_, *sound);
	}
	context.stutter_quantized = owner_stutter_quantized();
	if (const auto* midi = std::get_if<bind::MidiFocus>(&focus_.owner); midi != nullptr && midi->clip) {
		context.midi_clip = true;
		const project::DocOutput* output = model_->output_structure.find(midi->track.output_id);
		if (output != nullptr && turn.param.target.space == ParamSpace::MIDI_CC) {
			if (const auto label = output->device->cc_labels.find(static_cast<uint8_t>(turn.param.target.id.value));
			    label != output->device->cc_labels.end()) {
				context.cc_label = label->second;
			}
		}
	}
	const ui::controls::Facts* const facts = port_of(ports_, &Ports::controls);
	context.stuttering = facts != nullptr && facts->stutter_active();
	out.show_value_popup(turn, source1, source2, context, now_ms);
}

void ModKnobs::show_followed(const deluge::project::PluginParam& param, int32_t knob_pos, uint32_t now_ms) {
	ModTurn turn;
	turn.param = param;
	turn.old_knob_pos = knob_pos;
	turn.new_knob_pos = knob_pos;
	show_popup(turn, now_ms, guest_);
	(void)guest_.take_result(); // the caller's frame repaints
}

bool ModKnobs::show_value_popup_on_shell(const ModTurn& turn, deluge::instruments::classic::patch::PatchSource source1,
                                         deluge::instruments::classic::patch::PatchSource source2,
                                         const overlay::PopupContext& context, uint32_t now_ms) {
	guest_.show_value_popup(turn, source1, source2, context, now_ms);
	const bool committed = !guest_.take_result().actions.empty();
	if (committed) {
		guest_.owe_frame();
	}
	return committed;
}

void ModKnobs::potentially_make_it_harder_to_turn_knob(int32_t which_encoder, const ModTurn& turn) {
	// main's `View::potentiallyMakeItHarderToTurnKnob`.
	if (which_encoder < 0 || which_encoder >= board_.slots) {
		return;
	}
	// A cable's middle is its raw -64, where its depth is 0 (`middleKnobPos`).
	const int32_t centre = ui::controls::centre_of(bind::is_cable(turn.param) ? ui::controls::KnobKind::Cable
	                                                                          : ui::controls::KnobKind::Param);
	if (turn.new_knob_pos == centre && turn.should_indicate_middle_value) {
		// `blinkKnobIndicator(whichModEncoder, isBipolar)` (`origin/main:src/deluge/hid/led/indicator_leds.h`), and the
		// knob held there: its next turn spends an edge leaving the middle (`ContinuousEncoder::holdAtCenter`).
		// Starting it ends the other knob's, which shows its level again.
		blink_ = IndicatorBlink{.knob = which_encoder, .bipolar = bind::is_bipolar(turn.param), .start_ms = now_ms_};
		// A knob turned by the board holds there; a turn from elsewhere (a learned MIDI knob) leaves no hold.
		if (turning_raw_ && static_cast<size_t>(which_encoder) < centre_holds_.size()) {
			centre_holds_[static_cast<size_t>(which_encoder)] = true;
		}
	}
	else {
		// `stopBlinkingKnobIndicator`
		if (blink_.has_value() && blink_->knob == which_encoder) {
			blink_.reset();
		}
	}
}

// -- The buttons -------------------------------------------------------------------------------

bool ModKnobs::mod_buttons_in_range() const {
	const bind::UiFacts* const ui = port_of(ports_, &Ports::ui);
	return ui == nullptr || ui->mod_buttons_in_range();
}

void ModKnobs::section_button(int32_t which_button, bool on, KnobPresentation& out) {
	// `View::modButtonAction` (`origin/main:src/deluge/gui/views/view.cpp`).

	// The automation editor ignores a mod button, except mod button 0 on the arranger's, which keeps
	// the VU meter toggleable there.
	const RootFacts root = root_facts_of(stack_);
	if (root.automation_editor && (!root.automation_on_arranger || which_button != 0)) {
		return;
	}
	release_centres();
	if (bind::has_no_knobs(focus_) || !bound()) {
		return;
	}
	ui::controls::Sink* const sink = port_of(ports_, &Ports::controls_sink);
	const ui::controls::Facts* const facts = port_of(ports_, &Ports::controls);

	// A MIDI track choosing its knob's CC: a mod button's press changes nothing, and its release ends the choice and
	// takes down the CC's name.
	if (selecting_cc_) {
		if (on) {
			return;
		}
		if (sink != nullptr) {
			(void)sink->midi_cc_select(focus_, selecting_knob_, false);
		}
		base::notify::notice_kind(base::notify::Notice::Kind::CancelPopup);
		selecting_cc_ = false;
		return;
	}

	// The button's rules (`View::modButtonAction` in `origin/main:src/deluge/gui/views/view.cpp`,
	// main's `ModControllable::modButtonAction`): the VU meter's toggle and the mode change come before the stutter's
	// end, which the popup reads, and a press the rules ignore does nothing.
	const ui::controls::SectionResult section = ui::controls::resolve_section(
	    focus_, static_cast<uint8_t>(mode()), which_button, on,
	    {.root_is_performance = root.performance,
		 .mod_button_ui_mode_in_range = mod_buttons_in_range(),
		 .root_is_clip_minder = root.clip_minder,
		 .keeps_stutter = ui::controls::section_keeps_stutter(*model_, focus_, static_cast<uint32_t>(which_button),
		                                                      facts != nullptr ? bind::app_page_sources(*facts, board_)
		                                                                       : bind::app_turn_sources(board_))});
	if (on && !section.taken) {
		return;
	}
	if (section.toggle_vu_meter) {
		focus_.vu_meter = !focus_.vu_meter;
	}
	if (on && section.taken && !root.clip_minder) {
		out.vu_sidebar_changed(); // the VU meter is offered only outside a clip minder
	}
	if (section.change_mode && sink != nullptr) {
		if (const auto owner = ui::controls::knob_mode_owner(focus_)) {
			(void)sink->knob_mode(*owner, static_cast<uint8_t>(which_button));
		}
	}
	if (section.end_stutter && sink != nullptr) {
		(void)sink->stutter(focus_, false);
	}
	if (!section.taken) {
		out.cancel_popup();
		return;
	}
	if (const std::string text = mod_button_popup(*model_, focus_, which_button, push_inputs(false)); !text.empty()) {
		out.popup_text(text);
	}
	rewrite_leds();
	blink_.reset(); // both indicators re-level, which ends a blink and holds the meter off
	hold_meter();
	out.mode_changed();
}

void ModKnobs::push(int32_t which_encoder, bool on, const PushContext& ctx, KnobPresentation& out) {
	// `View::modEncoderButtonAction` (`origin/main:src/deluge/gui/views/view.cpp`). Legacy's tail always reaches
	// `dealtWith`. LEARN refuses a press only: a release still ends what its press began (a MIDI CC choice).
	if ((ctx.learn && on) || bind::has_no_knobs(focus_) || !bound()) {
		return;
	}
	ui::controls::Sink* const sink = port_of(ports_, &Ports::controls_sink);

	// `View::modEncoderButtonAction_deleteAutomation` (`origin/main:src/deluge/gui/views/view.cpp`).
	if (ctx.shift && on) {
		const std::optional<ParamAddress> address = knob_address(which_encoder);
		const ui::controls::Facts* const facts = port_of(ports_, &Ports::controls);
		if (address && facts != nullptr && facts->param_value(*address).has_value() && sink != nullptr
		    && sink->delete_knob_automation(*address)) {
			out.popup(deluge::ui::l10n::TextId::AutomationDeleted);
		}
		return;
	}

	// `View::modEncoderButtonAction_changeModControllable` (`origin/main:src/deluge/gui/views/view.cpp`): the push's
	// table, sent to the sink.
	const KnobPush push = knob_push(*model_, focus_, which_encoder, on, push_inputs(ctx.mode_held));
	if (push.midi_cc_select) {
		// The instrument takes it from a clip minder with no UI mode active, its CC's name shown; a release ends it
		// and takes the name down.
		const bool was_selecting = selecting_cc_;
		const std::optional<ui::controls::MidiCcChoice> chosen =
		    sink != nullptr ? sink->midi_cc_select(focus_, which_encoder, on) : std::nullopt;
		selecting_cc_ = chosen.has_value() && on;
		selecting_knob_ = which_encoder;
		if (chosen.has_value()) {
			show_midi_cc(bind::MidiCcTurn{bind::MidiCcName{.name = chosen->name, .automated = chosen->automated}});
		}
		else if (!on && was_selecting) {
			base::notify::notice_kind(base::notify::Notice::Kind::CancelPopup);
		}
	}
	// A push that edited the instrument marks it, on a clip.
	bind::WriteSink* const writes = port_of(ports_, &Ports::writes);
	const bool applied = writes != nullptr && sink != nullptr && apply_push(*writes, *sink, focus_, push);
	if (applied && push.edited && is_clip_context(focus_)) {
		(void)sink->instrument_edited(focus_);
	}
	if (push.comp) {
		focus_.comp = *push.comp;
	}
	if (!push.popup.empty()) {
		out.popup_text(push.popup);
	}
	else if (!push.notice.empty()) {
		out.notice_text(push.notice);
	}
	if (&stack_.input_top() == static_cast<const deluge::ui::shell::Scene*>(&menu_scene())) {
		menu_scene().read_value_again();
	}
	// Both indicators re-level, which ends a blink
	// (`indicator_leds` (`origin/main:src/deluge/hid/led/indicator_leds.h`)' `actuallySetKnobIndicatorLevel` stops it)
	// and holds the meter off.
	blink_.reset();
	hold_meter();
	out.indicators_changed();
}

std::optional<ParamAddress> ModKnobs::knob_address(int32_t which_encoder) const {
	if (model_ == nullptr || std::holds_alternative<std::monostate>(focus_.owner)) {
		return std::nullopt;
	}
	const bind::KnobAssignment assignment =
	    playing_assignment(*model_, focus_, which_encoder, board_, port_of(ports_, &Ports::sound));
	if (const auto* address = std::get_if<ParamAddress>(&assignment.target)) {
		return *address;
	}
	return std::nullopt;
}

// -- The LEDs and the indicators -----------------------------------------------------------------

ModKnobs::IndicatorLevel ModKnobs::indicator_level(const ModIndicatorInfo& info, bool stuttering) {
	// `View::setKnobIndicatorLevel`'s arithmetic (`origin/main:src/deluge/gui/views/view.cpp`), over reads
	// the reads `indicator_info` made.
	IndicatorLevel out{};

	if (info.has_auto_param) {
		int32_t knob_pos = info.knob_pos;
		// The same "never drag a position that is already below the limit up"
		// clamp `calculateKnobPosForModEncoderTurn` uses, with the same two limits.
		const int32_t lower_limit = bind::is_cable(info.param) ? std::min(-192, knob_pos) : std::min(-64, knob_pos);
		knob_pos = std::clamp(knob_pos, lower_limit, 64);

		if (info.quantized_stutter && !stuttering) {
			// The five stutter rate buckets, each snapped to the position that lights that many of
			// the four segments: 4ths none, 8ths one, 16ths two, 32nds three, 64ths all four.
			if (knob_pos < -39) {
				knob_pos = -64;
			}
			else if (knob_pos < -14) {
				knob_pos = -32;
			}
			else if (knob_pos < 14) {
				knob_pos = 0;
			}
			else if (knob_pos < 39) {
				knob_pos = 32;
			}
			else {
				knob_pos = 64;
			}
		}
		knob_pos += plugin::kMaxKnobPosition / 2;

		if (bind::is_cable(info.param)) {
			knob_pos = ui::controls::fold_cable(knob_pos);
		}
		out.declared = true;
		// **The `uint8_t` is legacy's, not a narrowing this port introduces**, and the argument is made here at the
		// code rather than only on `IndicatorLevel::level`. `View::setKnobIndicatorLevel`
		// (`origin/main:src/deluge/gui/views/view.cpp`) carries `int32_t knobPos` right to its last line and hands it
		// to `setKnobIndicatorLevel(uint8_t whichKnob, uint8_t level, bool)`
		// (`origin/main:src/deluge/hid/led/indicator_leds.h`), so the value is truncated by an implicit conversion at
		// exactly this point. The `>> 5` and `& 31` of `actuallySetKnobIndicatorLevel` run on that already-truncated
		// parameter, not on the `int32_t` -- there is no wider legacy arithmetic to be faithful to. An explicit cast
		// where legacy has an implicit one is the same value and a visible one.
		out.level = static_cast<uint8_t>(knob_pos);
		out.bipolar = info.bipolar;
		return out;
	}

	if (info.non_existent_param) {
		out.declared = true;
		// Same implicit-narrowing point as above.
		out.level = static_cast<uint8_t>(info.non_existent_knob_pos + plugin::kMaxKnobPosition / 2);
		out.bipolar = false;
		return out;
	}
	if (info.patch_cable_default) {
		out.declared = true;
		out.level = 64; // "equals 0 (midpoint) in -128 to +128 range"
		out.bipolar = true;
		return out;
	}

	// Legacy's fourth case: no `autoParam`, `paramId != 255`, and it *is* just a param.
	//
	// @warning **Legacy defect (the fifth entry), recorded in `src/ui/scenes/README.md`'s "Defects this port found in
	//          shipping firmware".** `View::setKnobIndicatorLevel` (`origin/main:src/deluge/gui/views/view.cpp`)
	//          declares `int32_t knobPos;` with no initialiser (`View::setKnobIndicatorLevel`) and assigns it on three
	//          of its four paths -- an `autoParam`'s, a non-existent param's and a patch cable's default -- leaving it
	//          **uninitialised** on this one. It is then passed to
	//          `indicator_leds::setKnobIndicatorLevel` (`origin/main:src/deluge/hid/led/indicator_leds.h`), which
	//          truncates it to `uint8_t` and lights the gold knob's four-segment column from it: undefined behaviour
	//          with a visible symptom. There is no behaviour to preserve, so nothing is declared here and the knob
	//          keeps whatever it was last showing -- the shell's own rule for an undeclared indicator (`Shell::flush`)
	//          and the only defined thing to do. Not annotated in `origin/main:src/deluge/gui/views/view.cpp` itself;
	// see the sibling @warning above.
	return out;
}

bool ModKnobs::indicator_blinking(int32_t which_encoder) const {
	return blink_.has_value() && blink_->knob == which_encoder
	       && (now_ms_ - blink_->start_ms) < deluge::ui::widgets::core::kKnobIndicatorBlinkMs;
}

ModIndicatorInfo ModKnobs::indicator_info(int32_t which_encoder) const {
	// The reads `View::setKnobIndicatorLevel` (`origin/main:src/deluge/gui/views/view.cpp`) makes, from the records and
	// the facts.
	ModIndicatorInfo out{};
	if (model_ == nullptr) {
		return out; // no song: nothing to read, so nothing is declared
	}
	const ui::controls::Facts* const facts = port_of(ports_, &Ports::controls);
	const bind::TrackFacts* const tracks = port_of(ports_, &Ports::tracks);
	const bind::KnobAssignment assignment =
	    playing_assignment(*model_, focus_, which_encoder, board_, port_of(ports_, &Ports::sound));
	if (const auto* comp = std::get_if<bind::CompArm>(&assignment.target)) {
		const effects::EffectStates* fx =
		    tracks != nullptr ? tracks->chain_effects(project::ChainAddress{.kind = project::ChainAddress::Kind::SONG})
			                  : nullptr;
		out.non_existent_param = true;
		out.non_existent_knob_pos = fx != nullptr ? comp_knob_pos(*comp, *fx) : -64;
		return out;
	}
	const auto* address = std::get_if<ParamAddress>(&assignment.target);
	if (address == nullptr && std::holds_alternative<bind::MidiFocus>(focus_.owner)) {
		// A MIDI knob that sends nothing, or a MIDI track with no clip, shows at its midpoint (legacy's param 0).
		out.patch_cable_default = true;
		return out;
	}
	if (address == nullptr) {
		// A chain's knob with no param on this button shows at the bottom (`getKnobPosForNonExistentParam`).
		out.non_existent_param = true;
		out.non_existent_knob_pos = -64;
		return out;
	}
	const std::optional<int32_t> value =
	    facts != nullptr ? facts->param_value_shown(*address, focus_.region.pos) : std::nullopt;
	// A MIDI clip's CC or expression lane it has not made yet shows as one at 0 (legacy makes it to show it); a cable
	// the sound does not hold yet shows at its midpoint.
	const bool lane = address->space != ParamSpace::ENGINE;
	if (!value && !lane) {
		out.patch_cable_default = true;
		return out;
	}
	out.param = bind::plugin_param_of(assignment.plugin, *address);
	const deluge::plugin::ParamInfo* info = bind::info_of(out.param);
	out.has_auto_param = true;
	out.knob_pos = ui::controls::knob_pos_of(*address, info, value.value_or(0));
	out.bipolar = ui::controls::bipolar(*address, info);
	if (info != nullptr && info->file_name == "stutterRate") {
		out.quantized_stutter = owner_stutter_quantized();
	}
	return out;
}

void ModKnobs::declare_indicators(deluge::ui::widgets::core::LedFrame& frame) {
	// `View::setKnobIndicatorLevels`.
	// No root UI: an empty scene stack.
	if (stack_.depth() == 0) {
		return;
	}
	if (root_facts_of(stack_).automation_editor) {
		return; // the automation editor's own display owns the columns
	}
	// A focus the model forgot (a song swap) points at nothing, as legacy's knobs on no current song do.
	if (std::holds_alternative<std::monostate>(focus_.owner) || !bound() || !focus_kept()) {
		// `indicator_leds::clearKnobIndicatorLevels()` (`origin/main:src/deluge/hid/led/indicator_leds.h`).
		for (int32_t k = 0; k < board_.slots; k++) {
			(void)frame.indicator(static_cast<deluge::ui::widgets::core::IndicatorId>(k),
			                      deluge::ui::widgets::core::knob_indicator_levels(0, false));
		}
		return;
	}
	const ui::controls::Facts* const facts = port_of(ports_, &Ports::controls);
	const bool stuttering = facts != nullptr && facts->stutter_active();
	for (int32_t k = 0; k < board_.slots; k++) {
		if (k == kMeterKnob && meter_.has_value() && metering()) {
			(void)frame.indicator(static_cast<deluge::ui::widgets::core::IndicatorId>(k),
			                      deluge::ui::widgets::core::knob_indicator_levels(*meter_, false));
			continue;
		}
		if (blink_.has_value() && blink_->knob == k && indicator_blinking(k)) {
			// A blinking knob is driven by its blink's phase.
			(void)frame.indicator(
			    static_cast<deluge::ui::widgets::core::IndicatorId>(k),
			    deluge::ui::widgets::core::knob_indicator_blink(now_ms_ - blink_->start_ms, blink_->bipolar));
			continue;
		}
		const IndicatorLevel level = indicator_level(indicator_info(k), stuttering);
		if (level.declared) {
			(void)frame.indicator(static_cast<deluge::ui::widgets::core::IndicatorId>(k),
			                      deluge::ui::widgets::core::knob_indicator_levels(level.level, level.bipolar));
		}
	}
}

void ModKnobs::leds(deluge::ui::widgets::core::LedFrame& frame) {
	// main's `View::setModLedStates` (`origin/main:src/deluge/gui/views/view.cpp`).
	const bool its_the_song = !is_clip_context(focus_); // `itsTheSong`
	const int32_t mod_knob_mode = mode();

	constexpr deluge::ui::widgets::core::LedState kOff{deluge::ui::widgets::core::LedState::Kind::Off, 0, 0};
	constexpr deluge::ui::widgets::core::LedState kOn{deluge::ui::widgets::core::LedState::Kind::On, 0, 0};
	// `indicator_leds::blinkLed(led)`'s defaults (`origin/main:src/deluge/hid/led/indicator_leds.h`): `numBlinks` 255
	// (i.e. forever) on the normal blink every `blinkingType` 0 LED shares, MenuScene's BACK and LEARN among them.
	constexpr deluge::ui::widgets::core::LedState kBlink =
	    deluge::ui::widgets::core::LedState::shared(deluge::ui::widgets::core::BlinkRate::Normal);
	bool normal_blinks = false; // a `blinkLed(led)` main's call makes
	bool fast_blinks = false;   // a `blinkLed(led, 255, 1)`

	for (int32_t i = 0; i < board_.sections; i++) {
		const bool on = (i == mod_knob_mode);
		deluge::ui::widgets::core::LedState state = kOff;
		if (its_the_song && on && mod_knob_mode == 0 && focus_.vu_meter) {
			state = kBlink; // the volume mod LED blinks while the VU meter is up
			normal_blinks = true;
		}
		else if (root_facts_of(stack_).automation_editor) {
			state = kOff; // every mod LED off in the automation editor
		}
		else {
			state = on ? kOn : kOff;
		}
		(void)frame.set(static_cast<deluge::ui::widgets::core::LedId>(static_cast<uint8_t>(ButtonId::Mod0) + i), state);
	}

	// AFFECT ENTIRE, CLIP and SESSION: by where the knobs point, from the root view's answers.
	if (const bind::ViewLeds* const view_leds = port_of(ports_, &Ports::view_leds)) {
		using deluge::ui::widgets::core::LedId;
		const bind::ViewLedFacts f = view_leds->facts();
		const bool affect_entire = its_the_song ? f.song_affect_entire : f.clip_affect_entire;
		(void)frame.set(static_cast<LedId>(ButtonId::AffectEntire), affect_entire ? kOn : kOff);
		// On the song CLIP is out but for automation; on a clip it is lit, blinking while the clip shows automation.
		const bool clip_blinks = its_the_song ? f.clip_blinks_on_song : f.clip_shows_automation;
		normal_blinks = normal_blinks || clip_blinks;
		const deluge::ui::widgets::core::LedState lit = its_the_song ? kOff : kOn;
		(void)frame.set(static_cast<LedId>(ButtonId::Clip), clip_blinks ? kBlink : lit);
		if (!its_the_song) {
			(void)frame.set(static_cast<LedId>(ButtonId::Session), kOff);
		}
		else if (f.session != bind::SessionLed::Untouched) {
			normal_blinks = normal_blinks || f.session == bind::SessionLed::Blink;
			fast_blinks = f.session == bind::SessionLed::FastBlink;
			// `blinkLed(SESSION_VIEW, 255, 1)` while the arrangement records is the fast blink.
			constexpr deluge::ui::widgets::core::LedState kFastBlink =
			    deluge::ui::widgets::core::LedState::shared(deluge::ui::widgets::core::BlinkRate::Fast);
			const deluge::ui::widgets::core::LedState blinking =
			    f.session == bind::SessionLed::Blink ? kBlink : kFastBlink;
			(void)frame.set(static_cast<LedId>(ButtonId::Session), f.session == bind::SessionLed::On ? kOn : blinking);
		}
	}

	if (output_type_.has_value()) {
		// The last type change's LEDs (`View::drawOutputNameFromDetails`); scenes over these declare their own.
		using deluge::ui::widgets::core::LedId;
		for (const auto& [kind, button] :
		     {std::pair{project::TrackKind::SYNTH, ButtonId::Synth}, std::pair{project::TrackKind::KIT, ButtonId::Kit},
		      std::pair{project::TrackKind::MIDI_OUT, ButtonId::Midi},
		      std::pair{project::TrackKind::CV, ButtonId::Cv}}) {
			const bool blinks = output_type_->blink == kind;
			normal_blinks = normal_blinks || blinks;
			(void)frame.set(static_cast<LedId>(button), blinks ? kBlink : kOff);
		}
		(void)frame.set(static_cast<LedId>(ButtonId::Keyboard), output_type_->keyboard ? kOn : kOff);
		(void)frame.set(static_cast<LedId>(ButtonId::Scale), output_type_->scale ? kOn : kOff);
		(void)frame.set(static_cast<LedId>(ButtonId::CrossScreen), output_type_->cross_screen ? kOn : kOff);
		if (std::exchange(output_type_restart_, false) && output_type_->blink.has_value()) {
			frame.restart(deluge::ui::widgets::core::BlinkRate::Normal, true);
		}
	}

	if (std::exchange(leds_rewritten_, false)) {
		if (normal_blinks) {
			frame.restart(deluge::ui::widgets::core::BlinkRate::Normal, true, leds_rewritten_at_);
		}
		if (fast_blinks) {
			frame.restart(deluge::ui::widgets::core::BlinkRate::Fast, true, leds_rewritten_at_);
		}
	}

	declare_indicators(frame);
}

void ModKnobs::send_midi_follow_feedback(const std::optional<TurnedParam>& param, bool is_automation) {
	// `View::sendMidiFollowFeedback`.
	bind::MidiFeedback* const feedback = port_of(ports_, &Ports::midi_feedback);
	if (feedback == nullptr || !feedback->enabled()) {
		return;
	}
	if (!is_clip_context(focus_)) { // don't send feedback for song params
		return;
	}
	if (param) {
		// In a global effectable's context only its own params are followed, elsewhere a sound's.
		const deluge::project::OwnerPlugin owner = feedback->global_effectable_context()
		                                               ? deluge::project::OwnerPlugin::GLOBAL_EFFECTABLE
		                                               : deluge::project::OwnerPlugin::INSTRUMENT;
		const std::optional<deluge::project::ParamTarget> target =
		    deluge::ui::controls::follow_target(owner, param->param, deluge::host::params::has_engine_param);
		if (const std::optional<uint8_t> cc_number = target ? feedback->cc_of(owner, *target) : std::nullopt) {
			feedback->send(*cc_number, param->knob_pos);
		}
	}
	else {
		feedback->send_all(is_automation);
	}
}

// -- Time --------------------------------------------------------------------------------------

void ModKnobs::tick(uint32_t now_ms, uint32_t /*dt_ms*/) {
	now_ms_ = now_ms;
	read_meter();

	// The fact that brought the write repaints this frame, which draws the popup.
	if (const std::optional<project::FollowedWrite> write = std::exchange(followed_, std::nullopt)) {
		show_followed(write->param, write->knob_pos, now_ms);
	}

	if (std::exchange(automation_noticed_, false)) {
		take_played_automation(now_ms);
	}

	if (automation_display_ms_.has_value() && static_cast<int32_t>(now_ms - *automation_display_ms_) >= 0) {
		automation_display_ms_.reset();
		if (bind::PlayedAutomation* const shown = port_of(ports_, &Ports::played_automation)) {
			shown->show(automation_updates_mod_levels_);
		}
	}

	if (automation_feedback_ms_.has_value() && static_cast<int32_t>(now_ms - *automation_feedback_ms_) >= 0) {
		automation_feedback_ms_.reset();
		if (bind::MidiFeedback* const feedback = port_of(ports_, &Ports::midi_feedback)) {
			feedback->send_automation();
		}
	}
}

void ModKnobs::take_played_automation(uint32_t now_ms) {
	const uint8_t notice = project::take_param_automation();
	if (notice == 0) {
		return;
	}
	// A change to the sound menu's params counts only while the menu is open.
	const bind::PlayedAutomation* const shown = port_of(ports_, &Ports::played_automation);
	if ((notice & project::kParamNoticeKnobs) == 0 && (shown == nullptr || !shown->sound_menu_open())) {
		return;
	}
	// One show and one feedback send for the changes a window gathers; any of them may ask the show to re-level.
	const bool mod_levels = (notice & project::kParamNoticeModLevels) != 0;
	if (!automation_display_ms_.has_value()) {
		automation_updates_mod_levels_ = mod_levels;
		automation_display_ms_ = now_ms + kAutomationTimerMs;
	}
	else if (mod_levels) {
		automation_updates_mod_levels_ = true;
	}
	if (!automation_feedback_ms_.has_value()) {
		automation_feedback_ms_ = now_ms + kAutomationTimerMs;
	}
}

bool ModKnobs::metering() const {
	return !is_clip_context(focus_) && focus_.comp.editing && mode() == kCompressorMode;
}

void ModKnobs::hold_meter() {
	meter_held_until_ms_ = now_ms_ + kMeterHoldMs;
	meter_.reset();
}

void ModKnobs::read_meter() {
	// `SessionView::potentiallyUpdateCompressorLEDs`: every fifth graphics routine while the meter runs.
	if (!metering()) {
		meter_.reset();
		meter_due_ms_.reset();
		return;
	}
	if (meter_due_ms_.has_value() && static_cast<int32_t>(now_ms_ - *meter_due_ms_) < 0) {
		return;
	}
	meter_due_ms_ = now_ms_ + kMeterReadMs;
	if (meter_held_until_ms_.has_value() && static_cast<int32_t>(now_ms_ - *meter_held_until_ms_) < 0) {
		return; // `setMeterLevel` writes nothing while the knob's own level holds
	}
	meter_held_until_ms_.reset();
	const ui::controls::Facts* const facts = port_of(ports_, &Ports::controls);
	if (const std::optional<uint8_t> level = facts != nullptr ? facts->compressor_meter() : std::nullopt) {
		meter_ = *level;
	}
}

std::optional<uint32_t> ModKnobs::next_timer() const {
	std::optional<uint32_t> next;
	const auto consider = [&](const std::optional<uint32_t>& deadline) {
		if (!deadline.has_value()) {
			return;
		}
		const int32_t remaining = static_cast<int32_t>(*deadline - now_ms_);
		const uint32_t clamped = remaining > 0 ? static_cast<uint32_t>(remaining) : 0;
		if (!next.has_value() || clamped < *next) {
			next = clamped;
		}
	};
	consider(automation_display_ms_);
	consider(automation_feedback_ms_);
	consider(metering() ? std::optional{meter_due_ms_.value_or(now_ms_)} : std::nullopt);
	// A blinking indicator needs a frame every half-period, and one more when the flash ends and
	// the ordinary level comes back
	// (`indicator_leds::blinkKnobIndicatorLevelTimeout` (`origin/main:src/deluge/hid/led/indicator_leds.h`)'s 20 ms
	// re-arm).
	if (blink_.has_value() && indicator_blinking(blink_->knob)) {
		const uint32_t elapsed = now_ms_ - blink_->start_ms;
		const uint32_t to_next_half = deluge::ui::widgets::core::kKnobIndicatorBlinkHalfMs
		                              - (elapsed % deluge::ui::widgets::core::kKnobIndicatorBlinkHalfMs);
		if (!next.has_value() || to_next_half < *next) {
			next = to_next_half;
		}
	}
	return next;
}

} // namespace deluge::ui::scenes::services
