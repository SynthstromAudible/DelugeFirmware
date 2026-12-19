/// @file
/// @brief The host's `bind::AutomationEdits` against the lanes the legacy view's gestures left, frozen.
///
/// Each oracle case opens the view in its context, plays its setup, then its gesture through the view, and keeps the
/// lanes after it (`automation::lane_digest`), the popups the gesture raised and a MIDI clip's CC label. The
/// files in `tests/golden/ui/automation_oracle/edits/` were written so before the view's writes went through the
/// port, which every write of the view now does; with `AUTOMATION_EDITS_ORACLE_OUT=<dir>` the first example writes
/// each case with no file there. The port's call, from the same setup, must leave the same lanes, and raise the
/// popups the edit raised (a gesture's other popups, its zoom or its scroll, are the gesture's).

#include "definitions_cxx.hpp"
#include "model/edits/edit.h"
#include "model/edits/set_param_value.h"
#include "plugin/types/param.h"
#include "project/baselines.h"
#include "project/clip_address.h"
#include "project/edit_guard.h"
#include "project/param_edit.h"
#include "project/param_node.h"
#include "support/automation_rig.h"
#include "support/differential/differential.h"
#include "support/differential/frozen.h"
#include "support/knob_indicators.h"
#include "support/midi_out_tap.h"
#include "support/note_edit_rig.h"
#include "support/transport_ticks.h"

#include "gui/ui/shell_host/automation_edits.h"
#include "gui/ui/shell_host/automation_facts.h"
#include "gui/ui/shell_host/automation_lanes.h"
#include "gui/ui/shell_host/host_ports.h"
#include "gui/ui/shell_runtime.h"
#include "gui/views/automation_root.h"
#include "model/action/action_logger.h"
#include "model/clip/clip.h"
#include "model/clip/instrument_clip.h"
#include "model/drum/drum.h"
#include "model/edits/midi_cc_model.h"
#include "model/edits/param_address_for.h"
#include "model/edits/paste_param_automation.h"
#include "model/instrument/instrument.h"
#include "model/instrument/kit.h"
#include "model/instrument/midi_instrument.h"
#include "model/model_stack.h"
#include "model/note/note_row.h"
#include "model/project_bridge/lane_target.h"
#include "model/project_bridge/param_stack.h"
#include "model/song/song.h"
#include "modulation/automation/copied_param_automation.h"
#include "modulation/automation/lane_ops.h"
#include "modulation/params/param_targets.h"
#include "modulation/params/structure_follow.h"
#include "playback/playback_handler.h"
#include "processing/engines/audio_engine.h"
#include "processing/players/player_block.h"
#include "processing/players/playing_value.h"
#include "project/interpolation.h"
#include "project/lane_write_scope.h"
#include "project/owner_plugin.h"
#include "project/param_address.h"
#include "project/param_automation.h"
#include "support/lane_stacks.h"
#include "ui/scenes/automation/automation_scene.h"
#include "ui/scenes/automation/value_scale.h"
#include "ui/scenes/bind/ports/automation_edits.h"
#include "ui/scenes/bind/ports/automation_facts.h"
#include "ui/scenes/bind/ports/automation_types.h"
#include "ui/scenes/bind/ports/note_clipboard.h"
#include "ui/scenes/menu/context.h"
#include "ui/scenes/profile.h"
#include "ui/scenes/rename/rename_scene.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <fstream>
#include <functional>
#include <limits>
#include <optional>
#include <regex>
#include <sstream>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <variant>
#include <vector>

#include "definitions_cxx.hpp"
#include "model/edits/edit.h"
#include "modulation/action/action_type.h"
#include "ui/shell/profile.h"
#include "ui/shell/scene.h"
#include "ui/widgets/core/input.h"

#include "plugin/types/param.h"
#include "project/clip_address.h"
#include "project/edit_guard.h"
#include "project/param_node.h"
#include "ui/scenes/bind/ports/automation_types.h"
#include "ui/scenes/bind/ports/ports.h"
#include "ui/scenes/bind/target.h"

#include "ui/scenes/services/clipboard_notices.h"

#include "support/automation_ledger.h"

#include "cppspec.hpp"
#include "support/spec_main.h"

namespace am = deluge::ui::test::automation;
namespace am_ledger = deluge::ui::test::automation_ledger;
namespace diff = deluge::ui::test::differential;
namespace bind = deluge::ui::scenes::bind;
namespace project = deluge::project;
namespace midi_out = deluge::ui::scenes::spec::midi_out;
namespace scale = deluge::ui::scenes::automation;
using deluge::ui::shell::ButtonId;
using deluge::ui::widgets::core::EncoderRole;

namespace {

/// @brief The host's lane edits as the automation view takes them: each then says what it did, through the scenes'
///        presenter, and answers whether it did it.
namespace said {
namespace services = deluge::ui::scenes::services;
bool copy(bind::AutomationEdits& edits, const project::ParamAddress& lane, bind::LaneWindow window) {
	const bind::CopyResult r = edits.copy(lane, window);
	services::show_copy(r, services::ClipboardWhat::Automation);
	return r == bind::CopyResult::Copied;
}
bool paste(bind::AutomationEdits& edits, const project::ParamAddress& lane, bind::LaneWindow window) {
	const bind::PasteResult r = edits.paste(lane, window);
	services::show_paste(r, services::ClipboardWhat::Automation);
	return r == bind::PasteResult::Pasted;
}
void clear(bind::AutomationEdits& edits, const project::ParamAddress& lane) {
	services::show_lane_cleared(edits.clear(lane));
}
void clear_all(bind::AutomationEdits& edits, const bind::LaneOwner& owner) {
	services::show_lanes_cleared(edits.clear_all(owner));
}
} // namespace said

using K = am::SongKind;

/// @brief Builds a gesture's steps as a parity script writes them.
struct Steps {
	std::vector<diff::Step> s;
	Steps& tap(ButtonId b) { return hold(b).release(b); }
	Steps& hold(ButtonId b) {
		s.push_back(diff::Step::press(b, true));
		return *this;
	}
	Steps& release(ButtonId b) {
		s.push_back(diff::Step::press(b, false));
		return *this;
	}
	/// @brief @p held down, @p b tapped, @p held up.
	Steps& chord(ButtonId held, ButtonId b) { return hold(held).tap(b).release(held); }
	Steps& pad(uint8_t x, uint8_t y) { return down(x, y).up(x, y); }
	Steps& down(uint8_t x, uint8_t y) {
		s.push_back(diff::Step::pad(x, y, true));
		return *this;
	}
	Steps& up(uint8_t x, uint8_t y) {
		s.push_back(diff::Step::pad(x, y, false));
		return *this;
	}
	Steps& turn(EncoderRole role, int8_t detents) {
		s.push_back(diff::Step::turn(role, detents));
		return *this;
	}
	Steps& then(const Steps& more) {
		s.insert(s.end(), more.s.begin(), more.s.end());
		return *this;
	}
};

/// @brief The low-pass filter's shortcut: the param editor's lane in a sound's and a global effectable's context.
constexpr uint8_t kLpfX = 8;
constexpr uint8_t kLpfY = 7;
/// @brief A MIDI clip's overview pad for CC 74, in `main`'s CC order.
constexpr uint8_t kCc74X = 11;
constexpr uint8_t kCc74Y = 4;
/// @brief A MIDI clip's overview pad for its pitch bend, an expression lane.
constexpr uint8_t kBendX = 14;
constexpr uint8_t kBendY = 7;
/// @brief A sound's pan shortcut.
constexpr uint8_t kPanX = 6;
constexpr uint8_t kPanY = 3;
/// @brief The shortcut cable from the first global LFO onto pitch, which a fresh synth does not hold.
constexpr uint8_t kCableX = 6;
constexpr uint8_t kCableY = 2;
/// @brief The range the fill cases press: square 2 on row 1, square 9 on row 6.
constexpr uint8_t kRangeFirstX = 2;
constexpr uint8_t kRangeFirstY = 1;
constexpr uint8_t kRangeSecondX = 9;
constexpr uint8_t kRangeSecondY = 6;

/// @brief The param editor on the low-pass filter, from the overview.
Steps editor() {
	return Steps{}.pad(kLpfX, kLpfY);
}

/// @brief Zoomed out once, the column starting at the clip's length.
constexpr uint8_t kEdgeX = 8;

/// @brief The param editor on a CV clip: the select encoder's first expression param.
Steps cv_editor() {
	return Steps{}.turn(EncoderRole::Select, 1);
}

/// @brief A two-pad range from square 2 to square 9.
Steps range() {
	return Steps{}
	    .down(kRangeFirstX, kRangeFirstY)
	    .down(kRangeSecondX, kRangeSecondY)
	    .up(kRangeSecondX, kRangeSecondY)
	    .up(kRangeFirstX, kRangeFirstY);
}

/// @brief The clip doubled and the view zoomed back in, so the clip spans two windows; a pad written in the second,
///        and the view back on the first.
Steps two_windows() {
	return Steps{}
	    .chord(ButtonId::Shift, ButtonId::XEnc)
	    .hold(ButtonId::XEnc)
	    .turn(EncoderRole::Horizontal, 1)
	    .release(ButtonId::XEnc)
	    .turn(EncoderRole::Horizontal, 1)
	    .pad(9, 6)
	    .turn(EncoderRole::Horizontal, -1);
}

using am::RootRun;

/// @brief An oracle case: its context, the steps that set it up, and the legacy gesture whose result it keeps.
struct OracleCase {
	std::string_view name;
	K song = K::SYNTH;
	Steps setup;
	/// The gesture, through the view.
	void (*gesture)(RootRun&) = nullptr;
	/// The same edit through the port, from the same setup; what its calls answered.
	std::string (*port)(bind::AutomationEdits&) = nullptr;
	/// What the port's calls answer.
	std::string_view answers{};
	/// Whether the song plays from the case's start.
	bool playing = false;
	/// Whether the case keeps the instrument's edited mark before and after the gesture.
	bool edited = false;
};

/// @brief The low-pass filter's lane on the current clip's instrument (the kit's own under affect-entire), on the
///        owner the editor's lanes belong to.
project::ParamAddress lpf() {
	const bind::LaneOwner owner = deluge::gui::shell_host::automation_facts().owner_of(std::nullopt, false);
	const std::optional<project::ParamTarget> target =
	    owner.plugin == project::OwnerPlugin::INSTRUMENT
	        ? deluge::modulation::params::kSoundParamShortcuts[kLpfX][kLpfY]
	        : deluge::modulation::params::kGlobalParamShortcuts[kLpfX][kLpfY];
	return target ? project::ParamAddress::of(owner.owner, *target, owner.clip_id) : project::ParamAddress{};
}

/// @brief The song's own low-pass filter lane, which the arrangement's editor shows.
project::ParamAddress song_lpf() {
	const bind::LaneOwner owner = deluge::gui::shell_host::automation_facts().owner_of(std::nullopt, true);
	const std::optional<project::ParamTarget> target = deluge::modulation::params::kGlobalParamShortcuts[kLpfX][kLpfY];
	return target ? project::ParamAddress::of(owner.owner, *target, owner.clip_id) : project::ParamAddress{};
}

/// @brief The clip view's columns as the song keeps them, cut at the current clip's length.
struct ClipColumns {
	int32_t scroll = currentSong->persistentView.xScroll[NAVIGATION_CLIP];
	int32_t zoom = currentSong->persistentView.xZoom[NAVIGATION_CLIP];
	int32_t length = getCurrentClip()->loopLength();
	[[nodiscard]] int32_t pos(int32_t x) const { return scroll + (x * zoom); }
	[[nodiscard]] bind::LaneRegion square(int32_t x) const {
		return {.pos = pos(x), .length = std::min(length, pos(x + 1)) - pos(x)};
	}
	[[nodiscard]] bind::LaneWindow window(int32_t from_column = 0) const {
		return {.x_scroll = pos(from_column),
		        .x_zoom = static_cast<uint32_t>(zoom),
		        .triplets_on = currentSong->persistentView.tripletsOn,
		        .triplets_level = currentSong->persistentView.tripletsLevel};
	}
};

/// @brief The lane the current clip's selection names, by the facts port's owner and selection: what the editor
///        shows.
project::ParamAddress selected_lane() {
	const bind::AutomationFacts& facts = deluge::gui::shell_host::automation_facts();
	const bind::LaneOwner owner = facts.owner_of(std::nullopt, false);
	const std::optional<project::ParamTarget> target = facts.selected(owner);
	return target ? project::ParamAddress::of(owner.owner, *target, owner.clip_id) : project::ParamAddress{};
}

/// @brief @p lane's window copied, then pasted one window to the right; what each answered.
std::string copy_then_paste_right(bind::AutomationEdits& edits, const project::ParamAddress& lane) {
	const ClipColumns columns;
	const bool copied = said::copy(edits, lane, columns.window());
	const bool pasted = said::paste(edits, lane, columns.window(static_cast<int32_t>(bind::kLaneColumns)));
	return std::format("copied={} pasted={}", copied ? 1 : 0, pasted ? 1 : 0);
}

/// @brief The knob position a single pad on row @p y writes to a unipolar lane.
constexpr int32_t row_knob(uint8_t y) {
	return scale::press_knob(bind::LaneShape::Unipolar, {.y = y}, false);
}

/// @brief A pad's own write at square @p x, row @p y, through the port: its square, its row's value, a step.
std::string pad_write(bind::AutomationEdits& edits, int32_t x, uint8_t y) {
	edits.write_region(lpf(), ClipColumns{}.square(x), row_knob(y), project::Interpolation::step());
	return {};
}

/// @brief The range from square 2 to 9 through the port: the first pad's own write, then the line from its first node
///        to the second pad's last, joined as @p interpolation says.
std::string range_write(bind::AutomationEdits& edits, project::Interpolation interpolation) {
	(void)pad_write(edits, kRangeFirstX, kRangeFirstY);
	const ClipColumns columns;
	edits.fill_linear(lpf(), {.pos = columns.pos(kRangeFirstX), .knob = row_knob(kRangeFirstY)},
	                  {.pos = columns.pos(kRangeSecondX), .knob = row_knob(kRangeSecondY)}, columns.window(),
	                  interpolation);
	return {};
}

/// @brief A gold knob's turn of @p detents with no pad held, through the port: the lane's value at the knobs' region
///        moved by the turn, written there.
std::string knob_write(bind::AutomationEdits& edits, int32_t detents) {
	const project::ParamAddress lane = lpf();
	const std::optional<int32_t> knob = deluge::gui::shell_host::automation_facts().shown_knob(lane);
	if (!knob) {
		return "no lane";
	}
	edits.write_at_knobs(lane, std::clamp(*knob + detents, -64, 64));
	return {};
}

/// @brief The label the oracle's rename writes, and its CC.
constexpr std::string_view kCcLabel = "CUTOFF";
constexpr uint8_t kRenamedCc = 74;

/// @brief The oracle's cases: each lane edit the editor makes, as its gesture makes it.
const std::vector<OracleCase>& oracle_cases() {
	static const std::vector<OracleCase> cases{
	    {"write_region_square_3", K::SYNTH, editor(), [](RootRun& run) { run.feed(Steps{}.pad(3, 5)); },
		 [](bind::AutomationEdits& edits) { return pad_write(edits, 3, 5); }},
	    {"write_region_beside_range", K::SYNTH, editor().then(range()),
		 [](RootRun& run) { run.feed(Steps{}.pad(10, 4)); },
		 [](bind::AutomationEdits& edits) { return pad_write(edits, 10, 4); }},
	    {"write_region_inside_range", K::SYNTH, editor().then(range()),
		 [](RootRun& run) { run.feed(Steps{}.pad(5, 4)); },
		 [](bind::AutomationEdits& edits) { return pad_write(edits, 5, 4); }},
	    {"fill_linear_squares_2_to_9", K::SYNTH, editor(), [](RootRun& run) { run.feed(range()); },
		 [](bind::AutomationEdits& edits) { return range_write(edits, project::Interpolation::from_toggle(true)); }},
	    {"fill_linear_squares_2_to_9_interpolation_off", K::SYNTH,
		 editor().then(Steps{}.hold(ButtonId::Shift).pad(0, 6).release(ButtonId::Shift)),
		 [](RootRun& run) { run.feed(range()); },
		 [](bind::AutomationEdits& edits) { return range_write(edits, project::Interpolation::step()); }},
	    {"shift_right_one_square", K::SYNTH, editor().pad(4, 3),
		 [](RootRun& run) {
		     run.feed(Steps{}.hold(ButtonId::YEnc).turn(EncoderRole::Horizontal, 1).release(ButtonId::YEnc));
	     },
		 [](bind::AutomationEdits& edits) {
		     const ClipColumns columns;
		     const int32_t square = columns.pos(1) - columns.pos(0);
		     edits.shift(lpf(), square);
		     return std::format("shift={}", square);
	     },
		 "shift=24"},
	    {"clear", K::SYNTH, editor().pad(4, 3),
		 [](RootRun& run) { run.feed(Steps{}.chord(ButtonId::XEnc, ButtonId::Back)); },
		 [](bind::AutomationEdits& edits) {
		     said::clear(edits, lpf());
		     return std::string{};
	     }},
	    {"clear_all_kit_affect_entire", K::KIT_AFFECT_ENTIRE,
		 editor().pad(4, 3).then(Steps{}.chord(ButtonId::Shift, ButtonId::Clip)),
		 [](RootRun& run) { run.feed(Steps{}.chord(ButtonId::XEnc, ButtonId::Back)); },
		 [](bind::AutomationEdits& edits) {
		     const bind::LaneOwner owner = deluge::gui::shell_host::automation_facts().owner_of(std::nullopt, false);
		     said::clear_all(edits, owner);
		     return std::format("source={}", std::to_underlying(owner.source));
	     },
		 "source=2"},
	    {"copy_then_paste_one_window_right", K::SYNTH, editor().pad(4, 3).then(two_windows()),
		 [](RootRun& run) {
		     run.feed(Steps{}
			              .chord(ButtonId::Learn, ButtonId::XEnc)
			              .turn(EncoderRole::Horizontal, 1)
			              .hold(ButtonId::Learn)
			              .chord(ButtonId::Shift, ButtonId::XEnc)
			              .release(ButtonId::Learn));
	     },
		 [](bind::AutomationEdits& edits) { return copy_then_paste_right(edits, lpf()); }, "copied=1 pasted=1"},
	    {"rename_cc_74", K::MIDI, Steps{}.pad(kCc74X, kCc74Y),
		 [](RootRun& run) {
		     // The rename editor's confirm, as its CC target writes the name it holds.
		     deluge::ui::scenes::menu::MenuContext ctx{};
		     ctx.ports = deluge::gui::shell_host::host_ports();
		     ctx.addresses.clip = project::ClipAddress{.clip_id = getCurrentClip()->id()};
		     ctx.midi_cc = kRenamedCc;
		     namespace rename = deluge::ui::scenes::rename;
		     (void)rename::target(rename::TargetId::MidiCc).write(ctx, kCcLabel);
		     run.settle();
	     },
		 [](bind::AutomationEdits& edits) {
		     const bind::LaneOwner owner = deluge::gui::shell_host::automation_facts().owner_of(std::nullopt, false);
		     return std::format("renamed={}", edits.rename_cc(owner, kRenamedCc, kCcLabel) ? 1 : 0);
	     },
		 "renamed=1"},
	    {"cv_copy_expression_paste_one_window_right", K::CV, cv_editor().pad(4, 3).then(two_windows()),
		 [](RootRun& run) {
		     run.feed(Steps{}
			              .chord(ButtonId::Learn, ButtonId::XEnc)
			              .turn(EncoderRole::Horizontal, 1)
			              .hold(ButtonId::Learn)
			              .chord(ButtonId::Shift, ButtonId::XEnc)
			              .release(ButtonId::Learn));
	     },
		 [](bind::AutomationEdits& edits) { return copy_then_paste_right(edits, selected_lane()); },
		 "copied=1 pasted=1"},
	    {"clear_all_arrangement", K::ARRANGEMENT,
		 editor().pad(4, 3).then(Steps{}.chord(ButtonId::Shift, ButtonId::Clip)),
		 [](RootRun& run) { run.feed(Steps{}.chord(ButtonId::XEnc, ButtonId::Back)); },
		 [](bind::AutomationEdits& edits) {
		     const bind::LaneOwner owner = deluge::gui::shell_host::automation_facts().owner_of(std::nullopt, true);
		     said::clear_all(edits, owner);
		     return std::format("source={}", std::to_underlying(owner.source));
	     },
		 "source=6"},
	    {"paste_while_playing", K::SYNTH, editor().pad(4, 3).chord(ButtonId::Learn, ButtonId::XEnc).pad(4, 6),
		 [](RootRun& run) {
		     run.feed(Steps{}.hold(ButtonId::Learn).chord(ButtonId::Shift, ButtonId::XEnc).release(ButtonId::Learn));
	     },
		 [](bind::AutomationEdits& edits) {
		     return std::format("pasted={}", said::paste(edits, lpf(), ClipColumns{}.window()) ? 1 : 0);
	     },
		 "pasted=1", true, false},
	    {"write_region_makes_cable", K::SYNTH, Steps{}.pad(kCableX, kCableY),
		 [](RootRun& run) { run.feed(Steps{}.pad(4, 5)); },
		 [](bind::AutomationEdits& edits) {
		     edits.write_region(selected_lane(), ClipColumns{}.square(4),
			                    scale::press_knob(bind::LaneShape::CableDepth, {.y = 5}, false),
			                    project::Interpolation::step());
		     return std::string{};
	     }},
	    {"write_region_marks_synth_edited",
		 K::SYNTH,
		 editor(),
		 [](RootRun& run) { run.feed(Steps{}.pad(3, 5)); },
		 [](bind::AutomationEdits& edits) { return pad_write(edits, 3, 5); },
		 {},
		 false,
		 true},
	    {"write_at_knobs_unautomated_lane", K::SYNTH, editor(),
		 [](RootRun& run) { run.feed(Steps{}.turn(EncoderRole::GoldUpper, -4)); },
		 [](bind::AutomationEdits& edits) { return knob_write(edits, -4); }},
	    {"fill_linear_to_column_at_length", K::SYNTH,
		 editor().then(Steps{}.hold(ButtonId::XEnc).turn(EncoderRole::Horizontal, -1).release(ButtonId::XEnc)),
		 [](RootRun& run) {
		     run.feed(Steps{}
			              .down(kRangeFirstX, kRangeFirstY)
			              .down(kEdgeX, kRangeSecondY)
			              .up(kEdgeX, kRangeSecondY)
			              .up(kRangeFirstX, kRangeFirstY));
	     },
		 [](bind::AutomationEdits& edits) {
		     (void)pad_write(edits, kRangeFirstX, kRangeFirstY);
		     const ClipColumns columns;
		     edits.fill_linear(lpf(), {.pos = columns.pos(kRangeFirstX), .knob = row_knob(kRangeFirstY)},
			                   {.pos = columns.pos(kEdgeX), .knob = row_knob(kRangeSecondY)}, columns.window(),
			                   project::Interpolation::from_toggle(true));
		     return std::format("edge={} length={}", columns.pos(kEdgeX), columns.length);
	     },
		 "edge=384 length=384"},
	};
	return cases;
}

/// @brief The current clip's MIDI instrument, or null.
MIDIInstrument* current_midi() {
	Clip* const clip = getCurrentClip();
	return clip != nullptr && clip->output != nullptr && clip->output->type == OutputType::MIDI_OUT
	           ? static_cast<MIDIInstrument*>(clip->output)
			   : nullptr;
}

/// @brief Whether the current clip's instrument is marked edited; none for an audio clip.
std::string edited_mark() {
	Clip* const clip = getCurrentClip();
	if (clip == nullptr || clip->type != ClipType::INSTRUMENT || clip->output == nullptr) {
		return "-";
	}
	return static_cast<Instrument*>(clip->output)->editedByUser ? "1" : "0";
}

/// @brief What an oracle case keeps: the lanes, the popups the gesture raised, and on a MIDI clip the renamed CC's
///        label and whether its instrument is marked edited.
std::string oracle_text(RootRun& run) {
	std::string out = am::lane_digest(am::editor_type()) + "\n" + run.popups;
	if (MIDIInstrument* const midi = current_midi()) {
		out += std::format("label: {} edited={}\n", midi->getNameFromCC(kRenamedCc), midi->editedByUser ? 1 : 0);
	}
	return out;
}

/// @brief The file an oracle case is kept in.
std::filesystem::path oracle_file(const std::filesystem::path& dir, std::string_view name) {
	return dir / (std::string{name} + ".txt");
}

/// @brief The cases legacy's view recorded: their gestures went through the view before its writes went through the
///        port, which no view does any more, so a file of theirs deleted cannot be recorded again.
constexpr auto kLegacyRecorded = std::to_array<std::string_view>({
    "clear",
    "clear_all_arrangement",
    "clear_all_kit_affect_entire",
    "copy_then_paste_one_window_right",
    "cv_copy_expression_paste_one_window_right",
    "fill_linear_squares_2_to_9",
    "fill_linear_squares_2_to_9_interpolation_off",
    "fill_linear_to_column_at_length",
    "paste_while_playing",
    "rename_cc_74",
    "shift_right_one_square",
    "write_at_knobs_unautomated_lane",
    "write_region_beside_range",
    "write_region_inside_range",
    "write_region_makes_cable",
    "write_region_marks_synth_edited",
    "write_region_square_3",
});

/// @brief The directory the oracle is kept in.
std::filesystem::path oracle_dir() {
	return std::filesystem::path{DELUGE_REPO_ROOT} / "tests" / "golden" / "ui" / "automation_oracle" / "edits";
}

/// @brief The cases whose port opens an undo step legacy's gesture did not, and its type: the editor's lane shift is
///        an Edit here, undoable as one step, where legacy's left the history as it was.
constexpr std::array<std::pair<std::string_view, ActionType>, 2> kStepsTheyOpen{{
    {"shift_right_one_square", ActionType::CLIP_HORIZONTAL_SHIFT},
    {"rename_cc_74", ActionType::SETTING_EDIT}, // a CC's label is the user's setting write: a step of its own
}};

/// @brief @p frozen, legacy's record of case @p name, with the undo step the port opens where legacy opened none
///        (kStepsTheyOpen): one more step to undo, the newest of its type. Every other case's record as it is.
std::string with_steps_opened(std::string_view name, std::string frozen) {
	const auto* opened = std::ranges::find(kStepsTheyOpen, name, &std::pair<std::string_view, ActionType>::first);
	if (opened == kStepsTheyOpen.end()) {
		return frozen;
	}
	const std::regex history{R"(undo=(\d+) redo=(\d+) last=[-\d]+)"};
	std::smatch found;
	if (!std::regex_search(frozen, found, history)) {
		return frozen;
	}
	const std::string opened_history = std::format("undo={} redo={} last={}", std::stoi(found[1].str()) + 1,
	                                               found[2].str(), static_cast<int32_t>(opened->second));
	return found.prefix().str() + opened_history + found.suffix().str();
}

/// @brief @p text with only the popups the lane edits raise kept: the automation's own, not a gesture's zoom or
///        scroll.
std::string edit_popups_only(const std::string& text) {
	std::istringstream in{text};
	std::string out;
	for (std::string line; std::getline(in, line);) {
		const bool edit_popup = line.starts_with("popup Automation") || line.starts_with("popup No automation")
		                        || line.starts_with("popup Can't paste");
		if ((!line.starts_with("popup ") && line != "cancel") || edit_popup) {
			out += line + '\n';
		}
	}
	return out;
}

/// @brief The editor lane's clip value and its nodes' offsets from it.
std::pair<std::optional<int64_t>, std::vector<int64_t>> layers_of(const project::ParamAddress& address) {
	const project::DocAutoParam* const doc = deluge::bridge::doc_at(*currentSong, address);
	if (doc == nullptr) {
		return {};
	}
	std::vector<int64_t> offsets;
	for (const project::RelativeParamNode& node : doc->nodes()) {
		offsets.push_back(node.offset());
	}
	return {project::clip_value(project::baseline_for(currentSong->project, address), *doc), offsets};
}

/// @brief The editor lane's clip value set to @p value with no undo, its nodes keeping their offsets.
void put_clip_value(const project::ParamAddress& address, int64_t value) {
	const project::EditGuard guard{project::ModelEdit::ParamStore};
	if (project::DocAutoParam* const doc = currentSong->project.resolveParam(address)) {
		project::set_clip_value(*doc, project::baseline_for(currentSong->project, address), value);
	}
}

/// @brief @p address's nodes as position and offset pairs.
std::vector<std::pair<int32_t, int64_t>> nodes_of(const project::ParamAddress& address) {
	std::vector<std::pair<int32_t, int64_t>> out;
	if (const project::DocAutoParam* const doc = deluge::bridge::doc_at(*currentSong, address)) {
		for (const project::RelativeParamNode& node : doc->nodes()) {
			out.emplace_back(node.pos, node.offset());
		}
	}
	return out;
}

/// @brief The furthest node of @p address, or -1 for none.
int32_t last_node_pos(const project::ParamAddress& address) {
	const std::vector<std::pair<int32_t, int64_t>> nodes = nodes_of(address);
	return nodes.empty() ? -1 : nodes.back().first;
}

/// @brief Both gold knobs' rings, lower then upper.
std::pair<int, int> rings() {
	return {static_cast<int>(deluge::ui::test::indicator_level(0)),
	        static_cast<int>(deluge::ui::test::indicator_level(1))};
}

/// @brief The rings a knob position @p knob shows, both of them: its level is the position plus 64.
std::pair<int, int> rings_at(int32_t knob) {
	return {knob + 64, knob + 64};
}

/// @brief @p lane drawn at row @p y on each of the window's columns, over a clip value of @p clip_value.
void draw_flat(const project::ParamAddress& lane, int64_t clip_value, uint8_t y) {
	put_clip_value(lane, clip_value);
	bind::AutomationEdits& edits = deluge::gui::shell_host::automation_edits();
	const ClipColumns columns;
	for (int32_t x = 0; x < static_cast<int32_t>(bind::kLaneColumns) && columns.pos(x) < columns.length; ++x) {
		(void)edits.write_region(lane, columns.square(x), row_knob(y), project::Interpolation::step());
	}
}

/// @brief The song played from where it stands for @p ms milliseconds, each millisecond's due ticks then a render
///        block as the audio routine runs them, and a frame after.
void play_for(RootRun& run, int ms) {
	if (!playbackHandler.isEitherClockActive()) {
		run.rig.play();
	}
	for (int at = 0; at < ms; ++at) {
		deluge::ui::test::run_transport_ticks_until(AudioEngine::audioSampleTimer + 44);
		deluge::players::playBlock(*currentSong);
	}
	run.settle();
}

/// @brief The undo log's depth.
int32_t undo_depth() {
	return deluge::ui::test::note_edit::undo_steps();
}

/// @brief The value the only automated lane in @p digest holds at @p pos, or none where it has no node there.
std::optional<int32_t> node_value(const std::string& digest, int32_t pos) {
	const std::string key = std::format(" {}/", pos);
	const size_t at = digest.find(key);
	if (at == std::string::npos) {
		return std::nullopt;
	}
	return static_cast<int32_t>(std::stol(digest.substr(at + key.size())));
}

/// @brief Square 4's window copied from @p setup's lane and pasted one window right: the value the source node holds
///        and the value its pasted copy holds.
std::pair<std::optional<int32_t>, std::optional<int32_t>> copied_and_pasted(K song, const Steps& setup) {
	RootRun run{song};
	run.feed(setup);
	run.settle();
	const ClipColumns columns;
	const int32_t source = columns.pos(4);
	const int32_t pasted = columns.pos(static_cast<int32_t>(bind::kLaneColumns) + 4);
	(void)copy_then_paste_right(deluge::gui::shell_host::automation_edits(), selected_lane());
	run.settle();
	const std::string digest = am::lane_digest(am::editor_type());
	return {node_value(digest, source), node_value(digest, pasted)};
}

/// @brief Whether the owner holds the lane @p address names: found with nothing made, with a param to write.
bool lane_held(const project::ParamAddress& address) {
	const std::optional<deluge::bridge::LaneTarget> lane = deluge::bridge::lane_exact_found(*currentSong, address);
	return lane && lane->auto_param != nullptr;
}

/// @brief Square 4 of @p cable written at row 5's depth through the port, as the cable case's pad writes it.
void edits_write_cable(const project::ParamAddress& cable) {
	deluge::gui::shell_host::automation_edits().write_region(
	    cable, ClipColumns{}.square(4), scale::press_knob(bind::LaneShape::CableDepth, {.y = 5}, false),
	    project::Interpolation::step());
}

} // namespace

// clang-format off
describe automation_edits("scenes/automation the lane edits against the lanes legacy's gestures left", $ {
	it("records each gesture's lanes with no file yet, through the view, when asked to", _ {
		const char* const out = std::getenv("AUTOMATION_EDITS_ORACLE_OUT");
		if (out == nullptr || *out == '\0') {
			return; // `AUTOMATION_EDITS_ORACLE_OUT=<dir>` writes the files
		}
		for (const OracleCase& c : oracle_cases()) {
			const std::filesystem::path path = oracle_file(out, c.name);
			if (std::filesystem::exists(path)) {
				continue;
			}
			const bool from_legacy = std::ranges::contains(kLegacyRecorded, c.name);
			expect(from_legacy).to_be_false(std::string{c.name} + " has no file, and legacy's view that recorded it is gone: restore it");
			if (from_legacy) {
				continue;
			}
			RootRun run{c.song, c.playing};
			run.feed(c.setup);
			run.settle();
			run.forget_popups();
			const std::string edited_before = edited_mark();
			c.gesture(run);
			run.settle();
			const std::string edited =
			    c.edited ? "edited: " + edited_before + " -> " + edited_mark() + "\n" : std::string{};
			std::ofstream{path} << oracle_text(run) << edited;
			expect(std::filesystem::exists(path)).to_be_true(std::string{c.name});
		}
	});

	it("leaves each case's lanes, popups and CC label as legacy's gesture left them", _ {
		for (const OracleCase& c : oracle_cases()) {
			const std::optional<std::string> frozen = diff::read_file(oracle_file(oracle_dir(), c.name));
			expect(frozen.has_value()).to_be_true(std::string{c.name} + " is frozen");
			if (!frozen) {
				continue;
			}
			RootRun run{c.song, c.playing};
			run.feed(c.setup);
			run.settle();
			run.forget_popups();
			const std::string edited_before = edited_mark();
			const std::string answers = c.port(deluge::gui::shell_host::automation_edits());
			run.settle();
			const std::string got =
			    oracle_text(run) + (c.edited ? "edited: " + edited_before + " -> " + edited_mark() + "\n" : "");
			expect(answers).to_equal(std::string{c.answers}, std::string{c.name});
			expect(edit_popups_only(got)).to_equal(edit_popups_only(with_steps_opened(c.name, *frozen)),
			                                      std::string{c.name});
		}
	});

	// #5425's layered editing (automationModEncoderActionForUnselectedPad): with no pad held the encoders edit as a gold
	// knob does, the clip value under the curve; the three no-pad cases legacy recorded wrote the knobs' region instead
	// #5425's display rule (79a4fd966, 84bb5bf7f, issue #5460): stopped, with no pad held or selected and no knobs'
	// region, the editor shows the clip value a gold knob's turn edits, not the value last played
	// A region written over the playhead of a lane with no nodes yet plays its value at once, not at the next node
	it("plays a region written over the playhead at once", _ {
		RootRun run{K::SYNTH};
		run.feed(editor());
		run.settle();
		play_for(run, 50);
		const project::ParamAddress lane = lpf();
		const std::optional<deluge::bridge::LaneTarget> target = deluge::bridge::lane_exact(*currentSong, lane);
		expect(target.has_value()).to_be_true();
		if (target) {
			const int32_t live = deluge::bridge::lane_timing(*target).live_pos;
			constexpr int32_t kValue = 1 << 29;
			expect(deluge::players::playingValue(*currentSong, lane)).not_().to_equal(std::optional{kValue});
			{
				const project::LaneWriteScope scope{project::LaneWrite::Unrecorded}; // as a pad's write, without its step
				deluge::automation::set_value_for_region(*target, 0, live + 1, kValue, project::Interpolation::step());
			}
			deluge::players::playBlock(*currentSong);
			expect(deluge::players::playingValue(*currentSong, lane)).to_equal(std::optional{kValue});
		}
		playbackHandler.endPlayback();
		run.settle();
	});

	context("the editor's value once the song stops", _ {
		// The lane drawn at the bottom row over a clip value at its centre, played a while and stopped; the rings as
		// the stop leaves them, and the clip value's
		const auto stopped_rings = [](K kind, const std::function<void(RootRun&)>& before_stop) {
			RootRun run{kind};
			run.feed(editor());
			run.settle();
			const project::ParamAddress lane = kind == K::ARRANGEMENT ? song_lpf() : lpf();
			draw_flat(lane, 0, 0);
			const bind::AutomationFacts& facts = deluge::gui::shell_host::automation_facts();
			const int32_t clip = facts.control_knob(lane).value_or(-999);
			play_for(run, 200);
			const std::pair<int, int> played = rings();
			before_stop(run);
			playbackHandler.endPlayback();
			run.settle();
			return std::tuple{played, rings(), rings_at(clip)};
		};

		it("StoppingPlaybackShowsTheClipValueAgain", _ {
			const auto [played, stopped, clip] = stopped_rings(K::SYNTH, [](RootRun&) {});
			expect(played).to_equal(rings_at(row_knob(0)), "the value playing while the song plays");
			expect(stopped).to_equal(clip);
		});

		it("the arrangement's editor shows the song lane's clip value when stopped", _ {
			const auto [played, stopped, clip] = stopped_rings(K::ARRANGEMENT, [](RootRun&) {});
			expect(played).to_equal(rings_at(row_knob(0)), "the value playing while the song plays");
			expect(stopped).to_equal(clip);
		});

		// #5425's final rule (7b9b75b53, getValueToShow at no selected position): the value playing only while the
		// lane's clip plays its automation; a clip which does not, a song playing round it, shows its clip value
		it("a clip whose automation is not playing shows its clip value while the song plays", _ {
			RootRun run{K::SYNTH};
			run.feed(editor());
			run.settle();
			draw_flat(lpf(), 0, 0);
			const int32_t clip = deluge::gui::shell_host::automation_facts().control_knob(lpf()).value_or(-999);
			play_for(run, 200);
			const std::pair<int, int> played = rings();
			getCurrentClip()->activeIfNoSolo = false;
			run.feed(Steps{}.tap(ButtonId::Clip).tap(ButtonId::Clip));
			play_for(run, 100);
			const std::pair<int, int> muted = rings();
			getCurrentClip()->activeIfNoSolo = true;
			playbackHandler.endPlayback();
			run.settle();
			expect(played).to_equal(rings_at(row_knob(0)), "the value playing while the clip plays");
			expect(muted).to_equal(rings_at(clip));
		});

		// A param chosen from outside the editor (a menu's SELECT) with the song stopped shows its clip value on the
		// rings, as #5425's displayAutomation does
		it("a lane selected from a menu while stopped shows its clip value on the indicators", _ {
			RootRun run{K::SYNTH};
			run.feed(editor());
			run.settle();
			const bind::LaneOwner owner = deluge::gui::shell_host::automation_facts().owner_of(std::nullopt, false);
			const std::optional<project::ParamTarget> target = deluge::modulation::params::kSoundParamShortcuts[kPanX][kPanY];
			const project::ParamAddress pan = project::ParamAddress::of(owner.owner, target.value_or(project::ParamTarget{}), owner.clip_id);
			draw_flat(pan, 0, 0);
			const int32_t clip = deluge::gui::shell_host::automation_facts().control_knob(pan).value_or(-999);
			play_for(run, 200);
			playbackHandler.endPlayback();
			run.settle();
			automation_select_param(
			    project::PluginParam{.plugin = owner.plugin, .target = target.value_or(project::ParamTarget{})}, true);
			run.settle();
			expect(rings()).to_equal(rings_at(clip));
		});

		it("a held pad keeps its value shown when playback stops", _ {
			const auto [played, stopped, clip] = stopped_rings(K::SYNTH, [](RootRun& run) {
				run.feed(Steps{}.down(2, 0));
				run.settle();
			});
			expect(stopped).to_equal(rings_at(row_knob(0)));
		});

		// #5425's ab545eb43: started where the sound already has the value the lane plays (as the last stop left it),
		// the editor shows the value playing, not the clip value shown while stopped
		it("StartingPlaybackShowsTheValuePlaying", _ {
			RootRun run{K::SYNTH};
			run.feed(editor());
			run.settle();
			draw_flat(lpf(), 0, 0);
			play_for(run, 200);
			playbackHandler.endPlayback();
			run.settle();
			const std::pair<int, int> stopped = rings();
			play_for(run, 1);
			run.settle(30); // the automation timer's 25 ms, once due
			expect(std::pair{stopped, rings()}).to_equal(std::pair{rings_at(0), rings_at(row_knob(0))});
		});

		it("ReturningFromTheClipViewShowsTheClipValue", _ {
			RootRun run{K::SYNTH};
			run.feed(editor());
			run.settle();
			draw_flat(lpf(), 0, 0);
			const int32_t clip = deluge::gui::shell_host::automation_facts().control_knob(lpf()).value_or(-999);
			play_for(run, 200);
			playbackHandler.endPlayback();
			run.feed(Steps{}.tap(ButtonId::Clip).tap(ButtonId::Clip));
			run.settle();
			expect(rings()).to_equal(rings_at(clip));
		});
	});

	context("the editor's encoders with no pad held", _ {
		// The lane's layers before and after a no-pad turn, and the undo steps it took
		struct Turned {
			std::pair<std::optional<int64_t>, std::vector<int64_t>> before;
			std::pair<std::optional<int64_t>, std::vector<int64_t>> after;
			int32_t steps;
		};
		const auto turn_no_pad = [](bool playing) {
			RootRun run{K::SYNTH, playing};
			run.feed(editor().pad(4, 3));
			run.settle();
			Turned turned{.before = layers_of(lpf())};
			const int32_t depth = undo_depth();
			run.feed(Steps{}.turn(EncoderRole::GoldUpper, 3));
			run.settle();
			turned.after = layers_of(lpf());
			turned.steps = undo_depth() - depth;
			return turned;
		};

		it("move the curve as a gold knob, in one undo step, stopped", _ {
			const Turned turned = turn_no_pad(false);
			expect(turned.before.second.empty()).to_be_false();
			expect(std::pair{turned.after.second, turned.steps}).to_equal(std::pair{turned.before.second, 1});
			expect(turned.after.first).not_().to_equal(turned.before.first);
		});

		it("move the curve as a gold knob, in one undo step, playing", _ {
			const Turned turned = turn_no_pad(true);
			expect(turned.before.second.empty()).to_be_false();
			expect(std::pair{turned.after.second, turned.steps}).to_equal(std::pair{turned.before.second, 1});
			expect(turned.after.first).not_().to_equal(turned.before.first);
		});

		it("write nothing at the range's end, keeping a clip value past it", _ {
			RootRun run{K::SYNTH};
			run.feed(editor().pad(4, 3));
			run.settle();
			constexpr int64_t kPast = int64_t{INT32_MAX} + (1 << 24);
			put_clip_value(lpf(), kPast);
			const int32_t before = undo_depth();
			run.feed(Steps{}.turn(EncoderRole::GoldUpper, 3));
			run.settle();
			expect(std::pair{layers_of(lpf()).first, undo_depth()}).to_equal(std::pair{std::optional{kPast}, before});
		});

		it("leave a held pad writing its region", _ {
			RootRun run{K::SYNTH};
			run.feed(editor().pad(4, 3));
			run.settle();
			const bind::AutomationFacts& facts = deluge::gui::shell_host::automation_facts();
			const int32_t pos = ClipColumns{}.pos(4);
			const std::optional<int32_t> knob = facts.knob_at(lpf(), pos);
			run.feed(Steps{}.down(4, 3));
			run.settle(600);
			run.feed(Steps{}.turn(EncoderRole::GoldUpper, 3).up(4, 3));
			run.settle();
			expect(facts.knob_at(lpf(), pos)).to_equal(knob.transform([](int32_t k) { return k + 3; }));
		});
	});

	it("pins a pad's neighbour at the whole value the curve has there, past the range (#5425)", _ {
		RootRun run{K::SYNTH};
		run.feed(editor());
		run.settle();
		bind::AutomationEdits& edits = deluge::gui::shell_host::automation_edits();
		(void)pad_write(edits, 3, 7);
		run.settle();
		// The clip value raised so the curve after pad 3's right pin lies 2^28 past the range
		const std::vector<int64_t> offsets = layers_of(lpf()).second;
		expect(offsets.empty()).to_be_false();
		if (offsets.empty()) {
			return;
		}
		const int64_t past = int64_t{INT32_MAX} + (1 << 28);
		put_clip_value(lpf(), past - offsets.back());
		(void)pad_write(edits, 8, 0);
		run.settle();
		const auto [clip, after] = layers_of(lpf());
		const project::DocAutoParam* const doc = deluge::bridge::doc_at(*currentSong, lpf());
		std::optional<int64_t> pinned;
		const int32_t left = ClipColumns{}.pos(8) - deluge::gui::shell_host::automation::kParamNodeWidth;
		for (std::size_t i = 0; doc != nullptr && clip && i < doc->nodes().size(); ++i) {
			if (doc->nodes()[i].pos == left) {
				pinned = *clip + after[i];
			}
		}
		expect(pinned).to_equal(std::optional{past});
	});

	context("#5425's editor rows", _ {
		// instrument_input_tests.cpp: zoomed out once the clip spans columns 0-7, columns 8 on past its end
		const auto zoomed_out = [] { return Steps{}.hold(ButtonId::XEnc).turn(EncoderRole::Horizontal, -1).release(ButtonId::XEnc); };
		const auto select_mode = [] {
			return Steps{}.hold(ButtonId::Shift).pad(am_ledger::kPadSelectionX, am_ledger::kPadSelectionY).release(ButtonId::Shift);
		};
		const auto shortcut_lane = [](uint8_t x, uint8_t y) {
			const bind::LaneOwner owner = deluge::gui::shell_host::automation_facts().owner_of(std::nullopt, false);
			const std::optional<project::ParamTarget> target = deluge::modulation::params::kSoundParamShortcuts[x][y];
			return target ? project::ParamAddress::of(owner.owner, *target, owner.clip_id) : project::ParamAddress{};
		};
		// The lane's layers after two pads selected on row 4 and both encoders turned
		const auto two_selected_turned = [&](uint8_t left, uint8_t right) {
			RootRun run{K::SYNTH};
			run.feed(editor().then(zoomed_out()).then(select_mode()));
			run.settle();
			const auto before = layers_of(lpf());
			run.feed(Steps{}
			             .down(left, 4)
			             .down(right, 4)
			             .turn(EncoderRole::GoldUpper, 1)
			             .turn(EncoderRole::GoldLower, 1)
			             .up(right, 4)
			             .up(left, 4));
			run.settle();
			return std::pair{before, layers_of(lpf())};
		};

		// The editor's pad selection, as the scene holds it
		const auto selection = [] {
			const auto* editor = std::get_if<deluge::ui::scenes::automation::ParamEditor>(&RootRun::scene().editor());
			return editor != nullptr ? editor->selection : deluge::ui::scenes::automation::PadSelection{};
		};
		using deluge::ui::scenes::automation::Column;
		using deluge::ui::scenes::automation::Range;
		const auto is_range = [&] { return std::holds_alternative<Range>(selection()); };
		const auto knob_at_column = [](uint8_t x) {
			return deluge::gui::shell_host::automation_facts().knob_at(lpf(), ClipColumns{}.pos(x));
		};

		// #5425's 43d06b1e4: turning one end of two pads selected, however far, leaves the other end's value
		it("TurningOneEndOfTwoSelectedPadsLeavesTheOther", _ {
			RootRun run{K::SYNTH};
			run.feed(editor().then(select_mode()));
			run.settle();
			const ClipColumns columns;
			const int32_t left = columns.pos(0);
			const int32_t right = columns.pos(5) + columns.zoom - 3; // the right pad's last node
			const auto value_at = [](int32_t pos) {
				const std::optional<deluge::bridge::LaneTarget> lane = deluge::bridge::lane_exact(*currentSong, lpf());
				return lane ? project::getValueAtPos(deluge::bridge::frame_of(*lane), *deluge::bridge::doc_of(*lane),
				                                     static_cast<uint32_t>(pos), getCurrentClip()->loopLength())
				            : 0;
			};
			run.feed(Steps{}.down(0, 4).down(5, 4).up(0, 4).up(5, 4));
			run.settle();
			const bool two = is_range();
			const int32_t left_value = value_at(left);
			Steps up;
			Steps down;
			for (int32_t turn = 0; turn < 80; ++turn) {
				up.turn(EncoderRole::GoldUpper, 1);
				down.turn(EncoderRole::GoldLower, -1);
			}
			run.feed(up);
			run.settle();
			const std::array<int32_t, 2> after_right{value_at(left), value_at(right)};
			run.feed(down);
			run.settle();
			expect(two).to_be_true();
			expect(after_right).to_equal(std::array{left_value, std::numeric_limits<int32_t>::max()});
			expect(std::array{value_at(left), value_at(right)})
			    .to_equal(std::array{std::numeric_limits<int32_t>::min(), after_right[1]});
		});

		// #5425's renderAutomationDisplayForMultiPadPress: a range whose right column starts at the clip's end (the
		// clip shortened under it) has no pair to show; the screen shows the left column's value as one selected
		it("a range whose right end the clip no longer reaches shows no pair", _ {
			std::string single;
			{
				RootRun run{K::SYNTH};
				run.feed(editor().then(select_mode()).pad(0, 4));
				run.settle();
				single = run.last.oled;
			}
			RootRun run{K::SYNTH};
			run.feed(editor().then(select_mode()).down(0, 4).down(5, 4).up(0, 4).up(5, 4));
			run.settle();
			const std::string pair = run.last.oled;
			getCurrentClip()->setLoopLength(5 * ClipColumns{}.zoom);
			run.feed(Steps{}.turn(EncoderRole::GoldUpper, 1));
			run.settle();
			expect(pair).not_().to_equal(single, "the pair while the clip reaches it");
			expect(run.last.oled).to_equal(single);
		});

		// #5459's selection display (main f5d832929): what the rings show of a pad selection as it changes. A ring's
		// level is its knob position plus 64; a range's left end is on the lower knob's ring, its right on the upper's.
		const auto range_at = [&](uint8_t first, uint8_t second) {
			const auto now = selection();
			const Range* range = std::get_if<Range>(&now);
			return range != nullptr && range->first.x == first && range->second.x == second;
		};
		const auto column_at = [&](uint8_t x) {
			const auto now = selection();
			const Column* column = std::get_if<Column>(&now);
			return column != nullptr && column->x == x;
		};
		const auto rings_of = [](int32_t left_pos, int32_t right_pos) {
			const bind::AutomationFacts& f = deluge::gui::shell_host::automation_facts();
			return std::pair<int, int>{f.knob_at(lpf(), left_pos).value_or(-999) + 64,
			                           f.knob_at(lpf(), right_pos).value_or(-999) + 64};
		};
		const auto middle_of = [](uint8_t x) {
			const ClipColumns columns;
			return bind::column_middle(columns.pos(x), columns.square(x).length);
		};
		const auto raise = [](uint8_t x, int32_t turns) {
			Steps steps;
			steps.pad(x, 4);
			for (int32_t turn = 0; turn < turns; ++turn) {
				steps.turn(EncoderRole::GoldLower, 1);
			}
			return steps;
		};
		const auto shift_right = [] { return Steps{}.hold(ButtonId::YEnc).turn(EncoderRole::Horizontal, 1).release(ButtonId::YEnc); };

		it("APadOfTwoSelectedTappedShowsItsValueAsOneSelectedAlone", _ {
			RootRun run{K::SYNTH};
			run.feed(editor().then(select_mode()).down(0, 4).down(5, 4).up(0, 4).up(5, 4));
			Steps ramp;
			for (int32_t turn = 0; turn < 80; ++turn) {
				ramp.turn(EncoderRole::GoldLower, -1).turn(EncoderRole::GoldUpper, 1);
			}
			run.feed(ramp);
			run.settle();
			const bool two = range_at(0, 5);
			run.feed(Steps{}.pad(0, 4));
			run.settle();
			const bool one = column_at(0);
			const std::pair<int, int> tapped = rings();
			run.feed(Steps{}.pad(0, 4));
			run.settle();
			expect(two).to_be_true();
			expect(one).to_be_true();
			expect(tapped).to_equal(rings());
			expect(tapped).to_equal(rings_of(middle_of(0), middle_of(0)));
		});

		it("ATurnThatScrollsNothingKeepsTwoSelectedPads", _ {
			RootRun run{K::SYNTH};
			getCurrentClip()->setLoopLength(8 * ClipColumns{}.zoom);
			run.feed(editor().then(select_mode()).down(0, 4).down(5, 4).up(0, 4).up(5, 4));
			run.settle();
			const bool two = range_at(0, 5);
			run.feed(Steps{}.turn(EncoderRole::Horizontal, 1));
			run.settle();
			expect(two).to_be_true();
			expect(ClipColumns{}.scroll).to_equal(0);
			expect(range_at(0, 5)).to_be_true();
		});

		it("AHorizontalTurnWhileTwoPadsAreHeldKeepsThemSelected", _ {
			RootRun run{K::SYNTH};
			run.feed(editor().down(0, 4).down(5, 4));
			run.settle();
			const bool two = range_at(0, 5);
			run.feed(Steps{}.turn(EncoderRole::Horizontal, 1));
			run.settle();
			const bool still = range_at(0, 5);
			run.feed(Steps{}.up(5, 4).up(0, 4));
			run.settle();
			expect(two).to_be_true();
			expect(still).to_be_true();
		});

		it("ShiftingTheAutomationKeepsTwoSelectedPadsShowingTheirNewValues", _ {
			RootRun run{K::SYNTH};
			getCurrentClip()->setLoopLength(8 * ClipColumns{}.zoom);
			run.feed(editor().then(select_mode()).then(raise(7, 8)).down(0, 4).down(7, 4).up(0, 4).up(7, 4));
			run.settle();
			const bool two = range_at(0, 7);
			const std::pair<int, int> before = rings();
			run.feed(shift_right());
			run.settle();
			expect(two).to_be_true();
			expect(before.first).not_().to_equal(before.second);
			expect(range_at(0, 7)).to_be_true();
			expect(rings()).to_equal(std::pair{before.second, before.first});
		});

		it("ShiftingTheAutomationShowsTheValueShiftedUnderASelectedPad", _ {
			RootRun run{K::SYNTH};
			getCurrentClip()->setLoopLength(8 * ClipColumns{}.zoom);
			run.feed(editor().then(select_mode()).then(raise(7, 8)));
			run.settle();
			const int last = rings().first;
			run.feed(Steps{}.pad(0, 4));
			run.settle();
			const int first = rings().first;
			run.feed(shift_right());
			run.settle();
			expect(last).not_().to_equal(first);
			expect(column_at(0)).to_be_true();
			expect(rings()).to_equal(std::pair{last, last});
		});

		it("ScrollingShowsTheStepUnderTheSelectedPad", _ {
			RootRun run{K::SYNTH};
			const int32_t page = static_cast<int32_t>(bind::kLaneColumns) * ClipColumns{}.zoom;
			getCurrentClip()->setLoopLength(2 * page);
			run.feed(editor());
			run.settle();
			(void)deluge::gui::shell_host::automation_edits().write_region(
			    lpf(), {.pos = page, .length = ClipColumns{}.zoom}, row_knob(7), project::Interpolation::step());
			run.feed(select_mode().pad(0, 4));
			run.settle();
			const std::pair<int, int> first_page = rings();
			run.feed(Steps{}.turn(EncoderRole::Horizontal, 1));
			run.settle();
			expect(ClipColumns{}.scroll).to_equal(page);
			expect(column_at(0)).to_be_true();
			expect(rings()).not_().to_equal(first_page);
			expect(rings()).to_equal(rings_at(row_knob(7)));
		});

		it("ShorteningAClipShowsTheLeftOfTwoSelectedPadsAlone", _ {
			RootRun run{K::SYNTH};
			const int32_t zoom = ClipColumns{}.zoom;
			getCurrentClip()->setLoopLength(8 * zoom);
			run.feed(editor().then(select_mode()).then(raise(7, 8)).down(0, 4).down(7, 4).up(0, 4).up(7, 4));
			run.settle();
			const std::pair<int, int> before = rings();
			run.feed(Steps{}.hold(ButtonId::Shift).turn(EncoderRole::Horizontal, -1).release(ButtonId::Shift));
			run.settle();
			expect(before.first).not_().to_equal(before.second);
			expect(getCurrentClip()->loopLength()).to_be_less_than(8 * zoom);
			expect(column_at(0)).to_be_true();
			expect(rings()).to_equal(std::pair{before.first, before.first});
		});

		it("UndoInPadSelectionModeShowsTheSelectedPadsValue", _ {
			RootRun run{K::SYNTH};
			run.feed(editor().then(select_mode()).pad(5, 0));
			for (int32_t turn = 0; turn < 7; ++turn) {
				run.feed(Steps{}.turn(EncoderRole::GoldLower, 1));
			}
			run.feed(Steps{}.tap(ButtonId::Back));
			run.settle();
			const std::pair<int, int> undone = rings();
			const std::pair<int, int> undone_lane = rings_of(middle_of(5), middle_of(5));
			// The range's right end raised first, so its two ends show apart
			run.feed(Steps{}.pad(9, 0));
			for (int32_t turn = 0; turn < 8; ++turn) {
				run.feed(Steps{}.turn(EncoderRole::GoldLower, 1));
			}
			run.feed(Steps{}.down(2, 0).down(9, 0).up(9, 0).up(2, 0));
			for (int32_t turn = 0; turn < 6; ++turn) {
				run.feed(Steps{}.turn(EncoderRole::GoldLower, 1));
			}
			run.feed(Steps{}.tap(ButtonId::Back));
			run.settle();
			const ClipColumns columns;
			expect(undone).to_equal(undone_lane);
			expect(range_at(2, 9)).to_be_true();
			expect(rings().first).not_().to_equal(rings().second);
			expect(rings()).to_equal(rings_of(columns.pos(2), columns.pos(10) - 3));
		});

		// #5459: a pad past the clip's end has no step, so a press there is ignored
		it("APadPastAClipsEndPressedWhileOneInItIsHeldIsIgnored", _ {
			RootRun run{K::SYNTH};
			run.feed(editor().then(zoomed_out()));
			run.settle();
			const std::optional<int32_t> before = knob_at_column(1);
			run.feed(Steps{}.down(1, 4).down(10, 6));
			run.settle(600);
			const bool two = is_range();
			run.feed(Steps{}.turn(EncoderRole::GoldLower, 1).up(10, 6).up(1, 4));
			run.settle();
			expect(two).to_be_false();
			expect(knob_at_column(1)).not_().to_equal(before);
		});

		it("APadInAClipPressedWhileOnePastItsEndIsHeldIsSelectedAlone", _ {
			RootRun run{K::SYNTH};
			run.feed(editor().then(zoomed_out()));
			run.settle();
			const std::optional<int32_t> before = knob_at_column(1);
			run.feed(Steps{}.down(10, 6).down(1, 4));
			run.settle(600);
			const bool two = is_range();
			run.feed(Steps{}.turn(EncoderRole::GoldLower, 1).up(1, 4).up(10, 6));
			run.settle();
			expect(two).to_be_false();
			expect(knob_at_column(1)).not_().to_equal(before);
		});

		it("TheAutomationEditorsRightEncoderLeavesAClipAloneOnAPadPastItsEnd", _ {
			RootRun run{K::SYNTH};
			run.feed(editor().then(select_mode()));
			run.settle();
			const auto before = layers_of(lpf());
			run.feed(Steps{}.down(0, 4).down(1, 4));
			run.settle();
			const bool both = is_range();
			getCurrentClip()->setLoopLength(ClipColumns{}.zoom);
			run.feed(Steps{}.turn(EncoderRole::GoldUpper, 1).up(1, 4).up(0, 4));
			run.settle();
			expect(both).to_be_true();
			expect(layers_of(lpf())).to_equal(before);
		});

		it("APadPastAClipsEndPressedInPadSelectionModeIsIgnored", _ {
			RootRun run{K::SYNTH};
			run.feed(editor().then(zoomed_out()).then(select_mode()));
			run.settle();
			run.feed(Steps{}.pad(3, 4).pad(10, 4));
			run.settle();
			const auto one = selection();
			const std::optional<int32_t> before = knob_at_column(3);
			run.feed(Steps{}.turn(EncoderRole::GoldLower, 8));
			run.settle();
			const bool turned = knob_at_column(3) != before;
			run.feed(Steps{}.down(0, 4).down(5, 4).up(0, 4).up(5, 4).pad(10, 4));
			run.settle();
			expect(one).to_equal(deluge::ui::scenes::automation::PadSelection{Column{.x = 3, .y = 4}});
			expect(turned).to_be_true();
			expect(selection()).to_equal(deluge::ui::scenes::automation::PadSelection{
			    Range{.first = {.x = 0, .y = 4}, .second = {.x = 5, .y = 4}, .from_hold = true}});
		});

		// b4927298f's form: a press past the clip's end is ignored, so creates no route; nor does the turn of the
		// right of two pads selected once the clip no longer reaches it; a pad selected in the clip, then turned,
		// creates it
		it("TheAutomationEditorsEncoderCreatesARouteOnlyWhereItWrites", _ {
			RootRun run{K::SYNTH};
			const project::ParamAddress cable = shortcut_lane(kCableX, kCableY);
			run.feed(Steps{}.pad(kCableX, kCableY).then(zoomed_out()));
			run.settle();
			const bool opened = lane_held(cable);
			// A pad past the clip's end, pressed
			run.feed(Steps{}.pad(10, 4));
			run.settle();
			const bool past = lane_held(cable);
			// Two pads selected in the clip, the right one turned once the clip no longer reaches it
			const int32_t length = getCurrentClip()->loopLength();
			run.feed(select_mode().down(0, 4).down(1, 4).up(1, 4).up(0, 4));
			run.settle();
			getCurrentClip()->setLoopLength(ClipColumns{}.zoom);
			run.feed(Steps{}.turn(EncoderRole::GoldUpper, 1));
			run.settle();
			getCurrentClip()->setLoopLength(length);
			const bool right_past = lane_held(cable);
			// A pad in the clip, selected, then turned
			run.feed(Steps{}.pad(1, 4));
			run.settle();
			const bool selected = lane_held(cable);
			run.feed(Steps{}.turn(EncoderRole::GoldLower, 1));
			run.settle();
			expect(std::array{opened, past, right_past, selected, lane_held(cable)})
			    .to_equal(std::array{false, false, false, false, true});
		});

		// A kit row longer than its clip: its pads reach to the row's own end
		it("a kit row longer than its clip takes pads to the row's end", _ {
			RootRun run{K::KIT};
			run.feed(editor().then(zoomed_out()));
			run.settle();
			auto* clip = static_cast<InstrumentClip*>(getCurrentClip());
			auto* kit = static_cast<Kit*>(clip->output);
			NoteRow* row = clip->getNoteRowForDrum(kit->selected_drum());
			expect(row).not_().to_be_null();
			if (row == nullptr) {
				return;
			}
			row->setLoopLengthIfIndependent(clip->loopLength() * 3 / 2); // 12 of the zoomed-out columns
			const std::optional<int32_t> before = knob_at_column(10);
			run.feed(Steps{}.pad(10, 6));
			run.settle();
			expect(knob_at_column(10)).not_().to_equal(before);
		});

		it("SelectingAPadOfARouteTheClipLacksAuditionsTheClipsOtherAutomation", _ {
			RootRun run{K::SYNTH};
			const project::ParamAddress pan = shortcut_lane(kPanX, kPanY);
			const project::ParamAddress cable = shortcut_lane(kCableX, kCableY);
			bind::AutomationEdits& edits = deluge::gui::shell_host::automation_edits();
			const ClipColumns columns;
			// Pan steps up at the second pad, written from the overview
			edits.write_region(pan, columns.square(0), row_knob(1), project::Interpolation::step());
			edits.write_region(pan, columns.square(1), row_knob(6), project::Interpolation::step());
			run.settle();
			const std::optional<deluge::bridge::LaneTarget> lane = deluge::bridge::lane_exact(*currentSong, pan);
			expect(lane.has_value()).to_be_true();
			if (!lane) {
				return;
			}
			const auto value_at = [&](int32_t pos) {
				return project::getValueAtPos(deluge::bridge::frame_of(*lane), *deluge::bridge::doc_of(*lane),
				                              static_cast<uint32_t>(pos), columns.length);
			};
			const int32_t second = value_at(columns.pos(1));
			expect(second).not_().to_equal(value_at(columns.pos(0)));
			// The cable's lane from the overview, pad-selection mode, the second pad
			run.feed(Steps{}.pad(kCableX, kCableY).then(select_mode()).pad(1, 4));
			run.settle();
			alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
			ModelStackWithAutoParam* const stack = deluge::test::param_stack_exact(*currentSong, pan, memory);
			const std::optional<int32_t> auditioned =
			    stack != nullptr ? std::optional{deluge::players::shownValue(*stack)} : std::nullopt;
			expect(std::tuple{selected_lane(), auditioned, lane_held(cable)})
			    .to_equal(std::tuple{cable, std::optional{second}, false});
		});
	});

	it("files a single region write as one undo step, the region and its two pinned neighbours its only nodes", _ {
		RootRun run{K::SYNTH};
		run.feed(editor());
		run.settle();
		const int32_t before = undo_depth();
		(void)pad_write(deluge::gui::shell_host::automation_edits(), 3, 5);
		run.settle();
		expect(undo_depth()).to_equal(before + 1);
		expect(am::lane_digest(am::editor_type())).to_contain(std::string{" n=3: 69/"});
	});

	it("UndoingTheEditorsThirdPadLeavesTheLaneAsTwoPadsLeftIt", _ {
		const Steps two = editor().pad(2, 5).pad(6, 2);
		const auto layers_after = [](const Steps& steps) {
			RootRun run{K::SYNTH};
			run.feed(steps);
			run.settle();
			return layers_of(lpf());
		};
		Steps three_undone = two;
		three_undone.pad(10, 6).tap(ButtonId::Back);
		expect(layers_after(three_undone)).to_equal(layers_after(two));
	});

	it("TheEditorsPadsLeaveTheClipValueUnderTheirCurveAndUndoingOneKeepsIt", _ {
		// #5425's setValueForRegion, stopped: each pad's value plays as the curve's, the clip value under it kept, so
		// the knob reads it back once a pad is undone (ce01-clip-clipboard's undo after painting the filter)
		RootRun run{K::SYNTH};
		run.feed(editor());
		run.settle();
		const std::optional<int64_t> clip = layers_of(lpf()).first;
		run.feed(Steps{}.pad(2, 5).pad(6, 2).pad(10, 6));
		run.settle();
		const std::optional<int64_t> painted = layers_of(lpf()).first;
		run.feed(Steps{}.tap(ButtonId::Back));
		run.settle();
		expect(std::pair{painted, layers_of(lpf()).first}).to_equal(std::pair{clip, clip});
	});

	it("makes a cable its sound does not hold yet with a write to its depth, one undo taking back both", _ {
		RootRun run{K::SYNTH};
		run.feed(editor());
		run.settle();
		// The cable's lane by its shortcut, never selected: selecting it in the editor makes the cable.
		const bind::LaneOwner owner = deluge::gui::shell_host::automation_facts().owner_of(std::nullopt, false);
		const std::optional<project::ParamTarget> target =
		    deluge::modulation::params::kSoundParamShortcuts[kCableX][kCableY];
		expect(target.has_value()).to_be_true();
		const project::ParamAddress cable = project::ParamAddress::of(owner.owner, *target, owner.clip_id);
		expect(lane_held(cable)).to_be_false();
		const int32_t before = undo_depth();
		edits_write_cable(cable);
		run.settle();
		expect(lane_held(cable)).to_be_true();
		const project::DocAutoParam* const doc = deluge::bridge::doc_at(*currentSong, cable);
		expect(doc).not_().to_be_null();
		if (doc != nullptr) {
			expect(doc->nodes().empty()).to_be_false();
		}
		expect(undo_depth()).to_equal(before + 1);
		(void)actionLogger.undo();
		run.settle();
		expect(lane_held(cable)).to_be_false();
		expect(undo_depth()).to_equal(before);
	});

	it("draws a MIDI clip's overview over CCs it does not hold, making none and taking no undo step", _ {
		RootRun run{K::MIDI};
		const bind::LaneOwner owner = deluge::gui::shell_host::automation_facts().owner_of(std::nullopt, false);
		const project::ParamAddress cc74 = project::ParamAddress::of(
		    owner.owner, {.space = project::ParamSpace::MIDI_CC, .id = deluge::plugin::ParamId{kRenamedCc}},
		    owner.clip_id);
		run.settle();
		run.settle();
		expect(lane_held(cc74)).to_be_false();
		expect(undo_depth()).to_equal(0);
	});

	it("makes a CC its MIDI clip does not hold yet with a pad's write in the param editor, one undo taking back both",
	   _ {
		   RootRun run{K::MIDI};
		   const bind::LaneOwner owner = deluge::gui::shell_host::automation_facts().owner_of(std::nullopt, false);
		   const project::ParamAddress cc74 = project::ParamAddress::of(
		       owner.owner, {.space = project::ParamSpace::MIDI_CC, .id = deluge::plugin::ParamId{kRenamedCc}},
		       owner.clip_id);
		   run.feed(Steps{}.pad(kCc74X, kCc74Y));
		   run.settle();
		   expect(lane_held(cc74)).to_be_false();
		   const int32_t before = undo_depth();
		   run.feed(Steps{}.pad(4, 5));
		   run.settle();
		   expect(lane_held(cc74)).to_be_true();
		   const project::DocAutoParam* const doc = deluge::bridge::doc_at(*currentSong, cc74);
		   expect(doc).not_().to_be_null();
		   if (doc != nullptr) {
			   expect(doc->nodes().empty()).to_be_false();
		   }
		   expect(undo_depth()).to_equal(before + 1);
		   run.feed(Steps{}.tap(ButtonId::Back));
		   run.settle();
		   expect(lane_held(cc74)).to_be_false();
		   expect(undo_depth()).to_equal(before);
	   });

	// Main's delete finds a missing lane it can make, since its lookup makes it; ours makes nothing and still says so
	// (a lane none can make shows nothing: automation_differential_spec's full mod matrix case).
	it("shows AUTOMATION DELETED for a CC its MIDI clip does not hold, making nothing and taking no undo step", _ {
		RootRun run{K::MIDI};
		const bind::LaneOwner owner = deluge::gui::shell_host::automation_facts().owner_of(std::nullopt, false);
		const project::ParamAddress cc74 = project::ParamAddress::of(
		    owner.owner, {.space = project::ParamSpace::MIDI_CC, .id = deluge::plugin::ParamId{kRenamedCc}},
		    owner.clip_id);
		run.feed(Steps{}.pad(kCc74X, kCc74Y));
		run.settle();
		run.forget_popups();
		const int32_t before = undo_depth();
		run.feed(Steps{}.hold(ButtonId::XEnc).tap(ButtonId::Back).release(ButtonId::XEnc));
		run.settle();
		expect(edit_popups_only(run.popups)).to_equal(std::string{"popup Automation deleted\n"});
		expect(lane_held(cc74)).to_be_false();
		expect(undo_depth()).to_equal(before);
		// The REDO gesture finds nothing the delete left to redo.
		const int32_t redo = am::detail::redo_steps();
		run.feed(Steps{}.hold(ButtonId::Shift).tap(ButtonId::Back).release(ButtonId::Shift));
		run.settle();
		expect(lane_held(cc74)).to_be_false("after REDO");
		expect(undo_depth()).to_equal(before);
		expect(am::detail::redo_steps()).to_equal(redo);
	});

	it("makes a kit row's expression set with a pad's write in its step, the UNDO button leaving no set and REDO bringing back both", _ {
		RootRun run{K::KIT};
		const auto expression_set = [] {
			::Drum* const drum = static_cast<Kit*>(getCurrentClip()->output)->selected_drum();
			::NoteRow* const row = drum != nullptr ? getCurrentInstrumentClip()->getNoteRowForDrum(drum) : nullptr;
			return row != nullptr ? static_cast<const void*>(row->paramManager.getExpressionParamSet()) : nullptr;
		};
		run.feed(Steps{}.pad(15, 0));
		run.settle();
		expect(expression_set()).to_be_null("the row starts with no expression lanes");
		const int32_t before = undo_depth();
		run.feed(Steps{}.pad(4, 5));
		run.settle();
		expect(expression_set()).not_().to_be_null("the write makes the set");
		expect(undo_depth()).to_equal(before + 1);
		const std::string written = am::lane_digest(am::editor_type());
		expect(written).to_contain(std::string{" n=3: "}, "the write's region and its two pins");
		run.feed(Steps{}.tap(ButtonId::Back));
		run.settle();
		expect(expression_set()).to_be_null("the undo takes back the set with the write");
		expect(undo_depth()).to_equal(before);
		run.feed(Steps{}.hold(ButtonId::Shift).tap(ButtonId::Back).release(ButtonId::Shift));
		run.settle();
		expect(expression_set()).not_().to_be_null("the REDO makes the set again");
		expect(am::lane_digest(am::editor_type())).to_equal(written, "and its nodes");
		expect(undo_depth()).to_equal(before + 1);
	});

	it("makes a CC its MIDI clip does not hold yet through the write_region port, one undo taking back both", _ {
		RootRun run{K::MIDI};
		run.settle();
		const bind::LaneOwner owner = deluge::gui::shell_host::automation_facts().owner_of(std::nullopt, false);
		// The view's overview makes no CC's lane: the write meets a CC the clip does not hold
		const auto cc_at = [&](uint32_t cc) {
			return project::ParamAddress::of(
			    owner.owner, {.space = project::ParamSpace::MIDI_CC, .id = deluge::plugin::ParamId{cc}}, owner.clip_id);
		};
		const std::optional<project::ParamAddress> missing = cc_at(kRenamedCc);
		actionLogger.deleteAllLogs();
		expect(lane_held(*missing)).to_be_false();
		if (lane_held(*missing)) {
			return;
		}
		const int32_t before = undo_depth();
		deluge::gui::shell_host::automation_edits().write_region(
		    *missing, ClipColumns{}.square(4), scale::press_knob(bind::LaneShape::Unipolar, {.y = 5}, false),
		    project::Interpolation::step());
		expect(lane_held(*missing)).to_be_true();
		const project::DocAutoParam* const doc = deluge::bridge::doc_at(*currentSong, *missing);
		expect(doc).not_().to_be_null();
		if (doc != nullptr) {
			expect(doc->nodes().empty()).to_be_false();
		}
		expect(undo_depth()).to_equal(before + 1);
		(void)actionLogger.undo();
		expect(lane_held(*missing)).to_be_false();
		expect(undo_depth()).to_equal(before);
	});

	// `main`'s `automationModEncoderActionForUnselectedPad` and `updateAutomationModPosition` act on the clip's own
	// model stack, which for a CV clip is the clip the editor shows: a gold knob's turn with no pad held writes the
	// lane, and both rings follow it, as a held pad's press sets them to its value.
	it("edits a CV clip's expression lane from a gold knob with no pad held, both rings following, as main's view does",
	   _ {
		RootRun run{K::CV};
		run.feed(cv_editor());
		run.settle();
		const project::ParamAddress lane = selected_lane();
		const auto shown = [&] { return deluge::gui::shell_host::automation_facts().shown_knob(lane).value_or(-1); };
		expect(shown()).to_equal(0, "the unwritten lane at its centre");
		run.feed(Steps{}.turn(EncoderRole::GoldLower, 5));
		run.settle();
		// `main`'s turn moves the knob a step a detent, and both rings to its level, the knob's position plus 64.
		expect(shown()).to_equal(5, "the turn writes the lane");
		expect(static_cast<int>(deluge::ui::test::indicator_level(0))).to_equal(69, "the lower indicator");
		expect(static_cast<int>(deluge::ui::test::indicator_level(1))).to_equal(69, "the upper indicator");
		run.feed(Steps{}.down(4, 7));
		run.settle();
		expect(static_cast<int>(deluge::ui::test::indicator_level(0))).to_equal(128, "a press on the top row: main's nonPatchCablePadPressValues[7]");
		expect(static_cast<int>(deluge::ui::test::indicator_level(1))).to_equal(128);
		run.feed(Steps{}.up(4, 7));
	});

	it("pastes a CV clip's expression lane at the value it was copied at", _ {
		const auto [source, pasted] = copied_and_pasted(K::CV, cv_editor().pad(4, 3).then(two_windows()));
		expect(source.has_value()).to_be_true();
		expect(pasted).to_equal(source);
	});

	it("pastes a MIDI clip's pitch bend at the value it was copied at", _ {
		const auto [source, pasted] =
		    copied_and_pasted(K::MIDI, Steps{}.pad(kBendX, kBendY).pad(4, 5).then(two_windows()));
		expect(source.has_value()).to_be_true();
		expect(pasted).to_equal(source);
	});

	it("pastes a cable's depth at the value it was copied at", _ {
		const auto [source, pasted] =
		    copied_and_pasted(K::SYNTH, Steps{}.pad(kCableX, kCableY).pad(4, 5).then(two_windows()));
		expect(source.has_value()).to_be_true();
		expect(pasted).to_equal(source);
	});

	// #5425's f751ab258: a page past the clip's end (a longer row lets the editor scroll there, the clip's length no
	// whole number of pages) has no step to paste onto, as a pad there has none to write: nothing is pasted, no node
	// lands past the end, and the paste says so; a pad pressed after still edits its step
	it("PastingOnAPagePastTheClipsEndPastesNothing", _ {
		RootRun run{K::SYNTH};
		run.feed(editor());
		run.settle();
		bind::AutomationEdits& edits = deluge::gui::shell_host::automation_edits();
		const ClipColumns columns;
		draw_flat(lpf(), 0, 2);
		expect(said::copy(edits, lpf(), columns.window())).to_be_true();
		getCurrentClip()->setLoopLength(15 * columns.zoom);
		const std::vector<std::pair<int32_t, int64_t>> before = nodes_of(lpf());
		run.settle();
		run.forget_popups();
		expect(said::paste(edits, lpf(), columns.window(static_cast<int32_t>(bind::kLaneColumns)))).to_be_false();
		run.settle();
		expect(nodes_of(lpf())).to_equal(before);
		expect(edit_popups_only(run.popups)).to_equal(std::string{"popup Can't paste automation\n"});
		run.feed(Steps{}.pad(1, 6));
		run.settle();
		expect(deluge::gui::shell_host::automation_facts().knob_at(lpf(), columns.pos(1))).to_equal(row_knob(6));
	});

	it("paste on the last partial page in the clip still pastes", _ {
		RootRun run{K::SYNTH};
		run.feed(editor());
		run.settle();
		bind::AutomationEdits& edits = deluge::gui::shell_host::automation_edits();
		const ClipColumns columns;
		draw_flat(lpf(), 0, 2);
		expect(said::copy(edits, lpf(), columns.window())).to_be_true();
		getCurrentClip()->setLoopLength(15 * columns.zoom);
		expect(said::paste(edits, lpf(), columns.window(8))).to_be_true();
		expect(last_node_pos(lpf())).to_be_less_than(15 * columns.zoom);
	});

	// The Edit itself refuses such a paste: no undo step, nothing posted to the render
	it("PasteParamAutomation at or past the lane's end leaves no undo step", _ {
		RootRun run{K::SYNTH};
		run.feed(editor());
		run.settle();
		const ClipColumns columns;
		draw_flat(lpf(), 0, 2);
		const std::optional<deluge::bridge::LaneTarget> lane = deluge::bridge::lane_exact(*currentSong, lpf());
		expect(lane.has_value()).to_be_true();
		if (!lane) {
			return;
		}
		CopiedParamAutomation copied;
		deluge::automation::copy(*lane, 0, columns.length, &copied, false, columns.length);
		const int32_t length = 15 * columns.zoom;
		getCurrentClip()->setLoopLength(length);
		const std::vector<std::pair<int32_t, int64_t>> before = nodes_of(lpf());
		actionLogger.deleteAllLogs();
		deluge::edits::Context ctx{*currentSong, currentSong->project};
		deluge::edits::PasteParamAutomation paste{lpf(), length, length + columns.length, 1.0F, &copied,
		                                          deluge::edits::SetParamValue::Resolve::WRITE};
		const Error error = deluge::edits::apply(ctx, paste);
		expect(error).not_().to_equal(Error::NONE);
		expect(actionLogger.firstAction[BEFORE]).to_be_null();
		expect(nodes_of(lpf())).to_equal(before);
		actionLogger.deleteAllLogs();
	});

	// A kit row longer than its clip: its own end bounds the paste, not the clip's
	it("pastes onto a kit row's page past its clip's end but inside the row, and not past the row's end", _ {
		RootRun run{K::KIT};
		run.feed(editor());
		run.settle();
		const auto* editor_state = std::get_if<deluge::ui::scenes::automation::ParamEditor>(&RootRun::scene().editor());
		expect(editor_state).not_().to_be_null();
		if (editor_state == nullptr) {
			return;
		}
		const project::ParamAddress lane = editor_state->address;
		auto* clip = static_cast<InstrumentClip*>(getCurrentClip());
		NoteRow* row = clip->getNoteRowForDrum(static_cast<Kit*>(clip->output)->selected_drum());
		expect(row).not_().to_be_null();
		if (row == nullptr) {
			return;
		}
		const ClipColumns columns;
		clip->setLoopLength(columns.length);
		row->setLoopLengthIfIndependent(columns.length * 3 / 2);
		bind::AutomationEdits& edits = deluge::gui::shell_host::automation_edits();
		draw_flat(lane, 0, 2);
		expect(said::copy(edits, lane, columns.window())).to_be_true();
		expect(said::paste(edits, lane, columns.window(static_cast<int32_t>(bind::kLaneColumns)))).to_be_true();
		row->setLoopLengthIfIndependent(columns.length);
		expect(said::paste(edits, lane, columns.window(static_cast<int32_t>(bind::kLaneColumns)))).to_be_false();
	});

	// The engine's paste does nothing for a region starting at or past the end, for any caller (#5425's
	// AutoParam::paste)
	it("the engine pastes nothing at or past the lane's end", _ {
		RootRun run{K::SYNTH};
		run.feed(editor());
		run.settle();
		const ClipColumns columns;
		draw_flat(lpf(), 0, 2);
		const std::optional<deluge::bridge::LaneTarget> lane = deluge::bridge::lane_exact(*currentSong, lpf());
		expect(lane.has_value()).to_be_true();
		if (!lane) {
			return;
		}
		CopiedParamAutomation copied;
		deluge::automation::copy(*lane, 0, columns.length, &copied, false, columns.length);
		const int32_t length = 15 * columns.zoom;
		getCurrentClip()->setLoopLength(length);
		const std::vector<std::pair<int32_t, int64_t>> before = nodes_of(lpf());
		for (const int32_t start : {length, length + columns.zoom}) {
			const deluge::project::LaneWriteScope scope{deluge::project::LaneWrite::Load}; // the kernel alone, outside any step
			deluge::automation::paste(*lane, start, start + columns.length, 1.0F, &copied, false, length);
			expect(nodes_of(lpf())).to_equal(before);
		}
	});

	it("refuses a copy of an empty lane and then a paste, as main's popups say", _ {
		RootRun run{K::SYNTH};
		run.feed(editor());
		run.settle();
		run.forget_popups();
		bind::AutomationEdits& edits = deluge::gui::shell_host::automation_edits();
		const ClipColumns columns;
		expect(lpf()).not_().to_equal(project::ParamAddress{});
		expect(said::copy(edits, lpf(), columns.window())).to_be_false();
		expect(said::paste(edits, lpf(), columns.window())).to_be_false();
		run.settle();
		expect(run.popups).to_equal(std::string{"popup No automation to copy\npopup No automation to paste\n"});
	});

	// `main`'s screen and rings follow a write from outside the editor (a learned CC) only through
	// `displayAutomation`, which a held pad or range gates (`UI_MODE_NOTES_PRESSED`): both stay on the press's value
	// until the hold ends, and show the written value from then.
	it("keeps the screen and both rings on a held pad's or range's value through a write from outside, until the "
	   "hold ends",
	   _ {
		const auto rings = [] {
			return std::format("{} {}", deluge::ui::test::indicator_level(0), deluge::ui::test::indicator_level(1));
		};
		for (const bool two : {false, true}) {
			const std::string what = two ? "range" : "pad";
			RootRun run{K::SYNTH};
			run.feed(editor());
			run.feed(two ? Steps{}.down(kRangeFirstX, kRangeFirstY).down(kRangeSecondX, kRangeSecondY)
			             : Steps{}.down(4, 2));
			run.settle();
			const std::string held_oled = run.last.oled;
			// `main`'s press sets the rings to its value, `nonPatchCablePadPressValues`: row 2's 37, or a range's two
			// ends, row 1's 18 and row 6's 110.
			const std::string held_rings = two ? "18 110" : "37 37";
			expect(rings()).to_equal(held_rings, what + ": the rings the press set");
			const std::optional<int32_t> knob = deluge::gui::shell_host::automation_facts().shown_knob(lpf());
			expect(knob.has_value()).to_be_true(what);
			deluge::gui::shell_host::automation_edits().write_at_knobs(lpf(), knob.value_or(0) > 0 ? -60 : 60);
			// The CC that wrote it reaches the shell's scenes too, for MIDI learn: not the view's own input.
			(void)RootRun::scene().handle(
			    deluge::ui::shell::UiEvent{.kind = deluge::ui::shell::UiEvent::Kind::MidiCc, .channel = 0, .data1 = 21, .data2 = 100},
			    deluge::ui::shell::UiContext{{},
			                         {},
			                         false,
			                         false,
			                         deluge::gui::ui::shellRuntime().nowMs(),
			                         deluge::ui::scenes::deluge_profile()});
			run.settle();
			expect(run.last.oled).to_equal(held_oled, what + ": the screen while held");
			expect(rings()).to_equal(held_rings, what + ": the rings while held");
			run.settle(100);
			expect(run.last.oled).to_equal(held_oled, what + ": the screen a while on");
			run.feed(two ? Steps{}.up(kRangeSecondX, kRangeSecondY).up(kRangeFirstX, kRangeFirstY) : Steps{}.up(4, 2));
			run.settle();
			expect(run.last.oled).not_().to_equal(held_oled, what + ": the written value once let go");
		}
	});

	// A held press's screen belongs to its lane: another lane selected from outside the view while the pad is held (the
	// menu's move) draws that lane's own value, as `main`'s selection draws its screen afresh.
	it("draws another lane's own value when it is selected from outside while a pad is held", _ {
		const auto pan = [] {
			const bind::LaneOwner owner = deluge::gui::shell_host::automation_facts().owner_of(std::nullopt, false);
			const std::optional<project::ParamTarget> target =
			    deluge::modulation::params::kSoundParamShortcuts[kPanX][kPanY];
			return project::PluginParam{.plugin = owner.plugin, .target = target.value_or(project::ParamTarget{})};
		};
		std::string fresh;
		{
			RootRun run{K::SYNTH};
			run.feed(Steps{}.pad(kPanX, kPanY));
			run.settle();
			fresh = run.last.oled;
		}
		RootRun run{K::SYNTH};
		run.feed(editor().down(4, 2));
		run.settle();
		const std::string held = run.last.oled;
		automation_select_param(pan(), true);
		run.settle();
		expect(run.last.oled).not_().to_equal(held, "another lane's screen");
		expect(run.last.oled).to_equal(fresh, "pan's own screen, as its editor opened afresh shows it");
		run.feed(Steps{}.up(4, 2));
	});

	// `main` keeps a MIDI clip's pitch bend at a pad's written value once the pad is let go: the screen and both rings
	// read the expression lane at the knobs' region, which the press moved to its column.
	it("shows a MIDI clip's pitch bend at a pad's written value after the pad is let go, as main does", _ {
		RootRun run{K::MIDI};
		run.feed(Steps{}.pad(kBendX, kBendY));
		const project::ParamAddress lane = selected_lane();
		const auto shown = [&] { return deluge::gui::shell_host::automation_facts().shown_knob(lane).value_or(-999); };
		run.feed(Steps{}.down(4, 5));
		// A render block between the write and the release, as the device plays one every few milliseconds.
		deluge::players::playBlock(*currentSong);
		run.settle();
		const int32_t held = shown();
		const std::string held_oled = run.last.oled;
		// `main`'s press on row 5 sets its value, `nonPatchCablePadPressValues[5]`: 91, the knob's 27.
		expect(held).to_equal(27, "the press's value");
		expect(static_cast<int32_t>(deluge::ui::test::indicator_level(0))).to_equal(91, "the lower indicator while held");
		expect(static_cast<int32_t>(deluge::ui::test::indicator_level(1))).to_equal(91, "the upper indicator while held");
		run.feed(Steps{}.up(4, 5));
		deluge::players::playBlock(*currentSong);
		run.settle();
		expect(shown()).to_equal(held, "the written value at the knobs' region");
		expect(run.last.oled).to_equal(held_oled, "the screen keeps the written value");
		expect(static_cast<int32_t>(deluge::ui::test::indicator_level(0))).to_equal(91, "the lower indicator");
		expect(static_cast<int32_t>(deluge::ui::test::indicator_level(1))).to_equal(91, "the upper indicator");
	});

	// `main`'s first write on a CV clip's lane (`AutoParam::setValueForRegion`, the song stopped) sets the lane's value
	// now, which the screen and the rings read after the release: the expression set the write makes plays it at
	// once.
	it("shows a CV clip's first write at its written value after the pad is let go, a render block between, as main "
	   "does",
	   _ {
		RootRun run{K::CV};
		run.feed(cv_editor());
		run.settle();
		const project::ParamAddress lane = selected_lane();
		const auto shown = [&] { return deluge::gui::shell_host::automation_facts().shown_knob(lane).value_or(-999); };
		run.feed(Steps{}.down(4, 3));
		deluge::players::playBlock(*currentSong);
		run.feed(Steps{}.up(4, 3));
		deluge::players::playBlock(*currentSong);
		run.settle();
		expect(shown()).to_equal(int32_t{55 - 64}, "main's nonPatchCablePadPressValues[3]");
		expect(static_cast<int>(deluge::ui::test::indicator_level(0))).to_equal(55, "the lower indicator");
		expect(static_cast<int>(deluge::ui::test::indicator_level(1))).to_equal(55, "the upper indicator");
	});

	// A redo of that first write makes the set again, which its player takes before the redo's writes, as the write
	// itself did: the value shows straight after the redo, a render block between.
	it("shows a CV clip's first write at its written value again after an undo and a redo, as main does", _ {
		RootRun run{K::CV};
		run.feed(cv_editor());
		run.settle();
		const project::ParamAddress lane = selected_lane();
		const auto shown = [&] { return deluge::gui::shell_host::automation_facts().shown_knob(lane).value_or(-999); };
		run.feed(Steps{}.pad(4, 3));
		deluge::players::playBlock(*currentSong);
		run.settle();
		expect(shown()).to_equal(int32_t{55 - 64}, "the write");
		(void)actionLogger.undo();
		deluge::players::playBlock(*currentSong);
		run.settle();
		expect(shown()).not_().to_equal(int32_t{55 - 64}, "the undo takes it back");
		(void)actionLogger.redo();
		deluge::players::playBlock(*currentSong);
		run.settle();
		expect(shown()).to_equal(int32_t{55 - 64}, "the redo plays it again at once");
	});

	// `main`'s range press points a CV clip's params at the second pad's last node (`updateAutomationModPosition`
	// grabs every lane of them), so after the release the screen and both rings read the range's end. Emulator probe
	// of these steps on main b6d9dafcd: PITCH BEND 43 after the release, both rings at row 6's value.
	it("shows a CV clip's lane at the range's end after the range is let go, as main does", _ {
		RootRun run{K::CV};
		run.feed(cv_editor());
		run.settle();
		const project::ParamAddress lane = selected_lane();
		const auto shown = [&] { return deluge::gui::shell_host::automation_facts().shown_knob(lane).value_or(-999); };
		run.feed(Steps{}.down(2, 1).down(10, 6).up(10, 6).up(2, 1));
		deluge::players::playBlock(*currentSong);
		run.settle();
		expect(shown()).to_equal(int32_t{110 - 64}, "row 6's value, the range's end");
		expect(static_cast<int>(deluge::ui::test::indicator_level(0))).to_equal(110, "the lower indicator");
		expect(static_cast<int>(deluge::ui::test::indicator_level(1))).to_equal(110, "the upper indicator");
	});

	// `main` draws a held press's screen straight (`renderDisplay`), not through `renderOLED`, so the rings stay as the
	// press set them while it is held: a range's two ends (the lower ring the first pad's left edge, the upper the
	// second pad's last node), a single pad's written value even while the song plays. Emulator probes on main
	// b6d9dafcd: a synth's and a CV clip's held range read rows 1 and 6 (18 and 110) through the second pad's
	// release; a synth's held pad on row 1 reads 18 while the song plays.
	it("keeps a held press's rings as the press set them, a range on its two ends, as main does", _ {
		const auto indicator = [](int32_t i) { return static_cast<int32_t>(deluge::ui::test::indicator_level(i)); };
		for (const K kind : {K::SYNTH, K::CV}) {
			RootRun run{kind};
			run.feed(kind == K::CV ? cv_editor() : editor());
			run.settle();
			run.feed(Steps{}.down(2, 1).down(10, 6));
			deluge::players::playBlock(*currentSong);
			run.settle();
			expect(indicator(0)).to_equal(int32_t{18}, "the lower indicator: row 1's value at the first pad");
			expect(indicator(1)).to_equal(int32_t{110}, "the upper indicator: row 6's value at the second pad");
			run.feed(Steps{}.up(10, 6));
			run.settle();
			expect(indicator(0)).to_equal(int32_t{18}, "the lower indicator with the first pad still held");
			expect(indicator(1)).to_equal(int32_t{110}, "the upper indicator with the first pad still held");
			run.feed(Steps{}.up(2, 1));
		}
		RootRun playing{K::SYNTH, true};
		playing.feed(editor());
		playing.settle();
		playing.feed(Steps{}.down(3, 1));
		playing.settle(100);
		expect(indicator(0)).to_equal(int32_t{18}, "the lower indicator: the held pad's row 1, the song playing");
		expect(indicator(1)).to_equal(int32_t{18}, "the upper indicator: the held pad's row 1, the song playing");
		playing.feed(Steps{}.up(3, 1));
	});

	// `main`'s press while the song plays draws its value straight (`setAutomationParameterValue` → `renderDisplay`),
	// and the screen and rings move again only when the playhead next changes the lane (`displayAutomation` from
	// `View::setKnobIndicatorLevels`): the press's value stays up while held and after the release. The emulator probe
	// t20d2/synth-play.txt on main b6d9dafcd shows it.
	it("shows a held pad's value while the song plays, and keeps it after the release, as main does", _ {
		std::string pressed;
		{
			RootRun stopped{K::SYNTH};
			stopped.feed(editor());
			stopped.feed(Steps{}.down(3, 1));
			stopped.settle();
			pressed = stopped.last.oled;
			stopped.feed(Steps{}.up(3, 1));
		}
		RootRun playing{K::SYNTH, true};
		playing.feed(editor());
		playing.settle();
		const std::string before = playing.last.oled;
		playing.feed(Steps{}.down(3, 1));
		playing.settle(100);
		expect(playing.last.oled).not_().to_equal(before, "the press moves the screen");
		expect(playing.last.oled).to_equal(pressed, "row 1's value while held, as the stopped song's press shows it");
		playing.feed(Steps{}.up(3, 1));
		playing.settle(100);
		expect(playing.last.oled).to_equal(pressed, "and after the release");
		expect(static_cast<int>(deluge::ui::test::indicator_level(0))).to_equal(18, "the lower indicator after the release");
		expect(static_cast<int>(deluge::ui::test::indicator_level(1))).to_equal(18, "the upper indicator after the release");
	});

	// `main` steps a MIDI CC lane to each node's value as the playhead reaches it (`MIDIParamCollection` steps its params
	// with `mustUpdateValueAtEveryNode`), so a range ramp sends its end value before the lane steps back: CC 35's 37 →
	// 110 sends 37, 38, … 110, then the lane's 64, each loop (emulator probe rv20c2/midi-cc-play-long.txt on main
	// b6d9dafcd).
	it("sends a MIDI CC range ramp's every value through its end each loop while the song plays, as main does", _ {
		RootRun run{K::MIDI, true};
		run.feed(Steps{}.pad(4, 2));
		run.feed(Steps{}.down(2, 2).down(9, 6).up(9, 6).up(2, 2));
		run.settle();
		midi_out::clear();
		std::vector<int> sent;
		uint8_t status = 0;
		std::vector<uint8_t> data;
		const auto take_cc35 = [&] {
			const std::string hex = midi_out::take();
			for (size_t at = 0; at + 2 <= hex.size(); at += 3) {
				const auto byte = static_cast<uint8_t>(std::strtoul(hex.substr(at, 2).c_str(), nullptr, 16));
				if (byte >= 0xF8) {
					continue; // a real-time byte keeps the running status
				}
				if ((byte & 0x80) != 0) {
					status = byte;
					data.clear();
					continue;
				}
				data.push_back(byte);
				if (data.size() == 2) {
					if (status == 0xB0 && data[0] == 35) {
						sent.push_back(data[1]);
					}
					data.clear();
				}
			}
		};
		// Each millisecond the transport's due ticks, then a render block, as the audio routine runs them, until the
		// ramp has started twice: one whole loop from its start.
		const auto starts = [&] { return std::ranges::count(sent, 37); };
		for (int ms = 0; ms < 10'000 && starts() < 2; ++ms) {
			deluge::ui::test::run_transport_ticks_until(AudioEngine::audioSampleTimer + 44);
			deluge::players::playBlock(*currentSong);
			take_cc35();
		}
		std::string values;
		for (const int v : sent) {
			values += std::to_string(v) + ' ';
		}
		const auto first = std::ranges::find(sent, 37);
		const auto second = std::find(first + (first != sent.end() ? 1 : 0), sent.end(), 37);
		expect(starts()).to_equal(std::ptrdiff_t{2}, "the ramp's starts, sent: " + values);
		const std::vector<int> loop{first, second};
		std::vector<int> main_loop;
		for (int v = 37; v <= 110; ++v) {
			main_loop.push_back(v);
		}
		main_loop.push_back(64);
		expect(loop).to_equal(main_loop, "one loop's CC 35 values, sent: " + values);
	});

	it("refuses a rename that names no MIDI owner or no real CC", _ {
		RootRun run{K::MIDI};
		run.feed(Steps{}.pad(kCc74X, kCc74Y));
		bind::AutomationEdits& edits = deluge::gui::shell_host::automation_edits();
		const bind::LaneOwner midi = deluge::gui::shell_host::automation_facts().owner_of(std::nullopt, false);
		expect(edits.rename_cc(midi, CC_EXTERNAL_MOD_WHEEL, kCcLabel)).to_be_false();
		expect(edits.rename_cc(midi, kNumRealCCNumbers, kCcLabel)).to_be_false();
		expect(edits.rename_cc(bind::LaneOwner{.owner = project::OwnerId::song(), .source = bind::ParamSource::Song},
		                       kRenamedCc, kCcLabel))
		    .to_be_false();
	});
});
// clang-format on

DELUGE_SPEC(automation_edits_spec, automation_edits)
