/// @file
/// @brief The host's `AutomationEdits`: the automation editor's lane edits over the current song, as Edits, and the
///        editor's own clipboard.
///
/// A lane is written by its address exactly (`SetParamValue::Resolve::EXACT`, never the take the arrangement records
/// into), a cable its sound does not hold yet made first through the mod matrix. A knob position (the display position
/// less 64; not fixed point) becomes the lane's stored word (Q31, Q30 for a cable's depth) here, through the param's
/// knob mapping. The region writes join the open note-edit step, so a gesture's writes undo together; a
/// paste, a clear and a clear of every lane each open their own. The two-pad line keys its values through the FPU
/// (`float`), and the view's columns divide only there.

#include "gui/ui/shell_host/shell_host.h"

#include "gui/ui/shell_host/automation_lanes.h"

#include "definitions_cxx.hpp"
#include "gui/l10n/l10n.h"
#include "gui/l10n/strings.h"
#include "gui/views/view.h"
#include "hid/display/display.h"
#include "hid/led/indicator_leds.h"
#include "memory/memory_allocator_interface.h"
#include "model/action/action.h"
#include "model/action/action_logger.h"
#include "model/clip/clip.h"
#include "model/edits/clear_clip.h"
#include "model/edits/clip_address_for.h"
#include "model/edits/delete_param_automation.h"
#include "model/edits/edit.h"
#include "model/edits/paste_param_automation.h"
#include "model/edits/reversible_edit.h"
#include "model/edits/set_param_value.h"
#include "model/edits/setting_edit.h"
#include "model/instrument/midi_instrument.h"
#include "model/model_stack.h"
#include "model/project_bridge/lane_target.h"
#include "model/project_bridge/param_stack.h"
#include "model/song/song.h"
#include "modulation/automation/auto_param.h"
#include "modulation/automation/copied_param_automation.h"
#include "modulation/automation/lane_ops.h"
#include "modulation/params/param.h"
#include "modulation/params/param_behaviour.h"
#include "playback/mode/playback_mode.h"
#include "playback/playback_handler.h"
#include "processing/players/playing_value.h"
#include "project/interpolation.h"
#include "project/param_automation.h"
#include "serialization/value.h"
#include "ui/scenes/bind/ports/automation_edits.h"

#include <cmath>
#include <cstdint>
#include <iterator>
#include <optional>
#include <string>
#include <string_view>

namespace deluge::gui::shell_host::automation {

namespace {

namespace bind = deluge::ui::scenes::bind;
using project::Interpolation;
using project::OwnerId;
using project::ParamAddress;

/// The lane an edit of @p address writes, by its address exactly; a cable its sound does not hold yet is made first,
/// through the mod matrix, at zero depth. No undo step is open while it is made, so making the cable and the write to
/// its depth are two undo steps: one undo takes back the write and leaves the cable. None where the song holds no such
/// param.
std::optional<bridge::LaneTarget> lane_for_edit(const ParamAddress& address) {
	if (currentSong == nullptr) {
		return std::nullopt;
	}
	std::optional<bridge::LaneTarget> lane = bridge::lane_exact_making_cable(*currentSong, address);
	return lane && lane->auto_param != nullptr ? lane : std::nullopt;
}

/// The lane @p address names as it stands, nothing made; none where the song holds no such param.
std::optional<bridge::LaneTarget> lane_as_is(const ParamAddress& address) {
	if (currentSong == nullptr) {
		return std::nullopt;
	}
	std::optional<bridge::LaneTarget> lane = bridge::lane_exact(*currentSong, address);
	return lane && lane->auto_param != nullptr ? lane : std::nullopt;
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

	/// @p region set to @p value, a node pinned on each side at the lane's value there; each pin joins as the lane's
	/// own nodes around the region join, the region as @p interpolation says.
	void write_pinned(bind::LaneRegion region, int32_t value, Interpolation interpolation) {
		const Interpolation pins{.ramp_in = node_ramps(region.pos, true), .ramp_out = node_ramps(region.pos, false)};
		if (const int32_t left = region.pos - kParamNodeWidth; left >= 0) {
			write({.pos = left, .length = kParamNodeWidth}, players::valuePossiblyAtPos(lane_, left), pins);
		}
		if (const int32_t right = region.pos + kParamNodeWidth; right < length()) {
			write({.pos = right, .length = kParamNodeWidth}, players::valuePossiblyAtPos(lane_, right), pins);
		}
		write(region, value, interpolation);
	}

	/// @p region set to @p value, joined as @p interpolation says.
	void write(bind::LaneRegion region, int32_t value, Interpolation interpolation) const {
		edits::Context ctx{*currentSong, currentSong->project};
		edits::SetParamValue edit{address_,
		                          value,
		                          region.pos,
		                          region.length,
		                          edits::SetParamValue::Resolve::EXACT,
		                          true,
		                          edits::SetParamValue::Write::USER,
		                          interpolation};
		(void)edits::apply(ctx, edit);
	}

private:
	/// Whether the lane's node before @p pos (@p before) or at or after it ramps; a lane with no nodes steps.
	[[nodiscard]] bool node_ramps(int32_t pos, bool before) const {
		const project::DocAutoParam* const doc = bridge::doc_of(lane_);
		if (doc == nullptr || doc->nodes.empty()) {
			return false;
		}
		const auto count = static_cast<int32_t>(std::ssize(doc->nodes));
		int32_t right = doc->nodes.firstAtOrAfter(pos + (before ? 0 : 1));
		if (right >= count) {
			right = 0;
		}
		const int32_t left = right > 0 ? right - 1 : count - 1;
		return doc->nodes[before ? left : right].interpolated;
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
	display->displayPopup(l10n::get(text));
}

class HostAutomationEdits final : public bind::AutomationEdits {
public:
	void write_region(const ParamAddress& address, bind::LaneRegion region, int32_t knob,
	                  Interpolation interpolation) override {
		const ParamAddress at = lane_address(address);
		const std::optional<bridge::LaneTarget> lane = lane_for_edit(at);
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
		const std::optional<bridge::LaneTarget> lane = lane_for_edit(at);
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
		const std::optional<bridge::LaneTarget> lane = lane_for_edit(at);
		if (!lane || knobs_elsewhere(at)) {
			return;
		}
		const LaneWriter writer{at, *lane};
		writer.write({.pos = static_cast<int32_t>(view.modPos()), .length = static_cast<int32_t>(view.modLength())},
		             writer.value_of_knob(knob), Interpolation::step());
		mark_edited(at);
	}

	void show_knobs(const ParamAddress& address, int32_t knob, bool unless_played) override {
		const ParamAddress at = lane_address(address);
		const std::optional<bridge::LaneTarget> lane =
		    currentSong != nullptr ? bridge::lane_at(*currentSong, at) : std::nullopt;
		// Legacy's editor leaves the rings alone while the knobs act on another timeline than the lane's.
		if (!lane || knobs_elsewhere(at)) {
			return;
		}
		if (unless_played && playbackHandler.isEitherClockActive() && !bridge::doc_of(*lane)->nodes.empty()) {
			return;
		}
		if (indicator_leds::isKnobIndicatorBlinking(0) || indicator_leds::isKnobIndicatorBlinking(1)) {
			return;
		}
		// A cable's depth swings both ways from zero: its ring is centred on 64.
		int32_t level = knob + kKnobPosOffset;
		if (is_cable_lane(at)) {
			level = view.convertPatchCableKnobPosToIndicatorLevel(level);
		}
		const bool bipolar = deluge::modulation::params::isParamBipolar(lane->kind, lane->param_id);
		indicator_leds::setKnobIndicatorLevel(0, static_cast<uint8_t>(level), bipolar);
		indicator_leds::setKnobIndicatorLevel(1, static_cast<uint8_t>(level), bipolar);
	}

	void make_lane(const ParamAddress& address) override { (void)lane_for_edit(lane_address(address)); }

	void end_hold() override {
		view.setModRegion();
		actionLogger.closeAction(ActionType::NOTE_EDIT);
	}

	void shift(const ParamAddress& address, int32_t ticks) override {
		const ParamAddress at = lane_address(address);
		const std::optional<bridge::LaneTarget> lane = lane_as_is(at);
		if (!lane) {
			return;
		}
		if (project::DocAutoParam* const doc = bridge::doc_of(*lane)) {
			lane->auto_param->shiftHorizontally(*doc, ticks, effective_length(at, lane));
		}
	}

	void clear(const ParamAddress& address) override {
		const ParamAddress at = lane_address(address);
		if (!lane_as_is(at)) {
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
			Action* const action =
			    actionLogger.getNewAction(ActionType::ARRANGEMENT_CLEAR, ActionAddition::NOT_ALLOWED);
			alignas(::ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
			currentSong->paramManager.deleteAllAutomation(
			    action, currentSong->setupModelStackWithSongAsTimelineCounter(memory));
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
		if (!lane_for_edit(at)) {
			popup(l10n::String::STRING_FOR_CANT_PASTE_AUTOMATION);
			return false;
		}
		const float scale = static_cast<float>(end - start) / static_cast<float>(copied_.width);
		edits::Context ctx{*currentSong, currentSong->project};
		edits::PasteParamAutomation edit{at, start, end, scale, &copied_, edits::SetParamValue::Resolve::EXACT};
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
		                       serialization::Value::makeScalar(std::string{name}));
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
