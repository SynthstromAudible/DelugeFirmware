/// @file
/// @brief The host's `AutomationFacts` and `AutomationSelection`: the automation view's reads by address over the
///        current song, and its param selection through the menu glue's.
///
/// A lane is read as the view reads it: by its address exactly (never the take the arrangement records into), a MIDI
/// CC or expression lane made where missing, and each column's value at the column's middle. The lane's stored word
/// (Q31, Q30 for a cable's depth) is converted here, through the param's knob mapping, to the display
/// position the port answers (an integer, the knob position plus 64). Nothing on the column reads divides: the window's
/// positions are sums and shifts, and a triplets view's divides through the FPU (`base::divide`).

#include "gui/ui/shell_host/automation_facts.h"
#include "gui/ui/root_knobs.h"
#include "gui/ui/shell_host/arrangement_rows.h"
#include "gui/ui/shell_host/knob_focus.h"
#include "gui/ui/shell_runtime.h"
#include "gui/views/automation_root.h"

#include "gui/ui/shell_host/automation_lanes.h"

#include "definitions_cxx.hpp"
#include "gui/ui/shell_guest_services.h"
#include "gui/ui/ui.h"
#include "gui/ui_timer_manager.h"
#include "gui/views/arranger_root.h"
#include "hid/led/indicator_leds.h"
#include "host/chains/params.h"
#include "instruments/classic/cables.h"
#include "instruments/classic/engine_params.h"
#include "instruments/classic/params.h"
#include "model/clip/clip.h"
#include "model/clip/instrument_clip.h"
#include "model/control_write.h"
#include "model/drum/drum.h"
#include "model/fx/effects_owner.h"
#include "model/fx/song_stutter.h"
#include "model/instrument/kit.h"
#include "model/instrument/midi_instrument.h"
#include "model/instrument/non_audio_instrument.h"
#include "model/lane_owner.h"
#include "model/output.h"
#include "model/project_bridge/lane_target.h"
#include "model/project_bridge/param_ids.h"
#include "model/project_bridge/param_stack.h"
#include "model/song/song.h"
#include "modulation/automation/auto_param.h"
#include "modulation/params/param.h"
#include "modulation/params/param_behaviour.h"
#include "modulation/params/param_targets.h"
#include "modulation/patch/patch_cable.h"
#include "modulation/patch/patch_cable_set.h"
#include "playback/playback_handler.h"
#include "plugin/types/param_mapping.h"
#include "processing/audio_output.h"
#include "processing/players/playing_value.h"
#include "processing/sound/sound.h"
#include "project/clip_address.h"
#include "project/owner_plugin.h"
#include "project/param_address.h"
#include "project/topology/ids.h"
#include "synth/modulation/cable.h"
#include "ui/controls/knob_focus.h"
#include "ui/controls/knob_math.h"
#include "ui/scenes/bind/param_facts.h"
#include "ui/scenes/bind/ports/automation_facts.h"
#include "ui/scenes/bind/ports/automation_types.h"
#include "ui/scenes/bind/ports/root_views.h"
#include "ui/widgets/core/led_frame.h"
#include "util/functions.h"
#include "util/menu_entry.h"
#include "util/sound_menu_open.h"

#include <cstddef>
#include <etl/string.h>

#include "effects/state.h"
#include "host/chains/params.h"
#include "model/edits/reversible_edit.h"
#include "plugin/types/param.h"
#include "project/clip_address.h"
#include "project/drum_type.h"
#include "project/param_address.h"
#include "project/param_automation.h"
#include "synth/modulation/patch_source.h"
#include "synth/types/limits.h"
#include "ui/scenes/bind/ports/automation_types.h"
#include "ui/scenes/bind/ports/root_views.h"
#include <algorithm>
#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <variant>
#include <vector>

namespace deluge::gui::shell_host::automation {

namespace {

namespace bind = deluge::ui::scenes::bind;
namespace params = deluge::modulation::params;
namespace classic = deluge::instruments::classic;
using bind::LaneOwner;
using bind::ParamSource;
using bind::ShortcutMark;
using project::OwnerId;
using project::OwnerPlugin;
using project::ParamAddress;
using project::ParamSpace;
using project::ParamTarget;

/// The CC a MIDI clip names expression dimension @p dimension by.
constexpr uint32_t cc_of_expression(uint32_t dimension) {
	switch (dimension) {
	case X_PITCH_BEND:
		return CC_NUMBER_PITCH_BEND;
	case Y_SLIDE_TIMBRE:
		return CC_NUMBER_Y_AXIS;
	default:
		return CC_NUMBER_AFTERTOUCH;
	}
}

/// The MIDI instrument whose clip @p owner names, or null.
::MIDIInstrument* midi_of(const OwnerId& owner) {
	::Clip* const clip = owner.kind == OwnerId::Kind::CLIP ? clip_of(owner, std::nullopt) : nullptr;
	return clip != nullptr && clip->output != nullptr && clip->output->type == OutputType::MIDI_OUT
	           ? static_cast<::MIDIInstrument*>(clip->output)
	           : nullptr;
}

/// The address of @p owner itself, naming no param.
ParamAddress owner_address(const LaneOwner& owner) {
	return ParamAddress{.owner = owner.owner, .clip_id = owner.clip_id};
}

/// @p owner's lane for @p target.
ParamAddress address_on(const LaneOwner& owner, ParamTarget target) {
	return ParamAddress::of(owner.owner, target, owner.clip_id);
}

/// The lane @p address names, as the view reads it; none for a param the owner does not hold.
std::optional<bridge::LaneTarget> lane_of(const ParamAddress& address) {
	if (currentSong == nullptr) {
		return std::nullopt;
	}
	return lane_shown(lane_address(address));
}

/// Whether @p address is a cable its sound does not hold yet, which the view offers as an unautomated depth of zero.
bool awaits_cable(const ParamAddress& address) {
	return currentSong != nullptr && address.space == ParamSpace::ENGINE && classic::is_cable_depth(address.id)
	       && plugin_of(address) == OwnerPlugin::INSTRUMENT
	       && bridge::sound_lane_exact(*currentSong, address).has_value();
}

/// The knob position a cable not held yet reads: a depth of zero.
constexpr int32_t kAbsentCableKnob = plugin::to_knob(plugin::MappingKind::CableDepth, 0);

/// The knob position a MIDI CC its clip does not hold yet reads: the word zero a made CC starts at.
constexpr int32_t kAbsentCcKnob = plugin::to_knob(plugin::MappingKind::Standard, 0);

/// The knob position @p address reads while its owner does not hold its lane yet and an edit's write would make it
/// (a cable, a MIDI clip's CC, an expression lane whose set is not made yet): unautomated at its starting value. None
/// for a lane no write makes.
std::optional<int32_t> absent_knob(const ParamAddress& address) {
	if (awaits_cable(address)) {
		return kAbsentCableKnob;
	}
	const ParamAddress at = lane_address(address);
	if (cc_to_make(at)) {
		return kAbsentCcKnob;
	}
	if (currentSong != nullptr && bridge::expression_set_missing(*currentSong, at)) {
		// Pitch bend swings both ways around its word zero; Y and aftertouch use only the non-negative words.
		return plugin::to_knob(
		    at.id.value == X_PITCH_BEND ? plugin::MappingKind::Standard : plugin::MappingKind::Unipolar, 0);
	}
	return std::nullopt;
}

/// Whether @p lane holds automation.
bool automated(const bridge::LaneTarget& lane) {
	const project::DocAutoParam* const doc = bridge::doc_of(lane);
	return doc != nullptr && lane.auto_param->isAutomated(*doc);
}

/// @p lane's knob position at @p pos: its value there through the param's knob mapping.
int32_t knob_of(const bridge::LaneTarget& lane, int32_t pos) {
	return params::knob_pos_for(lane.kind, lane.param_id, players::valuePossiblyAtPos(lane, pos));
}

/// Whether @p lane's param shows its middle, so a gold turn across it stops there: the stutter rate's as its owner's
/// stutter has it, every other param's as its table row says (as main's `View::potentiallyMakeItHarderToTurnKnob`
/// asks).
bool shows_middle(const bridge::LaneTarget& lane) {
	if (params::detent_follows_stutter(lane.kind, lane.param_id)) {
		const std::optional<model::EffectsOwner> fx = model::effects_owner_of(lane.owner);
		return fx.has_value()
		       && model::stutterRateIndicatesMiddle(fx->effects().stutter, isUIModeActive(UI_MODE_STUTTERING));
	}
	return params::indicates_middle(lane.kind, lane.param_id);
}

/// The sound @p owner's params are a sound's of: a synth, or a kit row's sound drum; null for any other owner.
::Sound* sound_of(const LaneOwner& owner) {
	if (currentSong == nullptr) {
		return nullptr;
	}
	if (owner.source == ParamSource::Sound) {
		::Output* const output = currentSong->outputForId(owner.owner.id);
		return output != nullptr && output->type == OutputType::SYNTH ? &model::sound_of(model::owner_of(*output))
		                                                              : nullptr;
	}
	if (owner.source == ParamSource::KitRow && owner.owner.kind == OwnerId::Kind::DRUM) {
		::Drum* const drum = currentSong->drumForId(owner.owner.id);
		return drum != nullptr && drum->type == DrumType::SOUND ? &model::sound_of(model::owner_of(*drum)) : nullptr;
	}
	return nullptr;
}

/// What @p sound's automation offers in @p target's place: an engine param as the sound's synth mode plays it, none
/// for a parked engine's.
std::optional<ParamTarget> offered(const ::Sound& sound, ParamTarget target) {
	if (target.space != ParamSpace::ENGINE) {
		return target;
	}
	const std::optional<plugin::ParamId> playing = classic::playing_target(sound.getSynthMode(), target.id);
	return playing ? std::optional{ParamTarget{.space = target.space, .id = *playing}} : std::nullopt;
}

/// A kit row's portamento, which its automation leaves out.
constexpr ParamTarget kPortamento = project::engine_target(classic::param::kPortamento.value);

/// The song's own params the arrangement leaves out of its overview: pitch adjust, the sidechain's shape and volume.
constexpr bool song_overview_excludes(ParamTarget target) {
	namespace gp = deluge::host::chains::param;
	return target.space == ParamSpace::ARP || target == project::engine_target(gp::kPitchAdjust.value)
	       || target == project::engine_target(gp::kCompressorShape.value)
	       || target == project::engine_target(gp::kSidechainCompressorVolume.value);
}

/// The song's own params its select walk leaves out: the overview's, and the compressor's threshold.
constexpr bool song_walk_excludes(ParamTarget target) {
	namespace gp = deluge::host::chains::param;
	return song_overview_excludes(target) || target == project::engine_target(gp::kCompressorThreshold.value);
}

/// `main`'s MIDI overview: the grid in CC order, the bottom row's last pad Z (aftertouch), Y and pitch bend on the
/// top row's last two.
std::optional<uint8_t> midi_cc_on(uint8_t x, uint8_t y) {
	if (x == 14 && y == 7) {
		return CC_NUMBER_PITCH_BEND;
	}
	if (x == 15 && y == 7) {
		return CC_NUMBER_Y_AXIS;
	}
	if (x == 15 && y == 0) {
		return CC_NUMBER_AFTERTOUCH;
	}
	const uint32_t cc = (uint32_t{y} * bind::kLaneColumns) + x - (y > 0 ? 1 : 0);
	return cc < static_cast<uint32_t>(kNumRealCCNumbers) ? std::optional{static_cast<uint8_t>(cc)} : std::nullopt;
}

/// The param on pad (@p x, @p y) for @p owner, as the overview reads it and a press selects it.
std::optional<ParamTarget> pad_param(const LaneOwner& owner, uint8_t x, uint8_t y) {
	switch (owner.source) {
	case ParamSource::Sound:
	case ParamSource::KitRow: {
		const ::Sound* const sound = sound_of(owner);
		if (sound == nullptr) {
			return std::nullopt;
		}
		if (const std::optional<ParamTarget>& cell = params::kSoundParamShortcuts[x][y]) {
			if (owner.source == ParamSource::KitRow && *cell == kPortamento) {
				return std::nullopt;
			}
			return offered(*sound, *cell);
		}
		return params::expressionShortcut(x, y);
	}
	case ParamSource::KitAffectEntire:
	case ParamSource::AudioClip:
	case ParamSource::Song: {
		const std::optional<ParamTarget>& cell = params::kGlobalParamShortcuts[x][y];
		if (!cell || (owner.source == ParamSource::Song && song_overview_excludes(*cell))
		    || (owner.source == ParamSource::AudioClip && cell->space == ParamSpace::ARP)) {
			return std::nullopt;
		}
		return cell;
	}
	case ParamSource::Midi:
		if (const std::optional<uint8_t> cc = midi_cc_on(x, y)) {
			return project::midi_cc_param(*cc).target;
		}
		return std::nullopt;
	case ParamSource::Cv:
		return params::expressionShortcut(x, y);
	}
	return std::nullopt;
}

/// The cables @p sound's owner holds, each as its depth's target, a cable onto a parked engine's param left out. They
/// come in the compiled set's order, as main's view scrolls them, not the model's edit order.
std::vector<ParamTarget> cables_of(const LaneOwner& owner, const ::Sound& sound) {
	std::vector<ParamTarget> out;
	const std::optional<bridge::SoundCables> cables =
	    currentSong != nullptr ? bridge::sound_cables_at(*currentSong, owner_address(owner)) : std::nullopt;
	if (!cables) {
		return out;
	}
	const ::PatchCableSet* const set = cables->set;
	for (int32_t i = 0; i < set->numPatchCables; ++i) {
		const ::PatchCable& cable = set->patchCables[i];
		const ParamTarget destination =
		    project::engine_target(classic::flat_param_id(cable.destination.param_index()).value);
		if (!offered(sound, destination)) {
			continue;
		}
		out.push_back(project::engine_target(classic::cable_depth_of(cable.from, cable.destination).value));
	}
	return out;
}

class HostAutomationFacts final : public bind::AutomationFacts {
public:
	[[nodiscard]] std::optional<bind::LaneFacts> lane(const ParamAddress& address,
	                                                  bind::LaneWindow window) const override {
		const std::optional<bridge::LaneTarget> lane = lane_of(address);
		const std::optional<int32_t> absent = lane ? std::nullopt : absent_knob(address);
		if (!lane && !absent) {
			return std::nullopt;
		}
		// A MIDI clip's pitch bend is its expression lane, which swings both ways.
		const project::PluginParam param{.plugin = plugin_of(address), .target = lane_address(address).target()};
		bind::LaneFacts out{
		    .shape = bind::is_cable(param)     ? bind::LaneShape::CableDepth
		             : bind::is_bipolar(param) ? bind::LaneShape::Bipolar
		                                       : bind::LaneShape::Unipolar,
		    .automated = lane && automated(*lane),
		    .midi_range = midi_of(address.owner) != nullptr,
		    .effective_length = effective_length(address, lane),
		    // A MIDI CC's own lane stops a turn at 127; its pitch bend, Y and aftertouch are expression lanes.
		    .knob_max = lane_address(address).space == ParamSpace::MIDI_CC ? 63 : 64,
		    .held = lane.has_value(),
		    // A cable its sound does not hold yet is still a cable: it shows its middle.
		    .shows_middle = lane ? shows_middle(*lane) : bind::is_cable(param),
		};
		const Columns columns = Columns::over(window);
		for (size_t x = 0; x < bind::kLaneColumns; ++x) {
			const auto square = static_cast<int32_t>(x);
			const int32_t start = columns.pos(square);
			// The column's value at its middle: what a single pad there reads and writes.
			const int32_t middle = bind::column_middle(start, columns.width(square, out.effective_length));
			const int32_t knob = lane ? knob_of(*lane, middle) : *absent;
			const bool defined = start < out.effective_length && columns.defined(square);
			(defined ? out.columns : out.under_grey)[x] = bind::LaneColumn{.display = knob + kKnobOffset};
		}
		return out;
	}

	[[nodiscard]] std::optional<int32_t> knob_at(const ParamAddress& address, int32_t pos) const override {
		if (const std::optional<bridge::LaneTarget> lane = lane_of(address)) {
			return knob_of(*lane, pos);
		}
		return absent_knob(address);
	}

	[[nodiscard]] std::optional<int32_t> shown_knob(const ParamAddress& address) const override {
		// The value the lane plays now while the song plays, else its value at the knobs' region.
		return knob_at(address, static_cast<int32_t>(deluge::gui::shell_host::mod_pos()));
	}

	[[nodiscard]] std::optional<int32_t> control_knob(const ParamAddress& address) const override {
		const std::optional<bridge::LaneTarget> lane = lane_of(address);
		const std::optional<int32_t> value =
		    lane ? deluge::model::control_value(*currentSong, lane_address(address), {}) : std::nullopt;
		if (!value) {
			return absent_knob(address);
		}
		return params::knob_pos_for(lane->kind, lane->param_id, *value);
	}

	[[nodiscard]] std::optional<int32_t> followed_knob(const ParamAddress& address) const override {
		const std::optional<bridge::LaneTarget> lane = lane_of(address);
		const std::optional<int32_t> value =
		    lane ? deluge::model::control_value(*currentSong, lane_address(address), {.follows_playing = true})
		         : std::nullopt;
		if (!value) {
			return absent_knob(address);
		}
		return params::knob_pos_for(lane->kind, lane->param_id, *value);
	}

	[[nodiscard]] std::optional<bind::ShortcutPad> selected_shortcut(const LaneOwner& owner) const override {
		if (currentSong == nullptr) {
			return std::nullopt;
		}
		int32_t x = kNoSelection;
		int32_t y = kNoSelection;
		if (owner.source == ParamSource::Song) {
			x = currentSong->lastSelectedParamShortcutX;
			y = currentSong->lastSelectedParamShortcutY;
		}
		else if (const ::Clip* const clip = clip_of(owner)) {
			x = clip->lastSelectedParamShortcutX;
			y = clip->lastSelectedParamShortcutY;
		}
		if (x < 0 || y < 0 || x >= static_cast<int32_t>(bind::kLaneColumns)
		    || y >= static_cast<int32_t>(bind::kShortcutRows)) {
			return std::nullopt;
		}
		return bind::ShortcutPad{.x = static_cast<uint8_t>(x), .y = static_cast<uint8_t>(y)};
	}

	[[nodiscard]] bind::TimelineLimits timeline_limits(std::optional<project::ClipAddress> clip) const override {
		if (currentSong == nullptr) {
			return {};
		}
		::Clip* const at = clip ? currentSong->clipForId(clip->clip_id) : currentSong->getCurrentClip();
		if (at == nullptr) {
			return {};
		}
		return {.max_length = static_cast<uint32_t>(at->getMaxLength()),
		        .max_zoom = static_cast<uint32_t>(at->getMaxZoom()),
		        .loop_length = static_cast<uint32_t>(at->loopLength())};
	}

	[[nodiscard]] bind::ShortcutMarks overview(const LaneOwner& owner) const override {
		bind::ShortcutMarks marks{};
		for (uint8_t x = 0; x < bind::kLaneColumns; ++x) {
			for (uint8_t y = 0; y < bind::kShortcutRows; ++y) {
				const std::optional<ParamTarget> target = pad_param(owner, x, y);
				if (!target) {
					continue;
				}
				const ParamAddress address = address_on(owner, *target);
				if (const std::optional<bridge::LaneTarget> lane = lane_of(address)) {
					marks[x][y] = automated(*lane) ? ShortcutMark::Automated : ShortcutMark::Present;
				}
				else if (absent_knob(address)) {
					marks[x][y] = ShortcutMark::Present;
				}
			}
		}
		return marks;
	}

	[[nodiscard]] std::optional<uint8_t> midi_cc_at(uint8_t x, uint8_t y) const override { return midi_cc_on(x, y); }

	[[nodiscard]] std::optional<ParamTarget> param_at(const LaneOwner& owner, uint8_t x, uint8_t y) const override {
		return pad_param(owner, x, y);
	}

	[[nodiscard]] std::optional<bind::ShortcutPad> shortcut_of(const LaneOwner& owner,
	                                                           ParamTarget target) const override {
		if (bind::is_cable({.plugin = owner.plugin, .target = target})) {
			return std::nullopt;
		}
		const ::Sound* const sound = sound_of(owner);
		for (uint8_t x = 0; x < bind::kLaneColumns; ++x) {
			for (uint8_t y = 0; y < bind::kShortcutRows; ++y) {
				if (shortcut_names(owner, sound, x, y, target)) {
					return bind::ShortcutPad{.x = x, .y = y};
				}
			}
		}
		return std::nullopt;
	}

	[[nodiscard]] std::vector<ParamTarget> walk(const LaneOwner& owner) const override {
		std::vector<ParamTarget> out;
		switch (owner.source) {
		case ParamSource::Sound:
		case ParamSource::KitRow: {
			const ::Sound* const sound = sound_of(owner);
			if (sound == nullptr) {
				break;
			}
			for (const ParamTarget& target : params::kSoundParamsForAutomation) {
				if (owner.source == ParamSource::KitRow && target == kPortamento) {
					continue;
				}
				if (const std::optional<ParamTarget> playing = offered(*sound, target)) {
					out.push_back(*playing);
				}
			}
			const std::vector<ParamTarget> cables = cables_of(owner, *sound);
			out.insert(out.end(), cables.begin(), cables.end());
			break;
		}
		case ParamSource::KitAffectEntire:
		case ParamSource::AudioClip:
		case ParamSource::Song:
			for (const ParamTarget& target : params::kGlobalParamsForAutomation) {
				if ((owner.source == ParamSource::Song && song_walk_excludes(target))
				    || (owner.source == ParamSource::AudioClip && target.space == ParamSpace::ARP)) {
					continue;
				}
				out.push_back(target);
			}
			break;
		case ParamSource::Midi:
			if (::MIDIInstrument* const midi = midi_of(owner.owner)) {
				// The CCs the instrument offers, from the overview's entry on a right turn round to it again.
				const int32_t first = midi->getNextSelectableCC(kNumCCExpression - 1, 1);
				int32_t cc = first;
				do {
					out.push_back(project::midi_cc_param(cc).target);
					cc = midi->getNextSelectableCC(cc, 1);
				} while (cc != first && std::ssize(out) < kNumCCExpression);
			}
			break;
		case ParamSource::Cv:
			for (uint32_t dimension = 0; dimension < kNumExpressionDimensions; ++dimension) {
				out.push_back({.space = ParamSpace::EXPRESSION, .id = plugin::ParamId{dimension}});
			}
			break;
		}
		return out;
	}

	[[nodiscard]] bool affect_entire(std::optional<project::ClipAddress> clip) const override {
		if (currentSong == nullptr) {
			return false;
		}
		const ::Clip* const at = clip ? currentSong->clipForId(clip->clip_id) : currentSong->getCurrentClip();
		if (at == nullptr) {
			return false;
		}
		return at->type != ClipType::INSTRUMENT || static_cast<const ::InstrumentClip*>(at)->affectEntire;
	}

	[[nodiscard]] LaneOwner owner_of(std::optional<project::ClipAddress> clip, bool arrangement) const override {
		if (arrangement || currentSong == nullptr) {
			return {.owner = OwnerId::song(), .plugin = OwnerPlugin::GLOBAL_EFFECTABLE, .source = ParamSource::Song};
		}
		::Clip* const at = clip ? currentSong->clipForId(clip->clip_id) : currentSong->getCurrentClip();
		if (at == nullptr || at->output == nullptr) {
			return {.owner = OwnerId::song(), .plugin = OwnerPlugin::GLOBAL_EFFECTABLE, .source = ParamSource::Song};
		}
		::Output& output = *at->output;
		if (at->type == ClipType::AUDIO) {
			return {.owner = OwnerId::clip(at->id()),
			        .plugin = OwnerPlugin::GLOBAL_EFFECTABLE,
			        .source = ParamSource::AudioClip};
		}
		switch (output.type) {
		case OutputType::MIDI_OUT:
			return {.owner = OwnerId::clip(at->id()), .source = ParamSource::Midi};
		case OutputType::CV:
			return {.owner = OwnerId::clip(at->id()), .source = ParamSource::Cv};
		default:
			break;
		}
		if (!output.id()) {
			// An output no song has adopted names no owner's lanes: an owner with no params here.
			return {.owner = OwnerId::clip(at->id()), .clip_id = at->id(), .source = ParamSource::KitRow};
		}
		const uint32_t output_id = *output.id();
		switch (output.type) {
		case OutputType::KIT: {
			if (affect_entire(*at)) {
				return {.owner = OwnerId::instrument(output_id),
				        .plugin = OwnerPlugin::GLOBAL_EFFECTABLE,
				        .clip_id = at->id(),
				        .source = ParamSource::KitAffectEntire};
			}
			const ::Drum* const drum = static_cast<::Kit&>(output).selected_drum();
			const std::optional<uint32_t> drum_id = drum != nullptr ? drum->id() : std::nullopt;
			return {.owner = drum_id ? OwnerId::drum(*drum_id) : OwnerId::instrument(output_id),
			        .clip_id = at->id(),
			        .source = ParamSource::KitRow};
		}
		default:
			return {.owner = OwnerId::instrument(output_id), .clip_id = at->id(), .source = ParamSource::Sound};
		}
	}

	[[nodiscard]] std::optional<ParamTarget> selected(const LaneOwner& owner) const override {
		if (currentSong == nullptr) {
			return std::nullopt;
		}
		if (owner.source == ParamSource::Song) {
			return currentSong->selectedParam ? std::optional{currentSong->selectedParam->target} : std::nullopt;
		}
		const ::Clip* const clip = clip_of(owner);
		return clip != nullptr && clip->selectedParam ? std::optional{clip->selectedParam->target} : std::nullopt;
	}

	[[nodiscard]] bind::ParamLabel label(const ParamAddress& address) const override {
		if (::MIDIInstrument* const midi = midi_of(address.owner)) {
			const uint32_t cc =
			    address.space == ParamSpace::EXPRESSION ? cc_of_expression(address.id.value) : address.id.value;
			return {.name = cc_text(*midi, static_cast<int32_t>(cc))};
		}
		const OwnerPlugin plugin = plugin_of(address);
		const std::optional<bridge::RuntimeParam> runtime = bridge::runtimeParamOf(plugin, address.target());
		if (!runtime) {
			return {};
		}
		const std::optional<model::EffectsOwner> owner = effects_of(address);
		const model::EffectsOwner* const effects = owner ? &*owner : nullptr;
		if (!bind::is_cable({.plugin = plugin, .target = address.target()})) {
			return {.name = params::getParamDisplayName(runtime->kind, runtime->index, effects)};
		}
		// The cable's source, the one furthest from the param; a range cable (onto another cable's depth) also
		// names the source of the innermost cable, the one onto the param.
		std::string name =
		    sourceToStringShort(synth::CableTarget{static_cast<uint32_t>(runtime->index)}.bottom_source());
		name += " -> ";
		std::optional<classic::CableRoute> route = classic::cable_route(address.id);
		if (route && classic::is_cable_depth(route->destination)) {
			while (const std::optional<classic::CableRoute> inner = classic::cable_route(route->destination)) {
				route = inner;
			}
			name += sourceToStringShort(route->source);
			name += " -> ";
		}
		name += params::getPatchedParamShortName(runtime->index, effects);
		return {.name = std::move(name)};
	}

	[[nodiscard]] bind::ValueText value_text(const ParamAddress& address, int32_t knob,
	                                         std::optional<int32_t> right_knob) const override {
		const bool midi = midi_of(address.owner) != nullptr;
		const plugin::ParamInfo* const info = bind::info_of({.plugin = plugin_of(address), .target = address.target()});
		const auto number = [&](int32_t k) {
			const int32_t display = k + kKnobOffset;
			return midi ? display
			            : plugin::knob_display_number(info != nullptr ? info->flags : plugin::ParamFlags{}, display);
		};
		if (right_knob) {
			return {.left = "L: " + std::to_string(number(knob)), .right = "R: " + std::to_string(number(*right_knob))};
		}
		return {.left = std::to_string(number(knob))};
	}

	[[nodiscard]] std::string cc_name(const LaneOwner& owner, uint8_t cc) const override {
		::MIDIInstrument* const midi = midi_of(owner.owner);
		return midi != nullptr ? cc_text(*midi, cc) : std::string{};
	}

	[[nodiscard]] std::string cc_label(const LaneOwner& owner, uint8_t cc) const override {
		::MIDIInstrument* const midi = midi_of(owner.owner);
		return midi != nullptr ? std::string{midi->getNameFromCC(cc)} : std::string{};
	}

private:
	/// Whether a kit clip's lanes are the kit's own: its affect-entire, or the kit's own effects menu over it.
	[[nodiscard]] static bool affect_entire(const ::Clip& clip) {
		if (gui::ui::soundMenuOpen()) {
			return gui::ui::menuKitGlobalFx();
		}
		return clip.type != ClipType::INSTRUMENT || static_cast<const ::InstrumentClip&>(clip).affectEntire;
	}

	/// @p midi's name for @p cc.
	[[nodiscard]] static std::string cc_text(::MIDIInstrument& midi, int32_t cc) {
		etl::string<30> text;
		(void)midi.appendCCName(text, cc);
		return {text.c_str()};
	}

	/// The effects @p address's owner answers for, which a param's name may read (its filter's mode), resolved with
	/// nothing made.
	[[nodiscard]] static std::optional<model::EffectsOwner> effects_of(const ParamAddress& address) {
		if (currentSong == nullptr) {
			return std::nullopt;
		}
		std::optional<bridge::LaneTarget> lane = lane_shown(lane_address(address));
		if (!lane) {
			lane = bridge::sound_lane_exact(*currentSong, address);
		}
		return lane ? model::effects_owner_of(lane->owner) : std::nullopt;
	}

	/// Whether pad (@p x, @p y) is @p target's shortcut for @p owner: the song's own params by the global grid, a
	/// MIDI clip's CCs by its CC grid, else the grid the owner's params are in (a sound's offered shortcuts, a kit's or
	/// an audio clip's global ones), arp params included; expression params by their own pads.
	[[nodiscard]] static bool shortcut_names(const LaneOwner& owner, const ::Sound* sound, uint8_t x, uint8_t y,
	                                         ParamTarget target) {
		const std::optional<ParamTarget>& global = params::kGlobalParamShortcuts[x][y];
		switch (owner.source) {
		case ParamSource::Song:
			// Every global pad, the overview's left-out ones included: a song param selected another way (the menu
			// over the arranger) blinks its pad, as main's getLastSelectedParamShortcut finds it.
			return target.space == ParamSpace::ENGINE && global == target;
		case ParamSource::Midi:
			return target.space == ParamSpace::MIDI_CC && midi_cc_on(x, y) == target.id.value;
		default:
			break;
		}
		if (target.space == ParamSpace::EXPRESSION) {
			return params::expressionShortcut(x, y) == target;
		}
		const std::optional<ParamTarget>& sound_cell = params::kSoundParamShortcuts[x][y];
		const std::optional<ParamTarget> offered_cell =
		    sound_cell && sound != nullptr ? offered(*sound, *sound_cell) : sound_cell;
		// An arp param, as every other, by the grid its owner's params are in: main's getLastSelectedParamShortcut
		// searches the global grid alone for a global owner.
		return owner.plugin == OwnerPlugin::INSTRUMENT ? offered_cell == target : global == target;
	}
};

class HostAutomationSelection final : public bind::AutomationSelection {
public:
	void select_param(const LaneOwner& owner, ParamTarget target, std::optional<bind::ShortcutPad> pad) override {
		// A MIDI clip names each lane by its CC, pitch bend, Y and aftertouch included, with the pad its overview
		// shows it on, as a press there selects it. A selection makes nothing: a lane is made by its first write.
		const bool midi = owner.source == ParamSource::Midi && target.space == ParamSpace::MIDI_CC;
		if (!midi) {
			automation_select_param({.plugin = owner.plugin, .target = target}, owner.source != ParamSource::Song);
		}
		else if (::Clip* const clip = clip_of(owner)) {
			clip->selectedParam = project::PluginParam{.plugin = owner.plugin, .target = target};
			clip->lastSelectedOutputType = clip->output->type;
			clip->lastSelectedPatchSource = PatchSource::None;
			clip->lastSelectedParamArrayPosition = 0;
			const std::optional<bind::ShortcutPad> shown = automation_facts().shortcut_of(owner, target);
			clip->lastSelectedParamShortcutX = shown ? shown->x : kNoSelection;
			clip->lastSelectedParamShortcutY = shown ? shown->y : kNoSelection;
			automation_follow_selection();
			automation_redraw_screen();
		}
		// The pad it was pressed on is its shortcut's, which blinks while it is selected.
		if (pad) {
			if (owner.source == ParamSource::Song && currentSong != nullptr) {
				currentSong->lastSelectedParamShortcutX = pad->x;
				currentSong->lastSelectedParamShortcutY = pad->y;
			}
			else if (::Clip* const clip = clip_of(owner)) {
				clip->lastSelectedParamShortcutX = pad->x;
				clip->lastSelectedParamShortcutY = pad->y;
			}
		}
		// The mod LEDs follow the selection, the CLIP LED's blink starting over, as every selection on `main` sets
		// them (its automation view's `handleParameterSelection`); the knobs' frame reads the editor the selection
		// leads to.
		deluge::gui::ui::refreshKnobsForRoot();
		deluge::gui::shell_host::rewrite_view_leds();
	}

	void cc_rename_asked() override {
		// `QwertyUI::opened`'s `blinkLed(BACK)` restarts the normal-rate blink for every LED blinking at that rate (the
		// CLIP LED among them, which the knobs blink on the shell); BACK itself is the editor's own. A refused rename
		// restarts it the same way, as the view's focus coming back sets its LEDs.
		uiTimerManager.unsetTimer(TimerName::UI_SPECIFIC);
		indicator_leds::ledBlinkState[0] = true;
		(void)indicator_leds::updateBlinkingLedStates(0);
		uiTimerManager.setTimer(TimerName::LED_BLINK, kInitialFlashTime);
		deluge::gui::ui::shellRuntime().shell().restart_blink(deluge::ui::widgets::core::BlinkRate::Normal,
		                                                      deluge::gui::ui::shellRuntime().nowMs());
	}

	void view_resumed() override {
		deluge::gui::ui::refreshKnobsForRoot();
		deluge::gui::shell_host::rewrite_view_leds();
	}

	void clear_param(const LaneOwner& owner) override {
		if (currentSong == nullptr) {
			return;
		}
		if (owner.source == ParamSource::Song) {
			currentSong->selectedParam.reset();
			currentSong->lastSelectedParamShortcutX = kNoSelection;
			currentSong->lastSelectedParamShortcutY = kNoSelection;
			currentSong->lastSelectedParamArrayPosition = 0;
		}
		else if (::Clip* const clip = clip_of(owner)) {
			clip->selectedParam.reset();
			clip->lastSelectedParamShortcutX = kNoSelection;
			clip->lastSelectedParamShortcutY = kNoSelection;
			clip->lastSelectedPatchSource = PatchSource::None;
			clip->lastSelectedParamArrayPosition = 0;
		}
		deluge::gui::ui::refreshKnobsForRoot();
		deluge::gui::ui::root_knobs::refresh_indicators();
		deluge::gui::shell_host::rewrite_view_leds();
	}

	void select_note_velocity(const LaneOwner& owner, bind::ShortcutPad pad) override {
		::Clip* const clip = clip_of(owner);
		if (clip == nullptr) {
			return;
		}
		clip->selectedParam.reset();
		clip->lastSelectedParamShortcutX = pad.x;
		clip->lastSelectedParamShortcutY = pad.y;
		clip->lastSelectedPatchSource = PatchSource::None;
		clip->lastSelectedParamArrayPosition = 0;
		deluge::gui::ui::refreshKnobsForRoot();
		deluge::gui::ui::root_knobs::refresh_indicators();
		deluge::gui::shell_host::rewrite_view_leds();
	}

	void point_knobs(const ParamAddress& address, int32_t pos) override {
		if (currentSong == nullptr || knobs_elsewhere(lane_address(address))) {
			return;
		}
		if (const std::optional<ParamAddress> owner =
		        ::deluge::ui::controls::knob_owner(deluge::gui::shell_host::knob_focus())) {
			(void)bridge::grabRegionAt(*currentSong, *owner, static_cast<uint32_t>(pos));
		}
		else if (knobs_on_cv_clip(clip_of(address.owner, address.clip_id))) {
			// The knobs on a CV clip hold no lane of their own: `main`'s `updateAutomationModPosition` grabs the clip's
			// own params, every expression lane of them.
			(void)bridge::grabRegionAt(*currentSong, ParamAddress{.owner = address.owner, .clip_id = address.clip_id},
			                           static_cast<uint32_t>(pos), bridge::GrabFrom::ANY_PARAMS);
		}
	}

	void show_knobs(const ParamAddress& address, int32_t left, int32_t right, bool unless_played) override {
		const ParamAddress at = lane_address(address);
		const std::optional<bridge::LaneTarget> lane =
		    currentSong != nullptr ? bridge::lane_at(*currentSong, at) : std::nullopt;
		// A lane the owner does not hold yet shows its starting value, as `main`'s rings do.
		const std::optional<int32_t> absent = lane ? std::nullopt : absent_knob(at);
		// Legacy's editor leaves the rings alone while the knobs act on another timeline than the lane's.
		if ((!lane && !absent) || knobs_elsewhere(at)) {
			return;
		}
		if (lane && unless_played && playbackHandler.isEitherClockActive() && !bridge::doc_of(*lane)->nodes().empty()) {
			return;
		}
		if (indicator_leds::isKnobIndicatorBlinking(0) || indicator_leds::isKnobIndicatorBlinking(1)) {
			return;
		}
		// A cable's depth swings both ways from zero: its ring is centred on 64.
		const bool cable = is_cable_lane(at);
		const auto level = [cable](int32_t knob) {
			const int32_t pos = knob + kKnobPosOffset;
			return static_cast<uint8_t>(cable ? ::deluge::ui::controls::fold_cable(pos) : pos);
		};
		const bool bipolar = lane ? deluge::modulation::params::isParamBipolar(lane->kind, lane->param_id)
		                          : bind::is_bipolar({.plugin = plugin_of(at), .target = at.target()});
		indicator_leds::setKnobIndicatorLevel(0, level(left), bipolar);
		indicator_leds::setKnobIndicatorLevel(1, level(right), bipolar);
	}
};

/// The arranger's frame routine for another root (`arrangerFrameUnderAnotherRoot`), which the automation view's
/// arrangement context runs each frame: the arranger scene's frame steps the shell's one `services::Follow`
/// (`shared_arrangement_follow`), the instance the arranger's own view steps, and the auditioned track's words as
/// main's `View::displayOutputName` finds them.
class HostAutomationArrangement final : public bind::AutomationArrangement {
public:
	void arrangement_frame() override {
		if (currentSong != nullptr) {
			arrangerFrameUnderAnotherRoot();
		}
	}

	[[nodiscard]] bind::TrackScreen track_screen(project::TrackId track) const override {
		::Output* const output = output_for(track);
		if (output == nullptr) {
			return {};
		}
		int32_t channel = 0;
		if (output->type == OutputType::MIDI_OUT || output->type == OutputType::CV) {
			channel = static_cast<NonAudioInstrument*>(output)->getChannel();
		}
		else if (output->type == OutputType::AUDIO) {
			channel = static_cast<int32_t>(static_cast<AudioOutput*>(output)->mode);
		}
		return {.type_text = getOutputTypeName(output->type, channel), .name = output_display_name(*output)};
	}

	[[nodiscard]] std::optional<project::TrackId> arranger_held_track() const override { return arrangerHeldTrack(); }

	[[nodiscard]] bool vu_meter_on() const override { return deluge::gui::shell_host::knob_focus().vu_meter; }

	void row_audition_changed(bool held) override { arrangerRowAuditionModeFollows(held); }

	[[nodiscard]] bool row_audition_held() const override { return arrangerRowAuditionModeHeld(); }
};

} // namespace

} // namespace deluge::gui::shell_host::automation

namespace deluge::gui::shell_host {

const deluge::ui::scenes::bind::AutomationFacts& automation_facts() {
	static constinit const automation::HostAutomationFacts facts;
	return facts;
}

deluge::ui::scenes::bind::AutomationSelection& automation_selection() {
	static constinit automation::HostAutomationSelection selection;
	return selection;
}

deluge::ui::scenes::bind::AutomationArrangement& automation_arrangement() {
	static constinit automation::HostAutomationArrangement arrangement;
	return arrangement;
}

} // namespace deluge::gui::shell_host
