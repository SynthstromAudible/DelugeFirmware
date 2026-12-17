#pragma once

/// @file
/// @brief The rig #5459's automation view rows run on, as `main`'s `ParamEditor` sets it up: a clip 192 ticks long at
///        12 a column, scrolled to its start, its param editor open on one lane; the lanes they edit, and the lane's
///        values read back as `main`'s rows read them.

#include "definitions_cxx.hpp"
#include "gui/ui/shell_host/automation_facts.h"
#include "gui/ui/shell_host/host_ports.h"
#include "gui/ui/shell_host/shell_host.h"
#include "gui/views/automation_root.h"
#include "instruments/classic/cables.h"
#include "instruments/classic/params.h"
#include "model/action/action_logger.h"
#include "model/clip/clip.h"
#include "model/clip/instrument_clip.h"
#include "model/edits/edit.h"
#include "model/edits/instance_edits.h"
#include "model/edits/reversible_edit.h"
#include "model/model_stack.h"
#include "model/song/song.h"
#include "modulation/params/param_targets.h"
#include "plugin/types/param.h"
#include "project/edit_guard.h"
#include "project/owner_plugin.h"
#include "project/param_address.h"
#include "project/topology/ids.h"
#include "project/topology/topology.h"
#include "support/automation_ledger.h"
#include "support/automation_rig.h"
#include "support/automation_view_check.h"
#include "synth/modulation/patch_source.h"
#include "ui/scenes/automation/automation_scene.h"
#include "ui/scenes/bind/ports/automation_facts.h"
#include "ui/scenes/bind/ports/automation_types.h"
#include "ui/shell/profile.h"
#include "ui/widgets/core/input.h"
#include <array>
#include <cstdint>
#include <cstdlib>
#include <format>
#include <optional>
#include <string>
#include <variant>

#include "support/automation_ledger.h"

namespace deluge::ui::test::upstream_5459 {

namespace am = deluge::ui::test::automation;
namespace av = deluge::ui::test::automation_view;
namespace bind = deluge::ui::scenes::bind;
namespace project = deluge::project;
namespace sa = deluge::ui::scenes::automation;
namespace mp = deluge::modulation::params;
namespace ip = deluge::instruments::classic::param;
using am::RootRun;
using automation_ledger::K;
using automation_ledger::Steps;
using deluge::ui::shell::ButtonId;
using deluge::ui::widgets::core::EncoderRole;

/// @brief The shortcut pads `main`'s rows press: the low- and high-pass filters' frequencies, a MIDI clip's CC 74.
/// @{
inline constexpr uint8_t kLpfX = 8;
inline constexpr uint8_t kLpfY = 7;
inline constexpr uint8_t kHpfX = 9;
inline constexpr uint8_t kHpfY = 7;
inline constexpr uint8_t kCc74X = 11;
inline constexpr uint8_t kCc74Y = 4;
/// @}

/// @brief A press held past the edit hold, so the gold knobs turn the pad's step (`main`'s `holdOn`).
inline constexpr uint16_t kHoldMs = 600;

/// @brief The clip view's navigation as `main`'s rows set it: 12 ticks a column from the start, the current clip
///        @p length ticks long.
inline void main_clip(int32_t length = 192) {
	currentSong->persistentView.xZoom[NAVIGATION_CLIP] = 12;
	currentSong->persistentView.xScroll[NAVIGATION_CLIP] = 0;
	Clip* const clip = getCurrentClip();
	// An instrument clip's notes past the new end go with it, as a length edit trims them.
	if (const int32_t old = clip->loopLength(); clip->type == ClipType::INSTRUMENT && old > length) {
		alignas(ModelStackWithTimelineCounter) std::array<char, MODEL_STACK_MAX_SIZE> memory{};
		project::EditGuard guard{project::ModelEdit::NODES};
		static_cast<InstrumentClip*>(clip)->clearArea(currentSong->setupModelStackWithCurrentClip(memory.data()),
		                                              length, old);
	}
	clip->setLoopLength(length);
}

/// @brief The arrangement's navigation as `main`'s rows set it: @p zoom ticks a column from the start.
inline void main_arrangement(int32_t zoom = 12) {
	currentSong->persistentView.xZoom[NAVIGATION_ARRANGEMENT] = zoom;
	currentSong->persistentView.xScroll[NAVIGATION_ARRANGEMENT] = 0;
}

/// @brief The arrangement 192 ticks long, as `main`'s arrangement editor sets it: the rig's one instance resized. A
///        `RootRun` prepare: the rig arranges the clip before it runs.
inline void arrangement_of_192() {
	Output* const output = getCurrentClip()->output;
	const project::TrackId track{output->id().value_or(0)};
	const project::Track* const arranged = currentSong->project.topology.track(track);
	if (arranged == nullptr || arranged->instances.empty()) {
		return;
	}
	edits::Context ctx{*currentSong, currentSong->project};
	edits::ResizeInstance resize{track, arranged->instances[0].id, 192};
	(void)edits::apply(ctx, resize, nullptr);
	actionLogger.deleteAllLogs();
}

/// @brief The owner the editor's lanes belong to now.
inline bind::LaneOwner owner(bool arrangement = false) {
	return gui::shell_host::automation_facts().owner_of(std::nullopt, arrangement);
}

/// @brief @p target on the current owner, chosen from outside the view as the menu chooses it.
inline void choose(project::ParamTarget target) {
	automation_select_param(project::PluginParam{.plugin = owner().plugin, .target = target}, true);
}

/// @brief The cable from the first global LFO to a sound's pan (`main`'s `lfoToPan`).
inline project::ParamTarget lfo_to_pan() {
	return project::engine_target(instruments::classic::cable_depth_id(PatchSource::LfoGlobal1, ip::kPan)->value);
}

/// @brief The param the current owner's editor shows: its selection.
inline std::optional<project::ParamTarget> selected() {
	return gui::shell_host::automation_facts().selected(owner());
}

/// @brief @p target as text, or "none", for a spec to compare.
inline std::string text_of(std::optional<project::ParamTarget> target) {
	return target ? std::format("{}/{}", static_cast<int>(target->space), target->id.value) : std::string{"none"};
}

/// @brief @p target's lane on the current owner.
inline project::ParamAddress lane_of(project::ParamTarget target) {
	const bind::LaneOwner o = owner();
	return project::ParamAddress::of(o.owner, target, o.clip_id);
}

/// @brief The editor's lane read back (`main`'s `ParamEditor::at`, `steps` and `automated`).
struct Shown {
	[[nodiscard]] static av::ShownLane lane() { return av::shown_lane().value_or(av::ShownLane{}); }
	[[nodiscard]] static int32_t at(int32_t pos) { return lane().at(pos); }
	[[nodiscard]] static std::array<int32_t, 16> steps(int32_t first_column = 0) {
		return av::steps(lane(), first_column);
	}
	[[nodiscard]] static bool automated() { return lane().facts.automated; }
};

/// @brief The scene's pad selection.
inline sa::PadSelection selection() {
	const auto* editor = std::get_if<sa::ParamEditor>(&RootRun::scene().editor());
	return editor != nullptr ? editor->selection : sa::PadSelection{};
}
inline bool on_overview() {
	return std::holds_alternative<sa::Overview>(RootRun::scene().editor());
}
inline bool in_param_editor() {
	return std::holds_alternative<sa::ParamEditor>(RootRun::scene().editor());
}

/// @brief SHIFT and the interpolation pad, and SHIFT and the pad-selection pad.
/// @{
inline Steps interpolation_toggle() {
	return Steps{}.shift_pad(sa::kInterpolationX, sa::kInterpolationY);
}
inline Steps pad_selection_toggle() {
	return Steps{}.shift_pad(sa::kPadSelectionX, sa::kPadSelectionY);
}
/// @}

/// @brief A gold knob turned @p detents a detent at a time: the lower knob is `main`'s knob 0, the upper its knob 1.
inline Steps turns(EncoderRole knob, int32_t detents) {
	Steps out;
	for (int32_t i = 0; i < std::abs(detents); ++i) {
		out.turn(knob, detents < 0 ? -1 : 1);
	}
	return out;
}

/// @brief The vertical encoder held and the horizontal turned: the shown lane shifted @p steps columns.
inline Steps shift_lane(int8_t steps) {
	return Steps{}.hold(ButtonId::YEnc).turn(EncoderRole::Horizontal, steps).release(ButtonId::YEnc);
}

} // namespace deluge::ui::test::upstream_5459
