/// @file
/// @brief A lane's region write joins its neighbours as the interpolation it is given says, whatever view is the root.
///
/// The writes are `edits::SetParamValue` region writes on a synth clip's low-pass filter lane, read back from the
/// project's lane: the node starting the region carries the ramp in, the node ending it the ramp out. Beside them,
/// what the automation view leaves with its interpolation toggle on: a learned knob's region write steps, and the
/// param editor's own range ramps.

#include "definitions_cxx.hpp"
#include "project/param_address.h"
#include "support/automation_rig.h"
#include "support/root_view_is.h"
#include "support/scene_steps.h"

#include "model/edits/edit.h"
#include "model/edits/param_address_for.h"
#include "model/edits/set_param_value.h"
#include "model/model_stack.h"
#include "model/song/song.h"
#include "modulation/params/param_targets.h"
#include "ports/automation_facts.h"
#include "ports/automation_view.h"
#include "project/interpolation.h"
#include "project/param_node.h"
#include "ui/scenes/automation/value_scale.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <format>
#include <optional>
#include <string>
#include <type_traits>
#include <vector>

#include "ui/scenes/bind/ports/automation_types.h"
#include "ui/scenes/root_kinds.h"

#include "definitions_cxx.hpp"
#include "project/param_address.h"
#include "project/while_recording.h"
#include "ui/scenes/bind/ports/automation_facts.h"
#include "ui/scenes/bind/ports/automation_types.h"

#include "cppspec.hpp"
#include "support/spec_main.h"
import deluge.ui.shell.profile;

namespace script = deluge::ui::test::scene_steps;
namespace am = deluge::ui::test::automation;
namespace project = deluge::project;
namespace bind = deluge::ui::scenes::bind;
using deluge::edits::SetParamValue;
using deluge::project::Interpolation;
using deluge::ui::shell::ButtonId;

namespace {

/// The low-pass filter's shortcut on a sound's overview.
constexpr uint8_t kLpfX = 8;
constexpr uint8_t kLpfY = 7;
/// The region every direct write covers, in ticks: inside the clip, clear of its loop point.
constexpr int32_t kRegionPos = 24;
constexpr int32_t kRegionLength = 24;
constexpr int32_t kRegionValue = 1 << 28;

/// @brief The automation view on the synth clip, driven by steps.
struct Run {
	am::Rig rig{am::SongKind::SYNTH};
	am::AppSide side{rig};
	uint32_t at_ms = script::kFirstFrameMs;

	Run() { side.enter(); }
	void feed(script::Step step) {
		at_ms += 1;
		side.feed(step, at_ms);
		(void)side.frame(at_ms);
	}
	void tap(uint8_t x, uint8_t y) {
		feed(script::Step::pad(x, y, true));
		feed(script::Step::pad(x, y, false));
	}
	void tap(ButtonId b) {
		feed(script::Step::press(b, true));
		feed(script::Step::press(b, false));
	}
};

/// @brief The low-pass filter's lane on the current clip's instrument.
std::optional<project::ParamAddress> lpf_address() {
	const std::optional<project::ParamTarget> target = deluge::modulation::params::kSoundParamShortcuts[kLpfX][kLpfY];
	if (!target) {
		return std::nullopt;
	}
	const bind::LaneOwner owner = deluge::ports::automation_facts().owner_of(std::nullopt, false);
	return project::ParamAddress::of(owner.owner, *target, owner.clip_id);
}

using am::nodes_of;

/// @brief The lane's nodes as `pos/value`, `~` marking a ramped one.
std::string text_of(const std::vector<project::ParamNode>& nodes) {
	std::string out;
	for (const project::ParamNode& node : nodes) {
		out += std::format(" {}/{}{}", node.pos, node.value, node.interpolated ? "~" : "");
	}
	return out;
}

/// @brief The node at @p pos, if the lane holds one.
std::optional<project::ParamNode> node_at(const std::vector<project::ParamNode>& nodes, int32_t pos) {
	const auto found = std::ranges::find_if(nodes, [&](const project::ParamNode& n) { return n.pos == pos; });
	return found == nodes.end() ? std::nullopt : std::optional{*found};
}

/// @brief How the region's two edge nodes join: the start node's ramp and the end node's.
std::optional<Interpolation> edges_of(const std::vector<project::ParamNode>& nodes) {
	const std::optional<project::ParamNode> in = node_at(nodes, kRegionPos);
	const std::optional<project::ParamNode> out = node_at(nodes, kRegionPos + kRegionLength);
	if (!in || !out) {
		return std::nullopt;
	}
	return Interpolation{.ramp_in = in->interpolated, .ramp_out = out->interpolated};
}

/// @brief The region write, as a lane edit with @p interpolation, or with the default when it is absent.
void write_region(const project::ParamAddress& address, SetParamValue::Resolve resolve,
                  std::optional<Interpolation> interpolation) {
	deluge::edits::Context ctx{*currentSong, currentSong->project};
	SetParamValue edit = interpolation
	                         ? SetParamValue{address,
	                                         kRegionValue,
	                                         deluge::project::WhileRecording::Record,
	                                         kRegionPos,
	                                         kRegionLength,
	                                         resolve,
	                                         true,
	                                         SetParamValue::Write::USER,
	                                         *interpolation}
	                         : SetParamValue{address,    kRegionValue,  deluge::project::WhileRecording::Record,
	                                         kRegionPos, kRegionLength, resolve};
	(void)deluge::edits::apply(ctx, edit);
}

/// @brief The roots a direct write is made under.
enum class Root : uint8_t { AUTOMATION_VIEW, INSTRUMENT_CLIP_VIEW };

/// @brief A fresh synth clip in the automation view, moved to @p root, and the low-pass filter's lane.
std::optional<project::ParamAddress> open_under(Run& run, Root root) {
	const std::optional<project::ParamAddress> lpf = lpf_address();
	if (root == Root::INSTRUMENT_CLIP_VIEW) {
		run.tap(ButtonId::Clip);
	}
	return lpf;
}

static_assert(std::is_same_v<deluge::ui::scenes::automation::Interpolation, Interpolation>,
              "the scene names the model's interpolation");

constexpr Interpolation kWrites[] = {
    Interpolation::from_toggle(true),
    Interpolation::step(),
    Interpolation{.ramp_in = true, .ramp_out = false},
    Interpolation{.ramp_in = false, .ramp_out = true},
};

} // namespace

// clang-format off
describe region_interpolation("A lane's region write and the interpolation it is given", $ {
	it("joins the region as its interpolation says, under the automation view and under the clip view", _ {
		for (const Root root : {Root::AUTOMATION_VIEW, Root::INSTRUMENT_CLIP_VIEW}) {
			for (const Interpolation want : kWrites) {
				Run run;
				const std::optional<project::ParamAddress> lpf = open_under(run, root);
				expect(lpf.has_value()).to_be_true("the low-pass filter's lane");
				if (!lpf) {
					return;
				}
				const bool automation_root = deluge::ui::scenes::spec::app_root_is(deluge::ui::scenes::root_kind::kAutomation);
				expect(automation_root).to_equal(root == Root::AUTOMATION_VIEW);
				expect(am::AppSide::scene().interpolation()).to_be_true("the toggle is on");
				write_region(*lpf, SetParamValue::Resolve::EXACT, want);
				const std::vector<project::ParamNode> nodes = nodes_of(*lpf);
				const std::string label = std::format("root {} ramp_in {} ramp_out {}:{}",
				                                      automation_root ? "automation" : "clip", want.ramp_in,
				                                      want.ramp_out, text_of(nodes));
				const std::optional<Interpolation> got = edges_of(nodes);
				expect(got.has_value()).to_be_true(label);
				if (got) {
					expect(got->ramp_in).to_equal(want.ramp_in, label);
					expect(got->ramp_out).to_equal(want.ramp_out, label);
				}
			}
		}
	});

	it("steps a lane edit given no interpolation, under the automation view with its toggle on", _ {
		for (const SetParamValue::Resolve resolve : {SetParamValue::Resolve::EXACT, SetParamValue::Resolve::LEARNED}) {
			Run run;
			const std::optional<project::ParamAddress> lpf = open_under(run, Root::AUTOMATION_VIEW);
			expect(lpf.has_value()).to_be_true("the low-pass filter's lane");
			if (!lpf) {
				return;
			}
			expect(am::AppSide::scene().interpolation()).to_be_true("the toggle is on");
			write_region(*lpf, resolve, std::nullopt);
			const std::vector<project::ParamNode> nodes = nodes_of(*lpf);
			const std::string label = std::format("resolve {}:{}", static_cast<int>(resolve), text_of(nodes));
			const std::optional<Interpolation> got = edges_of(nodes);
			expect(got.has_value()).to_be_true(label);
			if (got) {
				expect(*got).to_equal(Interpolation::step(), label);
			}
		}
	});

	it("ramps the param editor's own range with its toggle on, and steps it with the toggle off", _ {
		for (const bool toggle : {true, false}) {
			Run run;
			run.tap(kLpfX, kLpfY);
			if (!toggle) {
				run.feed(script::Step::press(ButtonId::Shift, true));
				run.tap(0, 6);
				run.feed(script::Step::press(ButtonId::Shift, false));
			}
			expect(am::AppSide::scene().interpolation()).to_equal(toggle);
			const std::optional<project::ParamAddress> lpf = lpf_address();
			expect(lpf.has_value()).to_be_true("the low-pass filter's lane");
			if (!lpf) {
				return;
			}
			run.feed(script::Step::pad(2, 1, true));
			run.feed(script::Step::pad(10, 6, true));
			run.feed(script::Step::pad(10, 6, false));
			run.feed(script::Step::pad(2, 1, false));
			const std::vector<project::ParamNode> nodes = nodes_of(*lpf);
			const std::string label = std::format("toggle {}:{}", toggle, text_of(nodes));
			expect(nodes.size()).to_be_greater_than(size_t{2}, label);
			expect(std::ranges::any_of(nodes, [](const project::ParamNode& n) { return n.interpolated; }))
			    .to_equal(toggle, label);
		}
	});

	it("keeps a ramp's joins around a pad pressed inside it, and steps the pad's own square", _ {
		Run run;
		run.tap(kLpfX, kLpfY);
		expect(am::AppSide::scene().interpolation()).to_be_true("the toggle is on");
		const std::optional<project::ParamAddress> lpf = lpf_address();
		expect(lpf.has_value()).to_be_true("the low-pass filter's lane");
		if (!lpf) {
			return;
		}
		run.feed(script::Step::pad(2, 1, true));
		run.feed(script::Step::pad(10, 6, true));
		run.feed(script::Step::pad(10, 6, false));
		run.feed(script::Step::pad(2, 1, false));
		const std::vector<project::ParamNode> ranged = nodes_of(*lpf);
		const auto zoom = static_cast<int32_t>(currentSong->persistentView.xZoom[NAVIGATION_CLIP]);
		constexpr int32_t kPressX = 6;
		constexpr int32_t kNodeWidth = 3;
		const int32_t square = kPressX * zoom;
		// The ramp the range left over the pressed column: the last node before the square ramps into what follows.
		std::optional<project::ParamNode> join_before;
		for (const project::ParamNode& node : ranged) {
			if (node.pos < square) {
				join_before = node;
			}
		}
		expect(join_before.has_value()).to_be_true("a node before the square:" + text_of(ranged));
		if (!join_before) {
			return;
		}
		expect(join_before->interpolated).to_be_true("the range ramps before the square:" + text_of(ranged));
		run.tap(static_cast<uint8_t>(kPressX), 3);
		const std::vector<project::ParamNode> pressed = nodes_of(*lpf);
		const std::string label = std::format("ranged:{} pressed:{}", text_of(ranged), text_of(pressed));
		// The pin before the square keeps the lane's join there.
		const std::optional<project::ParamNode> pin = node_at(pressed, square - kNodeWidth);
		expect(pin.has_value()).to_be_true(label);
		if (pin) {
			expect(pin->interpolated).to_equal(join_before->interpolated, label);
		}
		// The square's own nodes step: none from its start to its end ramps.
		size_t in_square = 0;
		for (const project::ParamNode& node : pressed) {
			if (node.pos >= square && node.pos <= square + zoom) {
				++in_square;
				expect(node.interpolated).to_be_false(std::format("node at {}: {}", node.pos, label));
			}
		}
		expect(in_square).to_be_greater_than(size_t{0}, label);
		// Past the square, the lane keeps the ramp it had beyond the pressed column.
		for (const project::ParamNode& node : pressed) {
			if (node.pos > square + zoom && node.pos <= (kPressX + 2) * zoom) {
				if (const std::optional<project::ParamNode> had = node_at(ranged, node.pos)) {
					expect(node.interpolated).to_equal(had->interpolated, std::format("node at {}: {}", node.pos, label));
				}
			}
		}
	});
});
// clang-format on

DELUGE_SPEC(region_interpolation_spec, region_interpolation)
