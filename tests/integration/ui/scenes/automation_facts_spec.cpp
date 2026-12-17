/// @file
/// @brief The host's `bind::AutomationFacts` and `bind::AutomationSelection` on the automation rig's song in each
///        context, against `main` and the frozen frames.
///
/// Each fact is checked against what `main` does, transcribed literally with the function of `main`'s it comes from
/// (its shortcut tables, its select encoder's param orders, its MIDI overview's CC map, its knob conversion), or
/// against the frozen frames of the automation differential (`tests/golden/ui/automation_oracle/cases/`), never
/// against the facts themselves or the scene that draws them.

#include "board_layout.hpp"
#include "definitions_cxx.hpp"
#include "gui/ui/shell_host/knob_focus.h"
#include "gui/views/automation_root.h"
#include "modulation/patch/patch_cable.h"
#include "plugin/types/param_kind.h"
#include "plugin/types/param_mapping.h"
#include "project/clip_address.h"
#include "project/param_address.h"
#include "project/param_automation.h"
#include "support/automation_rig.h"

#include "arp/params.h"
#include "gui/ui/shell_automation_glue.h"
#include "gui/ui/shell_host/automation_facts.h"
#include "gui/ui/shell_host/host_ports.h"
#include "instruments/classic/cables.h"
#include "model/clip/clip.h"
#include "model/clip/instrument_clip.h"
#include "model/drum/drum.h"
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
#include "modulation/params/param_manager.h"
#include "modulation/params/param_set.h"
#include "modulation/params/param_targets.h"
#include "modulation/patch/patch_cable_set.h"
#include "project/owner_plugin.h"
#include "support/differential/differential.h"
#include "ui/scenes/bind/param_facts.h"

#include <cstddef>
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

#include "ui/scenes/bind/ports/automation_facts.h"
#include "ui/scenes/bind/ports/automation_types.h"
#include "ui/scenes/bind/ports/ports.h"
#include "ui/scenes/bind/ports/root_views.h"
#include "ui/shell/profile.h"
#include "ui/widgets/core/input.h"

#include "support/automation_ledger.h"

#include "board_layout.hpp"
#include "cppspec.hpp"
#include "definitions_cxx.hpp"
#include "plugin/types/param.h"
#include "plugin/types/param_kind.h"
#include "plugin/types/param_mapping.h"
#include "project/clip_address.h"
#include "project/param_address.h"
#include "project/param_automation.h"
#include "support/spec_main.h"
#include "synth/modulation/cable.h"
#include "synth/modulation/patch_source.h"
#include "ui/scenes/bind/ports/automation_facts.h"
#include "ui/scenes/bind/ports/automation_types.h"
#include "ui/scenes/bind/ports/ports.h"
#include "ui/scenes/bind/ports/root_views.h"

namespace am = deluge::ui::test::automation;
namespace diff = deluge::ui::test::differential;
namespace led = deluge::ui::test::automation_ledger;
namespace bind = deluge::ui::scenes::bind;
namespace project = deluge::project;
namespace params = deluge::modulation::params;
namespace ap = deluge::arp::param;
using deluge::plugin::ParamKind;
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

// ---- `main`'s tables, transcribed, each entry named in our tree ----
//
// `main` names a param by its (Kind, ParamType): a sound's PATCHED or UNPATCHED_SOUND param, a global effectable's
// UNPATCHED_GLOBAL one. Those names stand in our tree's legacy enums and go to our targets through the bridge's
// `targetOf`. `main`'s arpeggiator params (GLOBAL_ARP_RATE, the UNPATCHED_ARP_* and the spreads) are the arp's own
// here (`ParamSpace::ARP`), named by `deluge::arp::param`; its patch cables are depth ids
// (`instruments::classic::cable_depth_id`); its expression params are `ParamSpace::EXPRESSION` by dimension.

using project::ParamTarget;

/// @brief `main`'s sound param (@p kind, @p id) as our target.
std::optional<ParamTarget> main_sound(ParamKind kind, params::ParamType id) {
	return deluge::bridge::targetOf(project::OwnerPlugin::INSTRUMENT, kind, id);
}
std::optional<ParamTarget> patched(params::ParamType id) {
	return main_sound(ParamKind::Patched, id);
}
std::optional<ParamTarget> unpatched(params::ParamType id) {
	return main_sound(ParamKind::UnpatchedSound, id);
}
/// @brief `main`'s UNPATCHED_GLOBAL param @p id as our target.
std::optional<ParamTarget> global(params::ParamType id) {
	return deluge::bridge::targetOf(project::OwnerPlugin::GLOBAL_EFFECTABLE, ParamKind::UnpatchedGlobal, id);
}
/// @brief One of `main`'s arpeggiator params: the arp's own here.
std::optional<ParamTarget> arp(deluge::plugin::ParamId id) {
	return ParamTarget{.space = project::ParamSpace::ARP, .id = id};
}
std::optional<ParamTarget> expression(uint32_t dimension) {
	return ParamTarget{.space = project::ParamSpace::EXPRESSION, .id = deluge::plugin::ParamId{dimension}};
}
/// @brief `main`'s cable from @p source onto its PATCHED param @p destination (`ParamDescriptor::
///        setToHaveParamAndSource`), as the cable's depth.
std::optional<ParamTarget> cable(PatchSource source, params::ParamType destination) {
	const std::optional<ParamTarget> onto = patched(destination);
	const std::optional<deluge::plugin::ParamId> depth =
	    onto ? deluge::instruments::classic::cable_depth_id(source, onto->id) : std::nullopt;
	return depth ? std::optional{project::engine_target(depth->value)} : std::nullopt;
}

/// @brief A shortcut pad of `main`'s and the param it names.
struct MainPad {
	uint8_t x;
	uint8_t y;
	std::optional<ParamTarget> target;
};

/// @brief `main`'s sound shortcuts, x-major: `patchedParamShortcuts`, `unpatchedNonGlobalParamShortcuts` and the two
///        cables of `isPatchCableShortcut` (modulation/params/param.h and param.cpp), then
///        `expressionParamFromShortcut`'s pads, as `AutomationView::handleParameterSelection` tries them.
const std::vector<MainPad>& main_sound_pads() {
	static const std::vector<MainPad> pads{
	    {2, 0, patched(params::LOCAL_OSC_A_VOLUME)},
	    {2, 1, patched(params::LOCAL_OSC_A_PITCH_ADJUST)},
	    {2, 3, patched(params::LOCAL_OSC_A_PHASE_WIDTH)},
	    {2, 5, patched(params::LOCAL_CARRIER_0_FEEDBACK)},
	    {2, 6, patched(params::LOCAL_OSC_A_WAVE_INDEX)},
	    {2, 7, patched(params::LOCAL_NOISE_VOLUME)},
	    {3, 0, patched(params::LOCAL_OSC_B_VOLUME)},
	    {3, 1, patched(params::LOCAL_OSC_B_PITCH_ADJUST)},
	    {3, 3, patched(params::LOCAL_OSC_B_PHASE_WIDTH)},
	    {3, 5, patched(params::LOCAL_CARRIER_1_FEEDBACK)},
	    {3, 6, patched(params::LOCAL_OSC_B_WAVE_INDEX)},
	    {4, 0, patched(params::LOCAL_MODULATOR_0_VOLUME)},
	    {4, 1, patched(params::LOCAL_MODULATOR_0_PITCH_ADJUST)},
	    {4, 5, patched(params::LOCAL_MODULATOR_0_FEEDBACK)},
	    {5, 0, patched(params::LOCAL_MODULATOR_1_VOLUME)},
	    {5, 1, patched(params::LOCAL_MODULATOR_1_PITCH_ADJUST)},
	    {5, 5, patched(params::LOCAL_MODULATOR_1_FEEDBACK)},
	    {5, 7, unpatched(params::UNPATCHED_STUTTER_RATE)},
	    {6, 0, patched(params::GLOBAL_VOLUME_POST_FX)},
	    {6, 1, patched(params::LOCAL_PITCH_ADJUST)},
	    {6, 2, cable(PatchSource::LfoGlobal1, params::LOCAL_PITCH_ADJUST)}, // the vibrato shortcut
	    {6, 3, patched(params::LOCAL_PAN)},
	    {6, 5, unpatched(params::UNPATCHED_SAMPLE_RATE_REDUCTION)},
	    {6, 6, unpatched(params::UNPATCHED_BITCRUSHING)},
	    {7, 0, unpatched(params::UNPATCHED_PORTAMENTO)},
	    {7, 5, unpatched(params::UNPATCHED_COMPRESSOR_THRESHOLD)},
	    {7, 7, patched(params::LOCAL_FOLD)},
	    {8, 0, patched(params::LOCAL_ENV_0_RELEASE)},
	    {8, 1, patched(params::LOCAL_ENV_0_SUSTAIN)},
	    {8, 2, patched(params::LOCAL_ENV_0_DECAY)},
	    {8, 3, patched(params::LOCAL_ENV_0_ATTACK)},
	    {8, 4, patched(params::LOCAL_LPF_MORPH)},
	    {8, 6, patched(params::LOCAL_LPF_RESONANCE)},
	    {8, 7, patched(params::LOCAL_LPF_FREQ)},
	    {9, 0, patched(params::LOCAL_ENV_1_RELEASE)},
	    {9, 1, patched(params::LOCAL_ENV_1_SUSTAIN)},
	    {9, 2, patched(params::LOCAL_ENV_1_DECAY)},
	    {9, 3, patched(params::LOCAL_ENV_1_ATTACK)},
	    {9, 4, patched(params::LOCAL_HPF_MORPH)},
	    {9, 6, patched(params::LOCAL_HPF_RESONANCE)},
	    {9, 7, patched(params::LOCAL_HPF_FREQ)},
	    {10, 2, cable(PatchSource::Sidechain, params::GLOBAL_VOLUME_POST_REVERB_SEND)}, // the ducking shortcut
	    {10, 4, unpatched(params::UNPATCHED_SIDECHAIN_SHAPE)},
	    {10, 6, unpatched(params::UNPATCHED_BASS)},
	    {10, 7, unpatched(params::UNPATCHED_BASS_FREQ)},
	    {11, 0, arp(ap::kRate)}, // GLOBAL_ARP_RATE
	    {11, 2, arp(ap::kGate)}, // UNPATCHED_ARP_GATE
	    {11, 6, unpatched(params::UNPATCHED_TREBLE)},
	    {11, 7, unpatched(params::UNPATCHED_TREBLE_FREQ)},
	    {12, 0, patched(params::GLOBAL_LFO_FREQ_1)},
	    {12, 4, unpatched(params::UNPATCHED_MOD_FX_OFFSET)},
	    {12, 5, unpatched(params::UNPATCHED_MOD_FX_FEEDBACK)},
	    {12, 6, patched(params::GLOBAL_MOD_FX_DEPTH)},
	    {12, 7, patched(params::GLOBAL_MOD_FX_RATE)},
	    {13, 0, patched(params::LOCAL_LFO_LOCAL_FREQ_1)},
	    {13, 3, patched(params::GLOBAL_REVERB_AMOUNT)},
	    {14, 0, patched(params::GLOBAL_DELAY_RATE)},
	    {14, 3, patched(params::GLOBAL_DELAY_FEEDBACK)},
	    {14, 7, expression(X_PITCH_BEND)},
	    {15, 0, expression(Z_PRESSURE)},
	    {15, 1, arp(ap::kSpreadVelocity)}, // UNPATCHED_SPREAD_VELOCITY
	    {15, 7, expression(Y_SLIDE_TIMBRE)},
	};
	return pads;
}

/// @brief `main`'s `unpatchedGlobalParamShortcuts` (modulation/params/param.h), x-major.
const std::vector<MainPad>& main_global_pads() {
	static const std::vector<MainPad> pads{
	    {5, 7, global(params::UNPATCHED_STUTTER_RATE)},
	    {6, 0, global(params::UNPATCHED_VOLUME)},
	    {6, 1, global(params::UNPATCHED_PITCH_ADJUST)},
	    {6, 3, global(params::UNPATCHED_PAN)},
	    {6, 5, global(params::UNPATCHED_SAMPLE_RATE_REDUCTION)},
	    {6, 6, global(params::UNPATCHED_BITCRUSHING)},
	    {7, 5, global(params::UNPATCHED_COMPRESSOR_THRESHOLD)},
	    {8, 4, global(params::UNPATCHED_LPF_MORPH)},
	    {8, 6, global(params::UNPATCHED_LPF_RES)},
	    {8, 7, global(params::UNPATCHED_LPF_FREQ)},
	    {9, 4, global(params::UNPATCHED_HPF_MORPH)},
	    {9, 6, global(params::UNPATCHED_HPF_RES)},
	    {9, 7, global(params::UNPATCHED_HPF_FREQ)},
	    {10, 2, global(params::UNPATCHED_SIDECHAIN_VOLUME)},
	    {10, 4, global(params::UNPATCHED_SIDECHAIN_SHAPE)},
	    {10, 6, global(params::UNPATCHED_BASS)},
	    {10, 7, global(params::UNPATCHED_BASS_FREQ)},
	    {11, 0, arp(ap::kRate)}, // UNPATCHED_ARP_RATE
	    {11, 2, arp(ap::kGate)}, // UNPATCHED_ARP_GATE
	    {11, 6, global(params::UNPATCHED_TREBLE)},
	    {11, 7, global(params::UNPATCHED_TREBLE_FREQ)},
	    {12, 4, global(params::UNPATCHED_MOD_FX_OFFSET)},
	    {12, 5, global(params::UNPATCHED_MOD_FX_FEEDBACK)},
	    {12, 6, global(params::UNPATCHED_MOD_FX_DEPTH)},
	    {12, 7, global(params::UNPATCHED_MOD_FX_RATE)},
	    {13, 3, global(params::UNPATCHED_REVERB_SEND_AMOUNT)},
	    {14, 0, global(params::UNPATCHED_DELAY_RATE)},
	    {14, 3, global(params::UNPATCHED_DELAY_AMOUNT)},
	};
	return pads;
}

/// @brief `main`'s `expressionParamFromShortcut` pads.
const std::vector<MainPad>& main_expression_pads() {
	static const std::vector<MainPad> pads{
	    {14, 7, expression(X_PITCH_BEND)},
	    {15, 0, expression(Z_PRESSURE)},
	    {15, 7, expression(Y_SLIDE_TIMBRE)},
	};
	return pads;
}

/// @brief No CC on the pad.
constexpr int16_t kNoCc = -1;

/// @brief `main`'s MIDI overview, `[y][x]`: `AutomationView::getMIDICCForAutomation` with
///        `kUseMIDIFollowAutomationOverview` false, as `main` compiles it. The grid holds the CCs in order, the bottom
///        row's last pad aftertouch (121); every other row starts one CC back to make room, so the top row runs out at
///        119 and its last two pads are pitch bend (120) and Y (122). `main`'s MIDI-follow layout
///        (`midiCCShortcutsForAutomation`) is compiled out and not checked.
constexpr std::array<std::array<int16_t, kDisplayWidth>, kDisplayHeight> kMainMidiCcs{{
    {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 121},
    {15, 16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 30},
    {31, 32, 33, 34, 35, 36, 37, 38, 39, 40, 41, 42, 43, 44, 45, 46},
    {47, 48, 49, 50, 51, 52, 53, 54, 55, 56, 57, 58, 59, 60, 61, 62},
    {63, 64, 65, 66, 67, 68, 69, 70, 71, 72, 73, 74, 75, 76, 77, 78},
    {79, 80, 81, 82, 83, 84, 85, 86, 87, 88, 89, 90, 91, 92, 93, 94},
    {95, 96, 97, 98, 99, 100, 101, 102, 103, 104, 105, 106, 107, 108, 109, 110},
    {111, 112, 113, 114, 115, 116, 117, 118, 119, kNoCc, kNoCc, kNoCc, kNoCc, kNoCc, 120, 122},
}};

std::optional<ParamTarget> midi_cc(int32_t cc) {
	return ParamTarget{.space = project::ParamSpace::MIDI_CC, .id = deluge::plugin::ParamId{static_cast<uint32_t>(cc)}};
}

/// @brief The param a table of `main`'s names on pad (@p x, @p y).
std::optional<ParamTarget> on_pad(const std::vector<MainPad>& pads, uint8_t x, uint8_t y) {
	for (const MainPad& pad : pads) {
		if (pad.x == x && pad.y == y) {
			return pad.target;
		}
	}
	return std::nullopt;
}

/// @brief Whether @p target is one of the arpeggiator's: `main`'s UNPATCHED_FIRST_ARP_PARAM..UNPATCHED_LAST_ARP_PARAM
///        and UNPATCHED_ARP_RATE.
bool is_arp(const std::optional<ParamTarget>& target) {
	return target && target->space == project::ParamSpace::ARP;
}

/// @brief The song's params `main`'s arranger refuses on a pad (`handleParameterSelection`): pitch adjust, the
///        sidechain's shape and volume, the arpeggiator's.
bool arranger_pad_refuses(const std::optional<ParamTarget>& target) {
	return is_arp(target) || target == global(params::UNPATCHED_PITCH_ADJUST)
	       || target == global(params::UNPATCHED_SIDECHAIN_SHAPE)
	       || target == global(params::UNPATCHED_SIDECHAIN_VOLUME);
}

/// @brief The param `main`'s overview press on (@p x, @p y) selects in context @p kind
///        (`AutomationView::handleParameterSelection`): a synth's or a kit's sound row's sound shortcuts, a cable's, or
///        an expression pad (a kit row's portamento refused); a kit's own, an audio clip's (its arpeggiator's refused)
///        or the arranger's (`arranger_pad_refuses`) global shortcuts; a MIDI clip's CC; a CV clip's expression pads.
std::optional<ParamTarget> main_param_at(K kind, uint8_t x, uint8_t y) {
	switch (kind) {
	case K::SYNTH:
		return on_pad(main_sound_pads(), x, y);
	case K::KIT: {
		const std::optional<ParamTarget> target = on_pad(main_sound_pads(), x, y);
		return target == unpatched(params::UNPATCHED_PORTAMENTO) ? std::nullopt : target;
	}
	case K::KIT_AFFECT_ENTIRE:
		return on_pad(main_global_pads(), x, y);
	case K::AUDIO: {
		const std::optional<ParamTarget> target = on_pad(main_global_pads(), x, y);
		return is_arp(target) ? std::nullopt : target;
	}
	case K::ARRANGEMENT: {
		const std::optional<ParamTarget> target = on_pad(main_global_pads(), x, y);
		return arranger_pad_refuses(target) ? std::nullopt : target;
	}
	case K::MIDI: {
		const int16_t cc = kMainMidiCcs[y][x];
		return cc == kNoCc ? std::nullopt : midi_cc(cc);
	}
	case K::CV:
		return on_pad(main_expression_pads(), x, y);
	case K::KIT_NO_ROW:
		break;
	}
	return std::nullopt;
}

/// @brief The pad `main`'s `AutomationView::getLastSelectedParamShortcut` finds for @p target in context @p kind: the
///        first, x-major then y, in the table the context's kind of param is in (the arranger's whole global table, the
///        overview's refused pads included); none for a cable (`main` leaves a cable no pad).
std::optional<bind::ShortcutPad> main_shortcut(K kind, const ParamTarget& target, bool is_a_cable) {
	if (is_a_cable) {
		return std::nullopt;
	}
	for (uint8_t x = 0; x < kDisplayWidth; ++x) {
		for (uint8_t y = 0; y < kDisplayHeight; ++y) {
			std::optional<ParamTarget> named;
			switch (kind) {
			case K::SYNTH:
			case K::KIT:
				named = on_pad(main_sound_pads(), x, y);
				break;
			case K::KIT_AFFECT_ENTIRE:
			case K::AUDIO:
			case K::ARRANGEMENT:
				named = on_pad(main_global_pads(), x, y);
				break;
			case K::MIDI:
				named = main_param_at(K::MIDI, x, y);
				break;
			case K::CV:
			case K::KIT_NO_ROW:
				named = on_pad(main_expression_pads(), x, y);
				break;
			}
			if (named == target) {
				return bind::ShortcutPad{.x = x, .y = y};
			}
		}
	}
	return std::nullopt;
}

/// @brief `main`'s `nonGlobalParamsForAutomation` (gui/views/automation_view.cpp), in its order.
std::vector<std::optional<ParamTarget>> main_non_global_params() {
	return {
	    patched(params::GLOBAL_VOLUME_POST_FX),
	    patched(params::LOCAL_PITCH_ADJUST),
	    patched(params::LOCAL_PAN),
	    patched(params::LOCAL_LPF_FREQ),
	    patched(params::LOCAL_LPF_RESONANCE),
	    patched(params::LOCAL_LPF_MORPH),
	    patched(params::LOCAL_HPF_FREQ),
	    patched(params::LOCAL_HPF_RESONANCE),
	    patched(params::LOCAL_HPF_MORPH),
	    unpatched(params::UNPATCHED_BASS),
	    unpatched(params::UNPATCHED_BASS_FREQ),
	    unpatched(params::UNPATCHED_TREBLE),
	    unpatched(params::UNPATCHED_TREBLE_FREQ),
	    patched(params::GLOBAL_REVERB_AMOUNT),
	    patched(params::GLOBAL_DELAY_RATE),
	    patched(params::GLOBAL_DELAY_FEEDBACK),
	    unpatched(params::UNPATCHED_SIDECHAIN_SHAPE),
	    unpatched(params::UNPATCHED_SAMPLE_RATE_REDUCTION),
	    unpatched(params::UNPATCHED_BITCRUSHING),
	    patched(params::LOCAL_FOLD),
	    patched(params::LOCAL_OSC_A_VOLUME),
	    patched(params::LOCAL_OSC_A_PITCH_ADJUST),
	    patched(params::LOCAL_OSC_A_PHASE_WIDTH),
	    patched(params::LOCAL_CARRIER_0_FEEDBACK),
	    patched(params::LOCAL_OSC_A_WAVE_INDEX),
	    patched(params::LOCAL_OSC_B_VOLUME),
	    patched(params::LOCAL_OSC_B_PITCH_ADJUST),
	    patched(params::LOCAL_OSC_B_PHASE_WIDTH),
	    patched(params::LOCAL_CARRIER_1_FEEDBACK),
	    patched(params::LOCAL_OSC_B_WAVE_INDEX),
	    patched(params::LOCAL_MODULATOR_0_VOLUME),
	    patched(params::LOCAL_MODULATOR_0_PITCH_ADJUST),
	    patched(params::LOCAL_MODULATOR_0_FEEDBACK),
	    patched(params::LOCAL_MODULATOR_1_VOLUME),
	    patched(params::LOCAL_MODULATOR_1_PITCH_ADJUST),
	    patched(params::LOCAL_MODULATOR_1_FEEDBACK),
	    patched(params::LOCAL_ENV_0_ATTACK),
	    patched(params::LOCAL_ENV_0_DECAY),
	    patched(params::LOCAL_ENV_0_SUSTAIN),
	    patched(params::LOCAL_ENV_0_RELEASE),
	    patched(params::LOCAL_ENV_1_ATTACK),
	    patched(params::LOCAL_ENV_1_DECAY),
	    patched(params::LOCAL_ENV_1_SUSTAIN),
	    patched(params::LOCAL_ENV_1_RELEASE),
	    patched(params::LOCAL_ENV_2_ATTACK),
	    patched(params::LOCAL_ENV_2_DECAY),
	    patched(params::LOCAL_ENV_2_SUSTAIN),
	    patched(params::LOCAL_ENV_2_RELEASE),
	    patched(params::LOCAL_ENV_3_ATTACK),
	    patched(params::LOCAL_ENV_3_DECAY),
	    patched(params::LOCAL_ENV_3_SUSTAIN),
	    patched(params::LOCAL_ENV_3_RELEASE),
	    patched(params::GLOBAL_LFO_FREQ_1),
	    patched(params::LOCAL_LFO_LOCAL_FREQ_1),
	    patched(params::GLOBAL_LFO_FREQ_2),
	    patched(params::LOCAL_LFO_LOCAL_FREQ_2),
	    unpatched(params::UNPATCHED_MOD_FX_OFFSET),
	    unpatched(params::UNPATCHED_MOD_FX_FEEDBACK),
	    patched(params::GLOBAL_MOD_FX_DEPTH),
	    patched(params::GLOBAL_MOD_FX_RATE),
	    arp(ap::kRate),               // GLOBAL_ARP_RATE
	    arp(ap::kGate),               // UNPATCHED_ARP_GATE
	    arp(ap::kSpreadGate),         // UNPATCHED_ARP_SPREAD_GATE
	    arp(ap::kSpreadOctave),       // UNPATCHED_ARP_SPREAD_OCTAVE
	    arp(ap::kSpreadVelocity),     // UNPATCHED_SPREAD_VELOCITY
	    arp(ap::kRatchetAmount),      // UNPATCHED_ARP_RATCHET_AMOUNT
	    arp(ap::kRatchetProbability), // UNPATCHED_ARP_RATCHET_PROBABILITY
	    arp(ap::kChordPolyphony),     // UNPATCHED_ARP_CHORD_POLYPHONY
	    arp(ap::kChordProbability),   // UNPATCHED_ARP_CHORD_PROBABILITY
	    arp(ap::kNoteProbability),    // UNPATCHED_NOTE_PROBABILITY
	    arp(ap::kBassProbability),    // UNPATCHED_ARP_BASS_PROBABILITY
	    arp(ap::kSwapProbability),    // UNPATCHED_ARP_SWAP_PROBABILITY
	    arp(ap::kGlideProbability),   // UNPATCHED_ARP_GLIDE_PROBABILITY
	    arp(ap::kReverseProbability), // UNPATCHED_REVERSE_PROBABILITY
	    arp(ap::kRhythm),             // UNPATCHED_ARP_RHYTHM
	    arp(ap::kSequenceLength),     // UNPATCHED_ARP_SEQUENCE_LENGTH
	    patched(params::LOCAL_NOISE_VOLUME),
	    unpatched(params::UNPATCHED_PORTAMENTO),
	    unpatched(params::UNPATCHED_STUTTER_RATE),
	    unpatched(params::UNPATCHED_COMPRESSOR_THRESHOLD),
	    expression(X_PITCH_BEND),
	    expression(Y_SLIDE_TIMBRE),
	    expression(Z_PRESSURE),
	};
}

/// @brief `main`'s `globalParamsForAutomation` (gui/views/automation_view.cpp), in its order.
std::vector<std::optional<ParamTarget>> main_global_params() {
	return {
	    global(params::UNPATCHED_VOLUME),
	    global(params::UNPATCHED_PITCH_ADJUST),
	    global(params::UNPATCHED_PAN),
	    global(params::UNPATCHED_LPF_FREQ),
	    global(params::UNPATCHED_LPF_RES),
	    global(params::UNPATCHED_LPF_MORPH),
	    global(params::UNPATCHED_HPF_FREQ),
	    global(params::UNPATCHED_HPF_RES),
	    global(params::UNPATCHED_HPF_MORPH),
	    global(params::UNPATCHED_BASS),
	    global(params::UNPATCHED_BASS_FREQ),
	    global(params::UNPATCHED_TREBLE),
	    global(params::UNPATCHED_TREBLE_FREQ),
	    global(params::UNPATCHED_REVERB_SEND_AMOUNT),
	    global(params::UNPATCHED_DELAY_RATE),
	    global(params::UNPATCHED_DELAY_AMOUNT),
	    global(params::UNPATCHED_SIDECHAIN_VOLUME),
	    global(params::UNPATCHED_SIDECHAIN_SHAPE),
	    global(params::UNPATCHED_SAMPLE_RATE_REDUCTION),
	    global(params::UNPATCHED_BITCRUSHING),
	    global(params::UNPATCHED_MOD_FX_OFFSET),
	    global(params::UNPATCHED_MOD_FX_FEEDBACK),
	    global(params::UNPATCHED_MOD_FX_DEPTH),
	    global(params::UNPATCHED_MOD_FX_RATE),
	    global(params::UNPATCHED_STUTTER_RATE),
	    global(params::UNPATCHED_COMPRESSOR_THRESHOLD),
	    arp(ap::kRate),               // UNPATCHED_ARP_RATE
	    arp(ap::kGate),               // UNPATCHED_ARP_GATE
	    arp(ap::kSpreadGate),         // UNPATCHED_ARP_SPREAD_GATE
	    arp(ap::kSpreadVelocity),     // UNPATCHED_SPREAD_VELOCITY
	    arp(ap::kRatchetAmount),      // UNPATCHED_ARP_RATCHET_AMOUNT
	    arp(ap::kRatchetProbability), // UNPATCHED_ARP_RATCHET_PROBABILITY
	    arp(ap::kNoteProbability),    // UNPATCHED_NOTE_PROBABILITY
	    arp(ap::kBassProbability),    // UNPATCHED_ARP_BASS_PROBABILITY
	    arp(ap::kSwapProbability),    // UNPATCHED_ARP_SWAP_PROBABILITY
	    arp(ap::kGlideProbability),   // UNPATCHED_ARP_GLIDE_PROBABILITY
	    arp(ap::kReverseProbability), // UNPATCHED_REVERSE_PROBABILITY
	    arp(ap::kRhythm),             // UNPATCHED_ARP_RHYTHM
	    arp(ap::kSequenceLength),     // UNPATCHED_ARP_SEQUENCE_LENGTH
	};
}

/// @brief The cables the current clip's param manager holds, in its set's order, each as its depth: what `main`'s
///        `AutomationView::selectPatchCable` walks after the params (`selectPatchCableAtIndex`'s descriptor, the
///        cable's destination with its source added).
std::vector<std::optional<ParamTarget>> model_cables() {
	std::vector<std::optional<ParamTarget>> out;
	ParamManagerForTimeline* const manager = getCurrentClip()->getCurrentParamManager();
	PatchCableSet* const set = manager != nullptr ? manager->getPatchCableSetAllowJibberish() : nullptr;
	if (set == nullptr) {
		return out;
	}
	for (int32_t i = 0; i < set->numPatchCables; ++i) {
		const PatchCable& c = set->patchCables[i];
		out.push_back(deluge::bridge::targetOf(project::OwnerPlugin::INSTRUMENT, ParamKind::PatchCable,
		                                       static_cast<int32_t>(c.destination.add_source(c.from).word)));
	}
	return out;
}

/// @brief The order `main`'s select encoder walks context @p kind's params in from the overview on right turns, and
///        how many of them are params before the cables: `selectNonGlobalParam` over `nonGlobalParamsForAutomation`
///        (a kit row skipping UNPATCHED_PORTAMENTO), then `selectPatchCable`'s cables; `selectGlobalParam` over
///        `globalParamsForAutomation` (an audio clip skipping the arpeggiator's; the arranger also pitch adjust, the
///        sidechain's shape and volume and the compressor's threshold); `selectMIDICC` through
///        `MIDIInstrument::getNextSelectableCC` from `kNumCCExpression - 1` with no CC hidden (every CC but the mod
///        wheel, CC 1, which Y stands for, up to Y, 122); `selectExpressionParam`'s three dimensions.
std::pair<std::vector<std::optional<ParamTarget>>, size_t> main_walk(K kind) {
	std::vector<std::optional<ParamTarget>> out;
	switch (kind) {
	case K::SYNTH:
	case K::KIT:
		for (const std::optional<ParamTarget>& target : main_non_global_params()) {
			if (kind == K::KIT && target == unpatched(params::UNPATCHED_PORTAMENTO)) {
				continue;
			}
			out.push_back(target);
		}
		break;
	case K::KIT_AFFECT_ENTIRE:
	case K::AUDIO:
	case K::ARRANGEMENT:
		for (const std::optional<ParamTarget>& target : main_global_params()) {
			if ((kind == K::AUDIO && is_arp(target))
			    || (kind == K::ARRANGEMENT
			        && (arranger_pad_refuses(target) || target == global(params::UNPATCHED_COMPRESSOR_THRESHOLD)))) {
				continue;
			}
			out.push_back(target);
		}
		break;
	case K::MIDI:
		out.push_back(midi_cc(0));
		for (int32_t cc = 2; cc <= CC_NUMBER_Y_AXIS; ++cc) {
			out.push_back(midi_cc(cc));
		}
		break;
	case K::CV:
		for (const uint32_t dimension : {X_PITCH_BEND, Y_SLIDE_TIMBRE, Z_PRESSURE}) {
			out.push_back(expression(dimension));
		}
		break;
	case K::KIT_NO_ROW:
		break;
	}
	const size_t params_count = out.size();
	if (kind == K::SYNTH || kind == K::KIT) {
		const std::vector<std::optional<ParamTarget>> cables = model_cables();
		out.insert(out.end(), cables.begin(), cables.end());
	}
	return {out, params_count};
}

/// @brief `main`'s `ParamCollection::paramValueToKnobPos` (modulation/params/param_collection.cpp), the conversion a
///        param with no override of its own (a filter's frequency) takes from its value to its knob position.
int32_t main_knob_of(int32_t value) {
	if (value >= static_cast<int32_t>(0x80000000U - (1U << 24))) {
		return 64;
	}
	return (value + (1 << 24)) >> 25;
}

/// @brief The low-pass filter's target in context @p kind's table: a sound's patched one, else a global effectable's.
std::optional<ParamTarget> lpf_in(K kind) {
	return kind == K::SYNTH || kind == K::KIT ? patched(params::LOCAL_LPF_FREQ) : global(params::UNPATCHED_LPF_FREQ);
}

} // namespace

// clang-format off
describe automation_facts("scenes/automation the host's AutomationFacts against what the automation view reads", ${
	// The owner is the model object whose param manager `main`'s editor reads (`AutomationView::
	// getModelStackWithParamForClip`, `Song::getModelStackWithParam` in the arranger): a synth's clip on the synth; a
	// kit's selected sound drum's row; the kit's own global effectable on its clip under affect-entire; a MIDI, CV or
	// audio clip's own; the song's global effectable in the arranger.
	it("names each context's owner, whose lane holds the first param's writes", _ {
		for (const K kind : kContexts) {
			ViewRun run{kind};
			Clip* const clip = getCurrentClip();
			const uint32_t clip_id = clip->id();
			bind::LaneOwner expected;
			switch (kind) {
			case K::SYNTH:
				expected = {.owner = project::OwnerId::instrument(*clip->output->id()),
				            .plugin = project::OwnerPlugin::INSTRUMENT,
				            .clip_id = clip_id,
				            .source = bind::ParamSource::Sound};
				break;
			case K::KIT:
				expected = {.owner = project::OwnerId::drum(*static_cast<Kit*>(clip->output)->selected_drum()->id()),
				            .plugin = project::OwnerPlugin::INSTRUMENT,
				            .clip_id = clip_id,
				            .source = bind::ParamSource::KitRow};
				break;
			case K::KIT_AFFECT_ENTIRE:
				expected = {.owner = project::OwnerId::instrument(*clip->output->id()),
				            .plugin = project::OwnerPlugin::GLOBAL_EFFECTABLE,
				            .clip_id = clip_id,
				            .source = bind::ParamSource::KitAffectEntire};
				break;
			case K::MIDI:
				expected = {.owner = project::OwnerId::clip(clip_id), .source = bind::ParamSource::Midi};
				break;
			case K::CV:
				expected = {.owner = project::OwnerId::clip(clip_id), .source = bind::ParamSource::Cv};
				break;
			case K::AUDIO:
				expected = {.owner = project::OwnerId::clip(clip_id),
				            .plugin = project::OwnerPlugin::GLOBAL_EFFECTABLE,
				            .source = bind::ParamSource::AudioClip};
				break;
			case K::ARRANGEMENT:
				expected = {.owner = project::OwnerId::song(),
				            .plugin = project::OwnerPlugin::GLOBAL_EFFECTABLE,
				            .source = bind::ParamSource::Song};
				break;
			case K::KIT_NO_ROW:
				break;
			}
			const std::string name{name_of(kind)};
			const bind::LaneOwner owner = owner_in(kind);
			expect(text(owner.owner)).to_equal(text(expected.owner), name + " owner");
			expect(std::to_underlying(owner.plugin)).to_equal(std::to_underlying(expected.plugin), name + " plugin");
			expect(owner.clip_id).to_equal(expected.clip_id, name + " clip");
			expect(std::to_underlying(owner.source)).to_equal(std::to_underlying(expected.source), name + " source");
			// The view's writes on its first param land in that owner's lane: the low-pass filter's (`main`'s CC 119 on a
			// MIDI clip's pad), a CV clip's pitch bend.
			run.automate_first_param();
			const std::optional<ParamTarget> first = kind == K::MIDI ? midi_cc(119)
			                                         : kind == K::CV  ? expression(X_PITCH_BEND)
			                                                          : lpf_in(kind);
			const std::optional<bind::LaneFacts> lane =
			    facts().lane(project::ParamAddress::of(expected.owner, *first, expected.clip_id), view_window());
			expect(lane.has_value()).to_be_true(name);
			if (lane.has_value()) {
				expect(lane->automated).to_be_true(name);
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

	// The reference is the frozen overview of the same song: legacy's view's frames, recorded while it stood
	// (`frozen_reference` names them legacy's). "overview <context>" is the fresh song's overview, its first frame;
	// "automated_lane_value synth" opens on the song with the low-pass filter automated (`automate_lpf`) and ends back
	// on the overview.
	it("marks the overview's pads as the frozen overview of the same song draws them, in every context", _ {
		const std::vector<led::LedgerCase> cases = led::all_cases();
		const auto check = [&](K kind, std::string_view case_name, bool last_frame) {
			const auto found = std::ranges::find_if(cases, [&](const led::LedgerCase& lc) { return lc.c.name == case_name; });
			const bool listed = found != cases.end();
			expect(listed).to_be_true(std::string{case_name});
			if (listed) {
				expect(std::to_underlying(led::frozen_reference(*found).from))
				    .to_equal(std::to_underlying(led::FrozenFrom::Legacy), std::string{case_name} + " is legacy's");
			}
			const std::optional<std::vector<diff::Frame>> frames = led::frozen(led::run_name(case_name, false));
			expect(frames.has_value()).to_be_true(std::string{case_name});
			if (!frames || frames->empty()) {
				return;
			}
			const diff::Frame& frame = last_frame ? frames->back() : frames->front();
			const bind::ShortcutMarks marks = facts().overview(owner_in(kind));
			for (uint8_t x = 0; x < kDisplayWidth; ++x) {
				for (uint8_t y = 0; y < kDisplayHeight; ++y) {
					expect(std::to_underlying(marks[x][y]))
					    .to_equal(std::to_underlying(drawn_mark(frame, x, y)),
					              std::format("{} pad ({},{})", case_name, x, y));
				}
			}
		};
		for (const K kind : {K::SYNTH, K::KIT, K::KIT_AFFECT_ENTIRE, K::MIDI, K::CV, K::AUDIO, K::ARRANGEMENT,
		                     K::KIT_NO_ROW}) {
			ViewRun run{kind};
			check(kind, std::format("overview {}", name_of(kind)), false);
		}
		ViewRun automated{K::SYNTH};
		led::automate_lpf();
		check(K::SYNTH, "automated_lane_value synth", true);
		expect(std::to_underlying(facts().overview(owner_in(K::SYNTH))[kLpfX][kLpfY]))
		    .to_equal(std::to_underlying(bind::ShortcutMark::Automated));
	});

	// `main`'s overview press (`AutomationView::handleParameterSelection`) on each pad, from its shortcut tables
	// (`main_param_at`); a press on the velocity pad (15,1) reaches it too while no row is auditioned.
	it("selects on each pad the param main's overview press selects", _ {
		for (const K kind : kContexts) {
			ViewRun run{kind};
			const bind::LaneOwner owner = owner_in(kind);
			for (uint8_t x = 0; x < kDisplayWidth; ++x) {
				for (uint8_t y = 0; y < kDisplayHeight; ++y) {
					expect(text(facts().param_at(owner, x, y)))
					    .to_equal(text(main_param_at(kind, x, y)), std::format("{} pad ({},{})", name_of(kind), x, y));
				}
			}
		}
	});

	it("walks each context's params in main's select encoder order, each blinking main's pad", _ {
		for (const K kind : kContexts) {
			ViewRun run{kind};
			const bind::LaneOwner owner = owner_in(kind);
			if (kind == K::MIDI) {
				// `main`'s walk hides no CC on an instrument that does not ask it to.
				expect(static_cast<MIDIInstrument*>(getCurrentClip()->output)->hideUnlabeledCC).to_be_false();
			}
			const std::vector<ParamTarget> walk = facts().walk(owner);
			const auto [expected, params_count] = main_walk(kind);
			const std::string name{name_of(kind)};
			expect(walk.size()).to_equal(expected.size(), name + " length");
			for (size_t i = 0; i < std::min(walk.size(), expected.size()); ++i) {
				expect(text(std::optional{walk[i]})).to_equal(text(expected[i]), std::format("{} step {}", name, i));
				// `main`'s `getLastSelectedParamShortcut` after each step.
				if (expected[i]) {
					expect(text(facts().shortcut_of(owner, *expected[i])))
					    .to_equal(text(main_shortcut(kind, *expected[i], i >= params_count)),
					              std::format("{} step {} shortcut", name, i));
				}
			}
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
		// The MIDI overview's map is `main`'s, every pad (`kMainMidiCcs`).
		for (uint8_t x = 0; x < kDisplayWidth; ++x) {
			for (uint8_t y = 0; y < kDisplayHeight; ++y) {
				const int16_t cc = kMainMidiCcs[y][x];
				expect(facts().midi_cc_at(x, y))
				    .to_equal(cc == kNoCc ? std::nullopt : std::optional<uint8_t>{static_cast<uint8_t>(cc)},
				              std::format("pad ({},{})", x, y));
			}
		}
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
				// The number a menu shows for the position (`plugin::knob_display_number`, main's
				// `View::calculateKnobPosForDisplay` for a param that is not a MIDI CC).
				const deluge::plugin::ParamInfo* info = params::paramInfoFor(runtime.kind, runtime.index);
				return deluge::plugin::knob_display_number(info != nullptr ? info->flags : deluge::plugin::ParamFlags{},
				                                           knob + kKnobPosOffset);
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
		// The lane's value as the model holds it: the kit clip's own unpatched set, which `main`'s editor reads under
		// affect-entire, at `main`'s UNPATCHED_LPF_FREQ, through `main`'s knob conversion plus the display's 64.
		auto* const clip = static_cast<InstrumentClip*>(getCurrentClip());
		UnpatchedParamSet* const unpatched = clip->paramManager.getUnpatchedParamSet();
		const int32_t value = deluge::project::base_value(unpatched->baselineOf(params::UNPATCHED_LPF_FREQ),
		                                                  *unpatched->docForParam(params::UNPATCHED_LPF_FREQ));
		const int32_t display = main_knob_of(value) + kKnobPosOffset;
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
			// Pan is pad (6,3) in both of `main`'s tables (`paramShortcutsForSounds`, `paramShortcutsForSongView`).
			const std::optional<bind::ShortcutPad> pad = bind::ShortcutPad{.x = 6, .y = 3};
			expect(text(facts().shortcut_of(owner, pan))).to_equal(text(pad), std::string{name_of(kind)});
			expect(text(view_shortcut())).to_equal(text(pad), std::string{name_of(kind)});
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
		deluge::gui::shell_host::set_mod_region(static_cast<uint32_t>(5 * zoom), static_cast<uint32_t>(zoom));
		// `getAutomationParameterKnobPos` takes the value there to its knob position through
		// `ParamCollection::paramValueToKnobPos`, (value + 2^24) >> 25: 2^29 is 16, -2^29 is -16.
		expect(facts().shown_knob(*address)).to_equal(std::optional<int32_t>{16});
		expect(facts().knob_at(*address, 5 * zoom)).to_equal(std::optional<int32_t>{16});
		// The clip's start reads the low write: a screen reading there would show -16.
		expect(facts().knob_at(*address, 0)).to_equal(std::optional<int32_t>{-16});
		deluge::gui::shell_host::set_mod_region();
	});

	// `main`'s `TimelineView::getPosFromSquare` in the triplets view, with a zoom of 48 under a triplets level of 96: a
	// square is 64 ticks, every fourth triplet undefined, so the squares start at 0, 64, 128, 192, 256, (288), 288, 352,
	// 416, 480, 544, (576), 576, 640, 704, 768, the bracketed ones undefined (`isSquareDefined`). A column reads its
	// value at its middle, its start plus half its width (`getMiddlePosFromSquare`), the width cut at the clip's end
	// (`getSquareWidth`): on the rig's 384-tick clip 32, 96, 160, 224, 272, -, 320, 368, and nothing from square 8 on,
	// past the clip.
	it("answers an automated lane's columns in the triplets view where main's squares fall", _ {
		ViewRun run{K::SYNTH};
		const bind::LaneOwner owner = owner_in(K::SYNTH);
		const project::ParamAddress address = project::ParamAddress::of(owner.owner, *lpf_in(K::SYNTH), owner.clip_id);
		expect(getCurrentClip()->loopLength()).to_equal(384, "the rig's synth clip");
		deluge::edits::Context ctx{*currentSong, currentSong->project};
		using Resolve = deluge::edits::SetParamValue::Resolve;
		deluge::edits::SetParamValue low{address, -(1 << 29), 0, 192, Resolve::EXACT};
		deluge::edits::SetParamValue high{address, 1 << 29, 192, 192, Resolve::EXACT};
		(void)deluge::edits::apply(ctx, low);
		(void)deluge::edits::apply(ctx, high);
		const std::optional<bind::LaneFacts> lane =
		    facts().lane(address, {.x_scroll = 0, .x_zoom = 48, .triplets_on = true, .triplets_level = 96});
		expect(lane.has_value()).to_be_true();
		if (!lane) {
			return;
		}
		expect(lane->automated).to_be_true();
		// Low is knob -16, display 48; high is knob 16, display 80 (`ParamCollection::paramValueToKnobPos`).
		const std::array<std::optional<int32_t>, bind::kLaneColumns> expected{
		    48, 48, 48, 80, 80, std::nullopt, 80, 80, std::nullopt, std::nullopt, std::nullopt, std::nullopt,
		    std::nullopt, std::nullopt, std::nullopt, std::nullopt};
		for (size_t x = 0; x < expected.size(); ++x) {
			const std::optional<int32_t> shown =
			    lane->columns[x] ? std::optional{lane->columns[x]->display} : std::nullopt;
			expect(shown).to_equal(expected[x], std::format("column {}", x));
		}
		expect(facts().knob_at(address, 100)).to_equal(std::optional<int32_t>{-16});
		expect(facts().knob_at(address, 200)).to_equal(std::optional<int32_t>{16});
	});

	it("lights AFFECT ENTIRE from the clip's own affect-entire, an audio clip always", _ {
		// `main`'s `View::setModLedStates`: `uiContextType == INSTRUMENT_CLIP ? affectEntire : true`. A clip of a
		// non-kit instrument holds affect-entire on (`InstrumentClip::setAudioInstrument`'s `newInstrument->type !=
		// OutputType::KIT`); the fixture's kit clip holds it off, its affect-entire twin on.
		const std::array<std::pair<K, bool>, 6> lit_in{{
		    {K::SYNTH, true},
		    {K::KIT, false},
		    {K::KIT_AFFECT_ENTIRE, true},
		    {K::MIDI, true},
		    {K::CV, true},
		    {K::AUDIO, true},
		}};
		for (const auto& [kind, lit] : lit_in) {
			ViewRun run{kind};
			const Clip* const clip = getCurrentClip();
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
