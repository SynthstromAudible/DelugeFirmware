/// @file
/// @brief The host's `AutomationEdits`: the automation editor's lane edits over the current song, as Edits, and the
///        editor's own clipboard.
///
/// A lane is written by its address exactly (`SetParamValue::Resolve::EXACT`, never the take the arrangement records
/// into), a cable its sound does not hold yet made first, in the write's own undo step. A knob position (the display
/// position less 64; not fixed point) becomes the lane's stored word (Q31, Q30 for a cable's depth) here, through the
/// param's knob mapping. The region writes join the open note-edit step, so a gesture's writes undo together; a paste,
/// a clear and a clear of every lane each open their own. The two-pad line keys its values through the FPU
/// (`float`), and the view's columns divide only there.

#include "gui/ui/shell_host/automation_edits.h"
#include "gui/ui/shell_host/knob_focus.h"
#include "gui/ui/shell_host/note_edits.h"

#include "gui/ui/shell_host/automation_lanes.h"

#include "definitions_cxx.hpp"
#include "gui/l10n/strings.h"
#include "gui/ui/ui.h"
#include "instruments/classic/cable_records.h"
#include "instruments/classic/cables.h"
#include "instruments/classic/mod_matrix.h"
#include "memory/memory_allocator_interface.h"
#include "model/action/action.h"
#include "model/action/action_logger.h"
#include "model/clip/clip.h"
#include "model/control_write.h"
#include "model/edits/cable_model.h"
#include "model/edits/clear_clip.h"
#include "model/edits/clear_song_automation.h"
#include "model/edits/clip_address_for.h"
#include "model/edits/delete_param_automation.h"
#include "model/edits/edit.h"
#include "model/edits/edit_cable.h"
#include "model/edits/expression_set.h"
#include "model/edits/midi_cc_model.h"
#include "model/edits/paste_param_automation.h"
#include "model/edits/reversible_edit.h"
#include "model/edits/set_param_value.h"
#include "model/edits/setting_edit.h"
#include "model/edits/shift_lane.h"
#include "model/model_stack.h"
#include "model/project_bridge/lane_target.h"
#include "model/project_bridge/param_ids.h"
#include "model/project_bridge/param_stack.h"
#include "model/song/song.h"
#include "modulation/action/action_type.h"
#include "modulation/automation/auto_param.h"
#include "modulation/automation/copied_param_automation.h"
#include "modulation/automation/lane_ops.h"
#include "modulation/params/param_behaviour.h"
#include "modulation/patch/patch_cable.h"
#include "modulation/patch/patch_cable_set.h"
#include "playback/mode/playback_mode.h"
#include "playback/playback_handler.h"
#include "processing/players/playing_value.h"
#include "project/clip_address.h"
#include "project/interpolation.h"
#include "project/note_params.h"
#include "project/param_address.h"
#include "project/param_automation.h"
#include "serialization/value.h"
#include "synth/modulation/cable.h"
#include "ui/scenes/bind/ports/automation_edits.h"
#include "ui/scenes/bind/ports/automation_facts.h"
#include "ui/scenes/bind/ports/automation_types.h"
#include "util/notify.h"

#include "modulation/action/action_type.h"
#include "plugin/types/param.h"
#include "project/clip_address.h"
#include "project/param_address.h"
#include "project/param_node.h"
#include "synth/modulation/patch_source.h"
#include "ui/scenes/bind/ports/automation_facts.h"
#include "ui/scenes/bind/ports/automation_types.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <iterator>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace deluge::gui::shell_host::automation {

namespace {

namespace bind = deluge::ui::scenes::bind;
using project::Interpolation;
using project::OwnerId;
using project::ParamAddress;

/// The lane @p address names as it stands, nothing made; none where the song holds no such param (a MIDI clip's CC
/// or a cable it does not hold yet included).
std::optional<bridge::LaneTarget> lane_as_is(const ParamAddress& address) {
	return lane_shown(address);
}

/// The cable whose depth a cable depth address names, on the sound the address is in.
struct CableToMake {
	ParamAddress owner;
	PatchSource source;
	deluge::synth::CableTarget target;
	bool added; ///< the sound's cable list lacks it: making it adds it
};

/// The cable @p address's depth needs before an edit can write it; none where @p address names no cable depth, its
/// owner is no sound, or the sound's cables are full.
std::optional<CableToMake> cable_to_make(const ParamAddress& address) {
	if (address.space != project::ParamSpace::ENGINE || !instruments::classic::is_cable_depth(address.id)) {
		return std::nullopt;
	}
	CableToMake out{.owner = {.owner = address.owner, .clip_id = address.clip_id}};
	PatchCableSet::dissectParamId(bridge::cableWordOf(address.id), &out.target, &out.source);
	const std::optional<edits::cables::Store> store = edits::cables::store_at(*currentSong, out.owner);
	if (!store) {
		return std::nullopt;
	}
	const instruments::classic::CableRecords cables = edits::cables::records_of(store->cables);
	out.added = instruments::classic::needs_cable(cables, out.source, out.target);
	const deluge::synth::CableRecord cable{
	    out.source, out.target, static_cast<deluge::synth::CablePolarity>(PatchCable::getDefaultPolarity(out.source))};
	if (out.added && !instruments::classic::begin_add(cables, cable)) {
		return std::nullopt;
	}
	return out;
}

/// Whether an edit could make the lane @p address names, which its owner does not hold yet: a CC its MIDI clip lacks,
/// a cable its sound's cables still take, or an expression lane of an owner with no expression set, as
/// lane_for_edit() makes them.
bool lane_makeable(const ParamAddress& address) {
	return cc_to_make(address)
	       || (currentSong != nullptr
	           && (cable_to_make(address) || bridge::expression_set_missing(*currentSong, address)));
}

/// The step an edit's writes record into, which the cable it makes joins first.
struct EditStep {
	ActionType type;
	ActionAddition addition;
};

/// The lane an edit of @p address writes, and whether a step was opened for it.
struct EditLane {
	bridge::LaneTarget lane;
	bool step_opened;
};

/// The lane an edit of @p address writes, by its address exactly; none where the song holds no such param. Only an
/// edit makes a lane: a cable its sound does not hold yet (at zero depth), or a CC its MIDI clip does not, is made
/// first inside the step the edit's writes record into, which @p step opens or joins (with none, the add goes where
/// the model edit records it: the open step, else a parameter change), so one undo takes back the lane's make and the
/// writes together. Nothing is made, and no step is left, where the lane cannot be made, so the redo history stays.
/// An expression lane whose owner holds no expression set yet gets the set the same way, inside the edit's step.
std::optional<EditLane> lane_for_edit(const ParamAddress& address, std::optional<EditStep> step) {
	if (std::optional<bridge::LaneTarget> lane = lane_as_is(address)) {
		return EditLane{.lane = *lane, .step_opened = false};
	}
	if (const std::optional<uint8_t> cc = cc_to_make(address)) {
		const bool opened = step && actionLogger.getNewAction(step->type, step->addition) != nullptr;
		(void)edits::midi_ccs::ensure(*currentSong, {.owner = address.owner, .clip_id = address.clip_id}, *cc);
		if (std::optional<bridge::LaneTarget> lane = lane_as_is(address)) {
			return EditLane{.lane = *lane, .step_opened = opened};
		}
		if (opened) {
			actionLogger.drop_newest_step_if_empty();
		}
		return std::nullopt;
	}
	if (currentSong == nullptr) {
		return std::nullopt;
	}
	const std::optional<CableToMake> cable = cable_to_make(address);
	if (!cable) {
		if (!bridge::expression_set_missing(*currentSong, address)) {
			return std::nullopt;
		}
		const bool opened = step && actionLogger.getNewAction(step->type, step->addition) != nullptr;
		if (edits::make_expression_set(*currentSong, address)) {
			if (std::optional<bridge::LaneTarget> lane = lane_as_is(address)) {
				return EditLane{.lane = *lane, .step_opened = opened};
			}
		}
		if (opened) {
			actionLogger.drop_newest_step_if_empty();
		}
		return std::nullopt;
	}
	const bool opened = cable->added && step && actionLogger.getNewAction(step->type, step->addition) != nullptr;
	const std::optional<bridge::LaneTarget> lane =
	    edits::cableDepthLaneForEdit(*currentSong, cable->owner, cable->source, cable->target);
	if (!lane || lane->auto_param == nullptr) {
		if (opened) {
			actionLogger.drop_newest_step_if_empty();
		}
		return std::nullopt;
	}
	return EditLane{.lane = *lane, .step_opened = opened};
}

/// The lane a write of the knobs or the pads lands in, made as lane_for_edit() makes it, in the step the write's Edit
/// records into: `SetParamValue`'s region write joins the note-edit step (NOTE_EDIT, ALLOWED); its @p scalar write
/// (no region) joins the parameter-change step `recordUnautomatedParamChange` takes, which while the song records is
/// the pass's own, found as recordCableEdit finds it. A change to either Edit's step is a change here too.
std::optional<bridge::LaneTarget> lane_to_write(const ParamAddress& address, bool scalar = false) {
	std::optional<EditStep> step = EditStep{.type = ActionType::NOTE_EDIT, .addition = ActionAddition::ALLOWED};
	if (scalar) {
		const ActionType type = actionLogger.getParameterChangeActionType();
		step = type == ActionType::RECORD ? std::nullopt
		                                  : std::optional{EditStep{.type = type, .addition = ActionAddition::ALLOWED}};
	}
	const std::optional<EditLane> found = lane_for_edit(address, step);
	return found ? std::optional{found->lane} : std::nullopt;
}

/// @p address's owner's instrument marked edited, as a gold knob marks it (the song's own lanes mark nothing).
void mark_edited(const ParamAddress& address) {
	if (address.owner.kind == OwnerId::Kind::SONG) {
		return;
	}
	if (::Clip* const clip = clip_of(address.owner, address.clip_id)) {
		clip->instrumentBeenEdited();
	}
}

/// One lane and its address, for the writes of one gesture.
class LaneWriter {
public:
	LaneWriter(const ParamAddress& address, const bridge::LaneTarget& lane) : address_(address), lane_(lane) {}
	LaneWriter(const LaneWriter&) = delete;
	LaneWriter& operator=(const LaneWriter&) = delete;

	/// The lane's stored word for knob position @p knob.
	[[nodiscard]] int32_t value_of_knob(int32_t knob) const {
		return deluge::modulation::params::value_for_knob(lane_.kind, lane_.param_id, knob);
	}

	/// The effective length the lane spans.
	[[nodiscard]] int32_t length() const { return effective_length(address_, lane_); }

	/// @p region set to @p value, a node pinned on each side at the lane's value there, whole, past the range where the
	/// curve is (#5425's holdRegionValue); each pin joins as the lane's own nodes around the region join, the region as
	/// @p interpolation says.
	void write_pinned(bind::LaneRegion region, int32_t value, Interpolation interpolation) {
		const Interpolation pins{.ramp_in = node_ramps(region.pos, true), .ramp_out = node_ramps(region.pos, false)};
		using Write = edits::SetParamValue::Write;
		if (const int32_t left = region.pos - kParamNodeWidth; left >= 0) {
			write({.pos = left, .length = kParamNodeWidth}, players::valuePossiblyAtPos(lane_, left), pins,
			      Write::HOLD);
		}
		if (const int32_t right = region.pos + kParamNodeWidth; right < length()) {
			write({.pos = right, .length = kParamNodeWidth}, players::valuePossiblyAtPos(lane_, right), pins,
			      Write::HOLD);
		}
		write(region, value, interpolation);
	}

	/// @p region set to @p value, joined as @p interpolation says; @p write HOLD holds the lane's own value there.
	void write(bind::LaneRegion region, int32_t value, Interpolation interpolation,
	           edits::SetParamValue::Write write = edits::SetParamValue::Write::USER) const {
		edits::Context ctx{*currentSong, currentSong->project};
		edits::SetParamValue edit{address_, value, region.pos,   region.length, edits::SetParamValue::Resolve::EXACT,
		                          true,     write, interpolation};
		(void)edits::apply(ctx, edit);
	}

private:
	/// Whether the lane's node before @p pos (@p before) or at or after it ramps; a lane with no nodes steps.
	[[nodiscard]] bool node_ramps(int32_t pos, bool before) const {
		const project::DocAutoParam* const doc = bridge::doc_of(lane_);
		if (doc == nullptr || doc->nodes().empty()) {
			return false;
		}
		const auto count = static_cast<int32_t>(std::ssize(doc->nodes()));
		int32_t right = doc->nodes().firstAtOrAfter(pos + (before ? 0 : 1));
		if (right >= count) {
			right = 0;
		}
		const int32_t left = right > 0 ? right - 1 : count - 1;
		return doc->nodes()[before ? left : right].interpolated();
	}

	ParamAddress address_;
	bridge::LaneTarget lane_;
};

/// The column of @p columns starting at or holding @p pos, among the grid's columns; none past them. A column a
/// triplets view leaves undefined holds no tick.
std::optional<int32_t> column_at(const Columns& columns, int32_t pos) {
	for (int32_t x = 0; x < static_cast<int32_t>(bind::kLaneColumns); ++x) {
		if (columns.pos(x) <= pos && pos < columns.pos(x + 1)) {
			return x;
		}
	}
	return std::nullopt;
}

void popup(l10n::String text) {
	(void)deluge::base::notify::notice_popup(text, 0, false);
}

class HostAutomationEdits final : public bind::AutomationEdits {
public:
	void write_region(const ParamAddress& address, bind::LaneRegion region, int32_t knob,
	                  Interpolation interpolation) override {
		const ParamAddress at = lane_address(address);
		const std::optional<bridge::LaneTarget> lane = lane_to_write(at);
		if (!lane) {
			return;
		}
		LaneWriter writer{at, *lane};
		writer.write_pinned(region, writer.value_of_knob(knob), interpolation);
		mark_edited(at);
	}

	void fill_linear(const ParamAddress& address, bind::LanePoint from, bind::LanePoint to, bind::LaneWindow window,
	                 Interpolation interpolation) override {
		const ParamAddress at = lane_address(address);
		const std::optional<bridge::LaneTarget> lane = lane_to_write(at);
		if (!lane) {
			return;
		}
		LaneWriter writer{at, *lane};
		const int32_t length = writer.length();
		const Columns columns = Columns::over(window);
		const std::optional<int32_t> first = column_at(columns, from.pos);
		const std::optional<int32_t> last = column_at(columns, to.pos);
		if (length <= 0 || to.pos > length || !first || !last || *last <= *first) {
			return;
		}
		// The ends, one node wide each and pinned as a single pad's region is: the first column's first node and the
		// second column's last (the effective length's last, for a column it cuts or starts at).
		const int32_t end = std::min(length, columns.pos(*last + 1)) - kParamNodeWidth;
		writer.write_pinned({.pos = from.pos, .length = kParamNodeWidth}, writer.value_of_knob(from.knob),
		                    Interpolation::step());
		writer.write_pinned({.pos = end, .length = kParamNodeWidth}, writer.value_of_knob(to.knob),
		                    Interpolation::step());
		// Each column from the first to the last keyed on the line between the ends, in display positions, the ends'
		// own columns past and before their nodes. A second column starting at the effective length writes nothing.
		const auto from_display = static_cast<float>(from.knob + kKnobOffset);
		const auto to_display = static_cast<float>(to.knob + kKnobOffset);
		const auto from_pos = static_cast<float>(from.pos);
		const auto end_pos = static_cast<float>(end);
		const float slope = (to_display - from_display) / ((end_pos - from_pos) / kParamNodeWidth);
		for (int32_t x = *first; x <= *last; ++x) {
			int32_t start = columns.pos(x);
			int32_t width = columns.width(x, length);
			if (x == *first) {
				start += kParamNodeWidth;
				width -= kParamNodeWidth;
			}
			else if (x == *last) {
				width -= kParamNodeWidth;
			}
			const float display =
			    std::round(from_display + (((static_cast<float>(start) - from_pos) / kParamNodeWidth) * slope));
			const int32_t knob = static_cast<int32_t>(display) - kKnobOffset;
			writer.write({.pos = start, .length = width}, writer.value_of_knob(knob), interpolation);
		}
		mark_edited(at);
	}

	void write_at_knobs(const ParamAddress& address, int32_t knob) override {
		const ParamAddress at = lane_address(address);
		if (knobs_elsewhere(at)) {
			return;
		}
		// What the knobs turn is made as a knob's scalar write makes it, then written as a gold knob writes it
		const std::optional<bridge::LaneTarget> lane = lane_to_write(at, true);
		if (!lane) {
			return;
		}
		const LaneWriter writer{at, *lane};
		(void)model::control_write(
		    *currentSong, {.address = at, .value = writer.value_of_knob(knob), .source = model::ControlSource::Editor},
		    {});
	}

	void make_lane(const ParamAddress& address) override {
		const ParamAddress at = lane_address(address);
		if (currentSong == nullptr || lane_as_is(at)) {
			return;
		}
		// No step opened: the add is recorded as cableDepthLaneForEdit records it, a parameter change
		if (const std::optional<CableToMake> cable = cable_to_make(at)) {
			(void)edits::cableDepthLaneForEdit(*currentSong, cable->owner, cable->source, cable->target);
		}
	}

	void begin_hold() override { enterUIMode(UI_MODE_NOTES_PRESSED); }

	void end_hold() override {
		deluge::gui::shell_host::set_mod_region();
		actionLogger.closeAction(ActionType::NOTE_EDIT);
		exitUIMode(UI_MODE_NOTES_PRESSED);
	}

	void x_hold(bool held) override {
		if (held) {
			enterUIMode(UI_MODE_HOLDING_HORIZONTAL_ENCODER_BUTTON);
		}
		else {
			exitUIMode(UI_MODE_HOLDING_HORIZONTAL_ENCODER_BUTTON);
		}
	}

	void shift(const ParamAddress& address, int32_t ticks) override {
		const ParamAddress at = lane_address(address);
		const std::optional<bridge::LaneTarget> lane = lane_as_is(at);
		if (!lane) {
			return;
		}
		// One step per run of the encoder: the run's shifts of the lane merge into one inverse
		edits::Context ctx{*currentSong, currentSong->project};
		edits::ShiftLane edit{at, ticks, effective_length(at, lane)};
		(void)edits::apply(ctx, edit,
		                   edits::StepOpening{.type = ActionType::CLIP_HORIZONTAL_SHIFT,
		                                      .addition = ActionAddition::ALLOWED,
		                                      .join_same_scope_only = true});
	}

	void clear(const ParamAddress& address) override {
		const ParamAddress at = lane_address(address);
		if (!lane_as_is(at)) {
			// A lane the owner does not hold yet holds no automation: nothing to delete, nothing made. The popup shows
			// where an edit could make the lane, as main's lookup makes it and then deletes its empty automation; a
			// lane none could make (a cable the full mod matrix refuses) shows none.
			if (lane_makeable(at)) {
				popup(l10n::String::STRING_FOR_AUTOMATION_DELETED);
			}
			return;
		}
		edits::Context ctx{*currentSong, currentSong->project};
		edits::DeleteParamAutomation edit{at, ActionAddition::NOT_ALLOWED, edits::SetParamValue::Resolve::EXACT};
		(void)edits::apply(ctx, edit);
		popup(l10n::String::STRING_FOR_AUTOMATION_DELETED);
	}

	void clear_all(const bind::LaneOwner& owner) override {
		if (currentSong == nullptr) {
			return;
		}
		if (owner.owner.kind == OwnerId::Kind::SONG) {
			edits::Context ctx{*currentSong, currentSong->project};
			edits::ClearSongAutomation edit;
			(void)edits::apply(
			    ctx, edit,
			    edits::StepOpening{.type = ActionType::ARRANGEMENT_CLEAR, .addition = ActionAddition::NOT_ALLOWED});
		}
		else {
			::Clip* const clip = clip_of(owner);
			const std::optional<project::ClipAddress> address =
			    clip != nullptr ? edits::clipAddressFor(*clip) : std::nullopt;
			if (!address) {
				return;
			}
			// The clip's automation, its notes and MPE (an audio clip's sample) kept.
			edits::Context ctx{*currentSong, currentSong->project};
			edits::ClearClip edit{*address, /*clearAutomation=*/true, /*clearSequenceAndMPE=*/false};
			(void)edits::apply(
			    ctx, edit, edits::StepOpening{.type = ActionType::CLIP_CLEAR, .addition = ActionAddition::NOT_ALLOWED});
		}
		popup(l10n::String::STRING_FOR_AUTOMATION_CLEARED);
	}

	bool copy(const ParamAddress& address, bind::LaneWindow window) override {
		forget_copied();
		const Columns columns = Columns::over(window);
		const int32_t start = columns.pos(0);
		const int32_t end = columns.pos(bind::kLaneColumns);
		if (start == end) {
			return false;
		}
		if (const std::optional<bridge::LaneTarget> lane = lane_as_is(lane_address(address))) {
			// A cable's depth is kept as Q30 and copied as Q31, which its paste halves again; the param's descriptor
			// decides, so an expression lane (which a MIDI clip keeps where a sound keeps its cables) copies as it is.
			deluge::automation::copy(*lane, start, end, &copied_, is_cable_lane(address),
			                         deluge::automation::loop_length_of(*lane));
			if (copied_.nodes != nullptr) {
				popup(l10n::String::STRING_FOR_AUTOMATION_COPIED);
				return true;
			}
		}
		popup(l10n::String::STRING_FOR_NO_AUTOMATION_TO_COPY);
		return false;
	}

	bool paste(const ParamAddress& address, bind::LaneWindow window) override {
		if (copied_.nodes == nullptr) {
			popup(l10n::String::STRING_FOR_NO_AUTOMATION_TO_PASTE);
			return false;
		}
		const Columns columns = Columns::over(window);
		const int32_t start = columns.pos(0);
		const int32_t end = columns.pos(bind::kLaneColumns);
		if (end == start) {
			return false;
		}
		const ParamAddress at = lane_address(address);
		// A page past the lane's end, which a longer row lets the grid scroll to, has no step to paste onto, as a pad
		// there has none to write (#5425's f751ab258): nothing is made or pasted
		if (start >= effective_length(at, lane_shown(at))) {
			popup(l10n::String::STRING_FOR_CANT_PASTE_AUTOMATION);
			return false;
		}
		// PasteParamAutomation's own step, AUTOMATION_PASTE, opened here for a cable or a CC the paste makes
		const std::optional<EditLane> lane =
		    lane_for_edit(at, EditStep{.type = ActionType::AUTOMATION_PASTE, .addition = ActionAddition::NOT_ALLOWED});
		if (!lane) {
			popup(l10n::String::STRING_FOR_CANT_PASTE_AUTOMATION);
			return false;
		}
		const float scale = static_cast<float>(end - start) / static_cast<float>(copied_.width);
		edits::Context ctx{*currentSong, currentSong->project};
		// The paste joins the step its cable or CC was made in
		edits::PasteParamAutomation edit{at,
		                                 start,
		                                 end,
		                                 scale,
		                                 &copied_,
		                                 edits::SetParamValue::Resolve::EXACT,
		                                 lane->step_opened ? ActionAddition::ALLOWED : ActionAddition::NOT_ALLOWED};
		(void)edits::apply(ctx, edit);
		popup(l10n::String::STRING_FOR_AUTOMATION_PASTED);
		if (playbackHandler.isEitherClockActive()) {
			currentPlaybackMode->reversionDone(); // the playing lanes read again
		}
		return true;
	}

	bool rename_cc(const bind::LaneOwner& owner, uint8_t cc, std::string_view name) override {
		::Clip* const clip = owner.owner.kind == OwnerId::Kind::CLIP ? clip_of(owner) : nullptr;
		if (clip == nullptr || clip->output == nullptr || clip->output->type != OutputType::MIDI_OUT
		    || cc == CC_EXTERNAL_MOD_WHEEL || cc >= kNumRealCCNumbers) {
			return false;
		}
		// The label's Edit marks the track edited, so the label is saved with the song or preset.
		edits::trackSettingFor(*clip->output, "ccLabels/" + std::to_string(cc),
		                       serialization::Value::make_text(std::string{name}));
		return true;
	}

	[[nodiscard]] std::optional<project::NoteParam> probability_or_iterance(int32_t offset) const override {
		return probability_or_iterance_turn(offset);
	}

	[[nodiscard]] std::optional<project::RowParam> row_probability_or_iterance(int32_t offset) const override {
		return probability_or_iterance_row_turn(offset);
	}

	/// The clipboard emptied.
	void forget_copied() {
		if (copied_.nodes != nullptr) {
			delugeDealloc(copied_.nodes);
			copied_.nodes = nullptr;
			copied_.numNodes = 0;
		}
	}

private:
	/// The editor's own clipboard: the instrument clip view keeps another.
	CopiedParamAutomation copied_{};
};

} // namespace

} // namespace deluge::gui::shell_host::automation

namespace deluge::gui::shell_host {

namespace {

automation::HostAutomationEdits& host_automation_edits() {
	static constinit automation::HostAutomationEdits edits;
	return edits;
}

} // namespace

deluge::ui::scenes::bind::AutomationEdits& automation_edits() {
	return host_automation_edits();
}

void forget_automation_clipboard() {
	host_automation_edits().forget_copied();
}

} // namespace deluge::gui::shell_host
