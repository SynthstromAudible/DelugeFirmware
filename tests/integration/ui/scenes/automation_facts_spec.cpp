/// @file
/// @brief The host's `bind::AutomationFacts` and `bind::AutomationSelection` against what the automation view reads,
///        selects and draws, on the automation rig's song in each context.
///
/// The view's own presses, turns and pads are the reference (the overview's pads as it draws them, the params its pads
/// and select encoder select), or, where a fact is `main`'s, it is stated literally with the function of `main`'s it
/// comes from.

#include "gui/views/automation_root.h"
#include "support/automation_fakes.h"
#include "support/automation_rig.h"

#include "gui/ui/shell_automation_glue.h"
#include "gui/ui/shell_host/host_ports.h"
#include "gui/ui/shell_host/shell_host.h"
#include "gui/views/view.h"
#include "model/clip/clip.h"
#include "model/edits/edit.h"
#include "model/edits/param_address_for.h"
#include "model/edits/set_param_value.h"
#include "model/instrument/kit.h"
#include "model/instrument/midi_instrument.h"
#include "model/model_stack.h"
#include "model/project_bridge/param_ids.h"
#include "model/song/song.h"
#include "modulation/params/param.h"
#include "modulation/params/param_collection.h"
#include "modulation/params/param_targets.h"
#include "project/owner_plugin.h"
#include "ui/scenes/bind/param_facts.h"

#include "cppspec.hpp"

#include <etl/string.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <format>
#include <optional>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

#include "support/spec_main.h"

namespace am = deluge::ui::test::automation;
namespace diff = deluge::ui::test::differential;
namespace bind = deluge::ui::scenes::bind;
namespace project = deluge::project;
namespace params = deluge::modulation::params;
using deluge::ui::shell::ButtonId;
using deluge::ui::widgets::core::EncoderRole;

namespace {

using K = am::SongKind;

/// @brief The low-pass filter's frequency: a sound's and a global effectable's shortcut, CC 119 on a MIDI clip.
constexpr uint8_t kLpfX = 8;
constexpr uint8_t kLpfY = 7;
/// @brief Pan, a bipolar param.
constexpr uint8_t kPanX = 6;
constexpr uint8_t kPanY = 3;
/// @brief The shortcut cable from the first global LFO onto pitch, a sound's.
constexpr uint8_t kCableX = 6;
constexpr uint8_t kCableY = 2;

/// @brief The colour the overview lights an automated param's pad.
constexpr diff::Frame::Rgb kAutomatedPad{.r = 130, .g = 120, .b = 130};

/// @brief A live run into the automation view, opened on the overview in its context.
struct ViewRun {
	am::Rig rig;
	am::ShimSide side{rig};
	uint32_t at_ms = diff::kFirstFrameMs;
	diff::Frame last;

	explicit ViewRun(K kind) : rig(kind) {
		side.enter();
		last = side.frame(at_ms);
	}
	void step(const diff::Step& step) {
		at_ms += 1;
		side.feed(step, at_ms);
		at_ms += step.wait_ms;
		last = side.frame(at_ms);
	}
	void pad(uint8_t x, uint8_t y) {
		step(diff::Step::pad(x, y, true));
		step(diff::Step::pad(x, y, false));
	}
	void select(int8_t detents) { step(diff::Step::turn(EncoderRole::Select, detents)); }
	/// @brief The frame again, after a change made outside a gesture.
	void refresh() { last = side.frame(at_ms); }
	/// @brief SHIFT + CLIP: back to the overview.
	void to_overview() {
		step(diff::Step::press(ButtonId::Shift, true));
		step(diff::Step::press(ButtonId::Clip, true));
		step(diff::Step::press(ButtonId::Clip, false));
		step(diff::Step::press(ButtonId::Shift, false));
	}
	/// @brief Into the editor on the context's first param (the low-pass filter's pad, or a CV clip's first
	///        expression param by the select encoder), a pad written, back to the overview.
	void automate_first_param() {
		if (rig.kind == K::CV) {
			select(1);
		}
		else {
			pad(kLpfX, kLpfY);
		}
		pad(4, 3);
		pad(9, 6);
	}
};

const bind::AutomationFacts& facts() {
	return deluge::gui::shell_host::automation_facts();
}

/// @brief The owner the view edits in the run's context, as the port names it.
bind::LaneOwner owner_in(K kind) {
	return facts().owner_of(std::nullopt, kind == K::ARRANGEMENT);
}

/// @brief The view's selected param on the context's clip, or the song's in the arrangement.
std::optional<project::PluginParam> view_selected() {
	return automation_on_arranger_view() ? currentSong->selectedParam : getCurrentClip()->selectedParam;
}

/// @brief The view's navigation window, in the song's triplets view.
bind::LaneWindow view_window() {
	const int32_t nav = automation_on_arranger_view() ? NAVIGATION_ARRANGEMENT : NAVIGATION_CLIP;
	return {.x_scroll = currentSong->persistentView.xScroll[nav],
	        .x_zoom = static_cast<uint32_t>(currentSong->persistentView.xZoom[nav]),
	        .triplets_on = currentSong->persistentView.tripletsOn,
	        .triplets_level = currentSong->persistentView.tripletsLevel};
}

/// @brief A lane as text: shape, automated, MIDI range, effective length, then each column's display or `-`.
std::string text(const std::optional<bind::LaneFacts>& lane) {
	if (!lane) {
		return "none";
	}
	std::string out = std::format("shape={} automated={} midi={} length={} |", std::to_underlying(lane->shape),
	                              lane->automated ? 1 : 0, lane->midi_range ? 1 : 0, lane->effective_length);
	for (const std::optional<bind::LaneColumn>& column : lane->columns) {
		out += column ? std::format(" {}", column->display) : std::string{" -"};
	}
	return out;
}

/// @brief The mark the overview's drawing gives pad (@p x, @p y): white for an automated param, black for none,
///        grey (or a MIDI CC's gradient) for an unautomated one.
bind::ShortcutMark drawn_mark(const diff::Frame& frame, uint8_t x, uint8_t y) {
	const diff::Frame::Rgb pixel = frame.pads[y][x];
	if (pixel == kAutomatedPad) {
		return bind::ShortcutMark::Automated;
	}
	return pixel == diff::Frame::Rgb{} ? bind::ShortcutMark::Absent : bind::ShortcutMark::Present;
}

/// @brief An owner as text: its kind and id.
std::string text(const project::OwnerId& owner) {
	return std::format("{}:{}:{}", std::to_underlying(owner.kind), owner.id, owner.row);
}

/// @brief An address as text: its owner, space, id and clip.
std::string text(const project::ParamAddress& address) {
	return std::format("{} {}:{} clip {}", text(address.owner), std::to_underlying(address.space), address.id.value,
	                   address.clip_id ? std::format("{}", *address.clip_id) : std::string{"-"});
}

/// @brief A value text as text: its left part, then ` | ` and its right part for a range.
std::string text(const bind::ValueText& value) {
	return value.right ? value.left + " | " + *value.right : value.left;
}

/// @brief A target as text.
std::string text(const std::optional<project::ParamTarget>& target) {
	return target ? std::format("{}:{}", std::to_underlying(target->space), target->id.value) : std::string{"-"};
}

/// @brief A shortcut pad as text.
std::string text(const std::optional<bind::ShortcutPad>& pad) {
	return pad ? std::format("({},{})", pad->x, pad->y) : std::string{"-"};
}

/// @brief The view's remembered shortcut of its selection, as `getLastSelectedParamShortcut` leaves it.
std::optional<bind::ShortcutPad> view_shortcut() {
	const int32_t x = automation_on_arranger_view() ? currentSong->lastSelectedParamShortcutX
	                                                : getCurrentClip()->lastSelectedParamShortcutX;
	const int32_t y = automation_on_arranger_view() ? currentSong->lastSelectedParamShortcutY
	                                                : getCurrentClip()->lastSelectedParamShortcutY;
	if (x == kNoSelection || y == kNoSelection) {
		return std::nullopt;
	}
	return bind::ShortcutPad{.x = static_cast<uint8_t>(x), .y = static_cast<uint8_t>(y)};
}

/// @brief The contexts with an overview of params.
constexpr std::array kContexts{K::SYNTH, K::KIT, K::KIT_AFFECT_ENTIRE, K::MIDI, K::CV, K::AUDIO, K::ARRANGEMENT};

std::string_view name_of(K kind) {
	switch (kind) {
	case K::SYNTH:
		return "synth";
	case K::KIT:
		return "kit_row";
	case K::KIT_AFFECT_ENTIRE:
		return "kit_entire";
	case K::MIDI:
		return "midi";
	case K::CV:
		return "cv";
	case K::AUDIO:
		return "audio";
	case K::ARRANGEMENT:
		return "arrangement";
	case K::KIT_NO_ROW:
		return "kit_no_row";
	}
	return "";
}

} // namespace

// clang-format off
describe automation_facts("scenes/automation the host's AutomationFacts against what the automation view reads", ${
	it("names each context's owner, whose lane holds the first param's writes", _ {
		for (const K kind : kContexts) {
			ViewRun run{kind};
			run.automate_first_param();
			const std::optional<project::PluginParam> selected = view_selected();
			expect(selected.has_value()).to_be_true(std::string{name_of(kind)});
			if (!selected) {
				continue;
			}
			const bind::LaneOwner owner = owner_in(kind);
			const project::ParamAddress ours = project::ParamAddress::of(owner.owner, selected->target, owner.clip_id);
			const std::optional<bind::LaneFacts> lane = facts().lane(ours, view_window());
			expect(lane.has_value()).to_be_true(std::string{name_of(kind)});
			if (lane.has_value()) {
				expect(lane->automated).to_be_true(std::string{name_of(kind)});
			}
			if (kind != K::MIDI && kind != K::CV) { // a MIDI or CV clip's params are in no plugin's table
				expect(std::to_underlying(owner.plugin))
				    .to_equal(std::to_underlying(selected->plugin),
				              std::string{name_of(kind)} + ": the selection's table is the owner's");
			}
		}
	});

	it("reads a MIDI clip's pitch bend, a CC past the real ones, as its expression lane, bipolar", _ {
		ViewRun run{K::MIDI};
		run.pad(14, 7);
		run.pad(4, 3);
		const std::optional<project::PluginParam> selected = view_selected();
		expect(text(selected ? std::optional{selected->target} : std::nullopt))
		    .to_equal(text(std::optional{project::midi_cc_param(CC_NUMBER_PITCH_BEND).target}));
		if (!selected) {
			return;
		}
		const bind::LaneOwner owner = owner_in(K::MIDI);
		const project::ParamAddress address = project::ParamAddress::of(owner.owner, selected->target);
		const std::optional<bind::LaneFacts> lane = facts().lane(address, view_window());
		if (lane) {
			expect(std::to_underlying(lane->shape))
			    .to_equal(std::to_underlying(bind::LaneShape::Bipolar), "pitch bend swings both ways");
		}
		run.to_overview();
		expect(std::to_underlying(facts().overview(owner)[14][7]))
		    .to_equal(std::to_underlying(bind::ShortcutMark::Automated));
	});

	it("answers pan bipolar and a cable not yet held as an unautomated depth of zero", _ {
		ViewRun run{K::SYNTH};
		const bind::LaneOwner owner = owner_in(K::SYNTH);
		for (const auto& [x, y, shape] : {std::tuple{kPanX, kPanY, bind::LaneShape::Bipolar},
		                                  std::tuple{kCableX, kCableY, bind::LaneShape::CableDepth},
		                                  std::tuple{kLpfX, kLpfY, bind::LaneShape::Unipolar}}) {
			const project::PluginParam param{.plugin = project::OwnerPlugin::INSTRUMENT,
			                                 .target = *params::kSoundParamShortcuts[x][y]};
			const project::ParamAddress address = project::ParamAddress::of(owner.owner, param.target, owner.clip_id);
			const std::optional<bind::LaneFacts> lane = facts().lane(address, view_window());
			expect(lane.has_value()).to_be_true(std::format("({},{})", x, y));
			if (!lane) {
				continue;
			}
			expect(std::to_underlying(lane->shape)).to_equal(std::to_underlying(shape), std::format("({},{})", x, y));
			expect(lane->automated).to_be_false(std::format("({},{})", x, y));
			if (shape == bind::LaneShape::CableDepth) {
				// A cable the sound does not hold yet reads as a lane at zero depth: the foot of the depth's display.
				for (size_t column = 0; column < lane->columns.size(); ++column) {
					if (lane->columns[column]) {
						expect(lane->columns[column]->display).to_equal(0, std::format("the cable's column {}", column));
					}
				}
			}
		}
	});

	it("marks the overview's pads as the view draws them, in every context", _ {
		for (const K kind : kContexts) {
			ViewRun run{kind};
			run.automate_first_param();
			run.to_overview();
			expect(run.last.model).to_contain(std::string{" mode=o "}, std::string{name_of(kind)});
			const bind::ShortcutMarks marks = facts().overview(owner_in(kind));
			int automated = 0;
			int present = 0;
			int absent = 0;
			for (uint8_t x = 0; x < kDisplayWidth; ++x) {
				for (uint8_t y = 0; y < kDisplayHeight; ++y) {
					expect(std::to_underlying(marks[x][y]))
					    .to_equal(std::to_underlying(drawn_mark(run.last, x, y)),
					              std::format("{} pad ({},{})", name_of(kind), x, y));
					automated += marks[x][y] == bind::ShortcutMark::Automated ? 1 : 0;
					present += marks[x][y] == bind::ShortcutMark::Present ? 1 : 0;
					absent += marks[x][y] == bind::ShortcutMark::Absent ? 1 : 0;
				}
			}
			expect(automated).to_equal(1, std::string{name_of(kind)});
			expect(present).to_be_greater_than(0, std::string{name_of(kind)});
			expect(absent).to_be_greater_than(0, std::string{name_of(kind)});
		}
	});

	it("selects on each pad the param the view's press selects", _ {
		// A CV clip's expression pads are main's (`AutomationView::handleParameterSelection`'s expression arm): checked
		// literally below.
		for (const K kind : {K::SYNTH, K::KIT, K::KIT_AFFECT_ENTIRE, K::MIDI, K::AUDIO, K::ARRANGEMENT}) {
			ViewRun run{kind};
			const bind::LaneOwner owner = owner_in(kind);
			for (uint8_t x = 0; x < kDisplayWidth; ++x) {
				for (uint8_t y = 0; y < kDisplayHeight; ++y) {
					if (kind != K::ARRANGEMENT && kind != K::AUDIO
					    && deluge::gui::shell_host::velocity_shortcut_at(x, y)) {
						continue; // the note editor's entry, not a param
					}
					run.pad(x, y);
					const std::optional<project::PluginParam> selected = view_selected();
					const std::optional<project::ParamTarget> pressed =
					    selected ? std::optional{selected->target} : std::nullopt;
					expect(text(facts().param_at(owner, x, y)))
					    .to_equal(text(pressed), std::format("{} pad ({},{})", name_of(kind), x, y));
					// Back to the overview with nothing selected, as the view's own way back leaves it.
					deluge::gui::shell_host::automation_selection().clear_param(owner);
					run.refresh();
				}
			}
		}
		ViewRun cv{K::CV};
		const bind::LaneOwner owner = owner_in(K::CV);
		for (uint8_t x = 0; x < kDisplayWidth; ++x) {
			for (uint8_t y = 0; y < kDisplayHeight; ++y) {
				expect(text(facts().param_at(owner, x, y)))
				    .to_equal(text(params::expressionShortcut(x, y)), std::format("cv pad ({},{})", x, y));
			}
		}
	});

	it("walks each context's params in the order the view's select encoder visits them", _ {
		for (const K kind : kContexts) {
			ViewRun run{kind};
			const bind::LaneOwner owner = owner_in(kind);
			const std::vector<project::ParamTarget> walk = facts().walk(owner);
			expect(walk.empty()).to_be_false(std::string{name_of(kind)});
			if (walk.empty()) {
				continue;
			}
			// Once round and one step past the start.
			for (size_t i = 0; i <= walk.size(); ++i) {
				run.select(1);
				const std::optional<project::PluginParam> selected = view_selected();
				const std::optional<project::ParamTarget> visited =
				    selected ? std::optional{selected->target} : std::nullopt;
				expect(text(std::optional{walk[i % walk.size()]}))
				    .to_equal(text(visited), std::format("{} step {}", name_of(kind), i));
				if (visited) {
					expect(text(facts().shortcut_of(owner, *visited)))
					    .to_equal(text(view_shortcut()), std::format("{} step {} shortcut", name_of(kind), i));
				}
			}
			// From the overview a left turn enters at the walk's end.
			run.to_overview();
			run.select(-1);
			const std::optional<project::PluginParam> last = view_selected();
			expect(text(std::optional{walk.back()}))
			    .to_equal(text(last ? std::optional{last->target} : std::nullopt), std::string{name_of(kind)} + " left");
		}
	});

	it("walks a synth's cables after its params, each named by its path", _ {
		ViewRun run{K::SYNTH};
		const bind::LaneOwner owner = owner_in(K::SYNTH);
		const std::vector<project::ParamTarget> walk = facts().walk(owner);
		size_t cables = 0;
		for (const project::ParamTarget& target : walk) {
			cables += deluge::ui::scenes::bind::is_cable({.plugin = owner.plugin, .target = target}) ? 1 : 0;
		}
		expect(cables).to_be_greater_than(0U, "the synth's preset holds cables");
		run.select(-1); // the last cable
		const std::optional<project::PluginParam> cable = view_selected();
		expect(cable.has_value()).to_be_true();
		if (!cable) {
			return;
		}
		const project::ParamAddress address = project::ParamAddress::of(owner.owner, cable->target, owner.clip_id);
		expect(facts().label(address).name).to_contain(std::string{" -> "});
	});

	it("names a MIDI clip's CCs and shows its values as their display positions", _ {
		ViewRun run{K::MIDI};
		const bind::LaneOwner owner = owner_in(K::MIDI);
		auto* const midi = static_cast<MIDIInstrument*>(getCurrentClip()->output);
		midi->setNameForCC(7, "Cutoff");
		for (const uint8_t cc : {uint8_t{7}, uint8_t{20}, uint8_t{CC_NUMBER_PITCH_BEND}, uint8_t{CC_NUMBER_AFTERTOUCH},
		                         uint8_t{CC_NUMBER_Y_AXIS}}) {
			etl::string<30> name;
			(void)midi->appendCCName(name, cc);
			expect(facts().cc_name(owner, cc)).to_equal(std::string{name.c_str()}, std::format("CC {}", cc));
			// The label alone, as `RenameMidiCCUI::getCurrentName` reads it: empty where the CC has none.
			expect(facts().cc_label(owner, cc)).to_equal(std::string{cc == 7 ? "Cutoff" : ""}, std::format("CC {} own", cc));
			const project::ParamAddress address = project::ParamAddress::of(owner.owner, project::midi_cc_param(cc).target);
			expect(facts().label(address).name).to_equal(std::string{name.c_str()}, std::format("CC {} label", cc));
		}
		// The MIDI overview's map is `main`'s CC order (`AutomationView::getMIDICCForAutomation`).
		expect(facts().midi_cc_at(14, 7)).to_equal(std::optional<uint8_t>{CC_NUMBER_PITCH_BEND});
		expect(facts().midi_cc_at(15, 0)).to_equal(std::optional<uint8_t>{CC_NUMBER_AFTERTOUCH});
		expect(facts().midi_cc_at(15, 7)).to_equal(std::optional<uint8_t>{CC_NUMBER_Y_AXIS});
		expect(facts().midi_cc_at(0, 1)).to_equal(std::optional<uint8_t>{15});
		expect(facts().midi_cc_at(9, 7).has_value()).to_be_false();
		// A CC's value is its display position, as the editor's screen shows a MIDI clip's.
		const project::ParamAddress cc20 = project::ParamAddress::of(owner.owner, project::midi_cc_param(20).target);
		expect(text(facts().value_text(cc20, -64, std::nullopt))).to_equal(std::string{"0"});
		expect(text(facts().value_text(cc20, 0, 63))).to_equal(std::string{"L: 64 | R: 127"});
		expect(facts().lane(cc20, view_window())->midi_range).to_be_true();
	});

	it("shows a value and a range through the param's mapping, as the editor's screen does", _ {
		ViewRun run{K::SYNTH};
		const bind::LaneOwner owner = owner_in(K::SYNTH);
		for (const auto& [x, y] : {std::pair{kPanX, kPanY}, std::pair{kLpfX, kLpfY}}) {
			const project::PluginParam param{.plugin = project::OwnerPlugin::INSTRUMENT,
			                                 .target = *params::kSoundParamShortcuts[x][y]};
			const std::optional<project::ParamAddress> address =
			    project::ParamAddress::of(owner.owner, param.target, owner.clip_id);
			const deluge::bridge::RuntimeParam runtime = *deluge::bridge::runtimeParamOf(param.plugin, param.target);
			const auto shown = [&](int32_t knob) {
				return view.calculateKnobPosForDisplay(runtime.kind, runtime.index, knob + kKnobPosOffset);
			};
			// `renderAutomationEditorDisplay`: the number centred, or `L: ` at the left edge and `R: ` at the right.
			expect(text(facts().value_text(*address, -64, 64)))
			    .to_equal(std::format("L: {} | R: {}", shown(-64), shown(64)), std::format("({},{})", x, y));
			for (const int32_t knob : {-64, -20, 0, 1, 64}) {
				expect(text(facts().value_text(*address, knob, std::nullopt)))
				    .to_equal(std::format("{}", shown(knob)), std::format("({},{}) at {}", x, y, knob));
			}
		}
		const project::PluginParam pan{.plugin = project::OwnerPlugin::INSTRUMENT,
		                               .target = *params::kSoundParamShortcuts[kPanX][kPanY]};
		expect(text(facts().value_text(project::ParamAddress::of(owner.owner, pan.target, owner.clip_id), -64, 64)))
		    .to_equal(std::string{"L: -25 | R: 25"});
	});

	it("answers a kit with no row selected as the kit's own params only under affect-entire", _ {
		ViewRun run{K::KIT};
		auto* const kit = static_cast<Kit*>(getCurrentClip()->output);
		auto* const clip = static_cast<InstrumentClip*>(getCurrentClip());
		const bind::LaneOwner row = owner_in(K::KIT);
		expect(std::to_underlying(row.source)).to_equal(std::to_underlying(bind::ParamSource::KitRow));
		expect(std::to_underlying(row.owner.kind)).to_equal(std::to_underlying(project::OwnerId::Kind::DRUM), "the selected drum's row");
		kit->select_drum(nullptr);
		clip->affectEntire = false;
		const bind::LaneOwner none = owner_in(K::KIT);
		expect(std::to_underlying(none.source)).to_equal(std::to_underlying(bind::ParamSource::KitRow));
		expect(text(none.owner)).to_equal(text(project::OwnerId::instrument(*kit->id())), "the kit, no row");
		expect(facts().walk(none).empty()).to_be_true();
		for (uint8_t x = 0; x < kDisplayWidth; ++x) {
			for (uint8_t y = 0; y < kDisplayHeight; ++y) {
				expect(std::to_underlying(facts().overview(none)[x][y]))
				    .to_equal(std::to_underlying(bind::ShortcutMark::Absent), std::format("pad ({},{})", x, y));
			}
		}
		clip->affectEntire = true;
		const bind::LaneOwner entire = owner_in(K::KIT);
		expect(std::to_underlying(entire.source)).to_equal(std::to_underlying(bind::ParamSource::KitAffectEntire));
		expect(text(entire.owner)).to_equal(text(project::OwnerId::instrument(*kit->id())), "the kit");
		expect(std::to_underlying(entire.plugin)).to_equal(std::to_underlying(project::OwnerPlugin::GLOBAL_EFFECTABLE));
		expect(entire.clip_id).to_equal(std::optional<uint32_t>{clip->id()});
	});

	// `main` draws an unautomated param's current value under a kit's affect-entire
	// (`AutomationEditorLayoutModControllable::renderAutomationEditor` on the kit's own lane): every column holds the
	// lane's value.
	it("answers an unautomated lane of a kit's own params at its current value in every column, as main draws it", _ {
		ViewRun run{K::KIT_AFFECT_ENTIRE};
		const bind::LaneOwner owner = owner_in(K::KIT_AFFECT_ENTIRE);
		const project::ParamTarget lpf = *params::kGlobalParamShortcuts[kLpfX][kLpfY];
		const project::ParamAddress address = project::ParamAddress::of(owner.owner, lpf, owner.clip_id);
		const std::optional<bind::LaneFacts> lane = facts().lane(address, view_window());
		expect(lane.has_value()).to_be_true();
		if (!lane) {
			return;
		}
		expect(lane->automated).to_be_false();
		// The lane's value: the knob the facts show for it, the same at every position.
		const std::optional<int32_t> knob = facts().knob_at(address, 0);
		expect(knob.has_value()).to_be_true("the kit's own lane is held");
		if (!knob) {
			return;
		}
		const int32_t display = *knob + kKnobPosOffset;
		for (size_t x = 0; x < lane->columns.size(); ++x) {
			expect(lane->columns[x].has_value()).to_be_true(std::format("column {}", x));
			if (lane->columns[x]) {
				expect(lane->columns[x]->display).to_equal(display, std::format("column {}", x));
			}
		}
	});

	it("selects through the selection port as a menu selects in the view, and reads the selection back", _ {
		for (const K kind : {K::SYNTH, K::ARRANGEMENT}) {
			ViewRun run{kind};
			const bind::LaneOwner owner = owner_in(kind);
			const project::ParamTarget pan = kind == K::SYNTH ? *params::kSoundParamShortcuts[kPanX][kPanY]
			                                                  : *params::kGlobalParamShortcuts[kPanX][kPanY];
			deluge::gui::shell_host::automation_selection().select_param(owner, pan, std::nullopt);
			const std::optional<project::PluginParam> selected = view_selected();
			expect(text(selected ? std::optional{selected->target} : std::nullopt)).to_equal(text(std::optional{pan}));
			expect(text(facts().selected(owner))).to_equal(text(std::optional{pan}), std::string{name_of(kind)});
			expect(text(facts().shortcut_of(owner, pan))).to_equal(text(view_shortcut()), std::string{name_of(kind)});
		}
	});

	it("clears the selection through the selection port as the view's way back to its overview clears it", _ {
		for (const K kind : {K::SYNTH, K::ARRANGEMENT}) {
			ViewRun run{kind};
			const bind::LaneOwner owner = owner_in(kind);
			const project::ParamTarget pan = kind == K::SYNTH ? *params::kSoundParamShortcuts[kPanX][kPanY]
			                                                  : *params::kGlobalParamShortcuts[kPanX][kPanY];
			deluge::gui::shell_host::automation_selection().select_param(owner, pan, std::nullopt);
			expect(facts().selected(owner).has_value()).to_be_true(std::string{name_of(kind)});
			deluge::gui::shell_host::automation_selection().clear_param(owner);
			expect(view_selected().has_value()).to_be_false(std::string{name_of(kind)});
			expect(facts().selected(owner).has_value()).to_be_false(std::string{name_of(kind)});
			expect(text(view_shortcut())).to_equal(text(std::optional<bind::ShortcutPad>{}), std::string{name_of(kind)});
		}
	});

	// A MIDI clip's pitch bend, Y and aftertouch are the CCs its overview pads name, on those pads, as a press there
	// selects them.
	it("selects a MIDI clip's pitch bend, Y and aftertouch as its overview's CCs, on their pads", _ {
		struct Cc {
			int32_t cc;
			bind::ShortcutPad pad;
		};
		for (const Cc c : {Cc{CC_NUMBER_PITCH_BEND, {.x = 14, .y = 7}}, Cc{CC_NUMBER_Y_AXIS, {.x = 15, .y = 7}},
		                   Cc{CC_NUMBER_AFTERTOUCH, {.x = 15, .y = 0}}}) {
			ViewRun run{K::MIDI};
			const bind::LaneOwner owner = owner_in(K::MIDI);
			const project::ParamTarget target = project::midi_cc_param(c.cc).target;
			deluge::gui::shell_host::automation_selection().select_param(owner, target, std::nullopt);
			const std::optional<project::PluginParam> selected = view_selected();
			expect(text(selected ? std::optional{selected->target} : std::nullopt))
			    .to_equal(text(std::optional{target}), std::format("CC {}", c.cc));
			expect(text(view_shortcut())).to_equal(text(std::optional{c.pad}), std::format("CC {}", c.cc));
		}
	});

	// `main`'s param screen reads the lane at the knobs' region (`getAutomationParameterKnobPos(stack, view.modPos)`),
	// wherever a held pad put it, not at the clip's start.
	it("shows a lane's value at the knobs' region, as main's screen reads it", _ {
		ViewRun run{K::SYNTH};
		const project::PluginParam lpf{.plugin = project::OwnerPlugin::INSTRUMENT,
		                               .target = *params::kSoundParamShortcuts[kLpfX][kLpfY]};
		const bind::LaneOwner owner = owner_in(K::SYNTH);
		const std::optional<project::ParamAddress> address =
		    project::ParamAddress::of(owner.owner, lpf.target, owner.clip_id);
		const auto zoom = static_cast<int32_t>(currentSong->persistentView.xZoom[NAVIGATION_CLIP]);
		deluge::edits::Context ctx{*currentSong, currentSong->project};
		using Resolve = deluge::edits::SetParamValue::Resolve;
		deluge::edits::SetParamValue low{*address, -(1 << 29), 0, 4 * zoom, Resolve::EXACT};
		deluge::edits::SetParamValue high{*address, 1 << 29, 4 * zoom, 4 * zoom, Resolve::EXACT};
		(void)deluge::edits::apply(ctx, low);
		(void)deluge::edits::apply(ctx, high);
		view.setModRegion(static_cast<uint32_t>(5 * zoom), static_cast<uint32_t>(zoom));
		const std::optional<int32_t> shown = facts().knob_at(*address, static_cast<int32_t>(view.modPos()));
		expect(shown.has_value()).to_be_true("the low-pass filter's lane");
		expect(facts().shown_knob(*address)).to_equal(shown);
		// The clip's start reads the other value: a screen reading there would differ.
		expect(facts().knob_at(*address, 0)).not_().to_equal(shown);
		view.setModRegion();
	});

	it("lights AFFECT ENTIRE from the clip's own affect-entire, an audio clip always", _ {
		for (const K kind : {K::SYNTH, K::KIT, K::KIT_AFFECT_ENTIRE, K::MIDI, K::CV, K::AUDIO}) {
			ViewRun run{kind};
			const Clip* const clip = getCurrentClip();
			const bool lit = clip->type != ClipType::INSTRUMENT || static_cast<const InstrumentClip*>(clip)->affectEntire;
			expect(facts().affect_entire(std::nullopt)).to_equal(lit, std::string{name_of(kind)});
			expect(facts().affect_entire(project::ClipAddress{.clip_id = clip->id()}))
			    .to_equal(lit, std::string{name_of(kind)});
		}
	});

	it("is the app's automation ports", _ {
		const bind::Ports& ports = deluge::gui::shell_host::host_ports();
		expect(static_cast<const void*>(ports.automation)).to_equal(static_cast<const void*>(&facts()));
		expect(static_cast<const void*>(ports.automation_selection))
		    .to_equal(static_cast<const void*>(&deluge::gui::shell_host::automation_selection()));
	});

	// `main`'s `AutomationView::getLastSelectedParamShortcut` finds a song param's pad on the global grid whether or not
	// the arrangement's overview shows it: a param the overview leaves out, selected from the menu, blinks its pad.
	it("gives the song's params its overview leaves out their pad, as main finds it for a menu's selection", _ {
		ViewRun run{K::ARRANGEMENT};
		const bind::LaneOwner owner = owner_in(K::ARRANGEMENT);
		const bind::ShortcutMarks marks = facts().overview(owner);
		size_t excluded = 0;
		for (uint8_t x = 0; x < kDisplayWidth; ++x) {
			for (uint8_t y = 0; y < kDisplayHeight; ++y) {
				const std::optional<project::ParamTarget> cell = params::kGlobalParamShortcuts[x][y];
				if (!cell || cell->space != project::ParamSpace::ENGINE || marks[x][y] != bind::ShortcutMark::Absent) {
					continue;
				}
				++excluded;
				// The menu over the arranger selects it on the song.
				automation_select_param(
				    {.plugin = project::OwnerPlugin::GLOBAL_EFFECTABLE, .target = *cell}, false);
				expect(text(facts().shortcut_of(owner, *cell))).to_equal(text(view_shortcut()),
				                                                          std::format("({},{})", x, y));
				expect(text(facts().shortcut_of(owner, *cell)))
				    .to_equal(std::format("({},{})", x, y), std::format("({},{}) is its own pad", x, y));
			}
		}
		expect(excluded).to_be_greater_than(size_t{0});
	});
});
// clang-format on

DELUGE_SPEC(automation_facts_spec, automation_facts)
