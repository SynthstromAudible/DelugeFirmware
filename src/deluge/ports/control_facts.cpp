#include "ports/control_facts.h"
#include "model/project_bridge/lane_target.h"
#include "plugin/types/param.h"
#include "plugin/types/plugin_id.h"
#include "ports/knob_focus.h"
#include "ports/legacy_ui_modes.h"
#include "ports/view.h"
#include "processing/players/playing_value.h"

#include "definitions_cxx.hpp"
#include "instruments/classic/engine_params.h"
#include "io/midi/midi_engine.h"
#include "model/clip/instrument_clip.h"
#include "model/control_layer.h"
#include "model/control_write.h"
#include "model/drum/drum.h"
#include "model/instrument/kit.h"
#include "model/model_stack.h"
#include "model/output.h"
#include "model/project_bridge/param_stack.h"
#include "model/project_bridge/row_stack.h"
#include "model/project_bridge/slot_bridge.h"
#include "model/settings/runtime_feature_settings.h"
#include "model/song/song.h"
#include "modulation/automation/auto_param.h"
#include "playback/playback_handler.h"
#include "processing/sound/sound.h"
#include "processing/sound/sound_drum.h"
#include "processing/sound/sound_instrument.h"
#include "project/clip_address.h"
#include "project/controller_mapping.h"
#include "project/instrument_slot.h"
#include "project/param_address.h"
#include "project/param_automation.h"
#include "ui/controls/facts.h"
#include "ui/controls/takeover.h"
#include "ui/scenes/bind/knob_focus.h"
#include "ui/scenes/bind/ports/param_info.h"

#include "plugin/types/param.h"
#include "plugin/types/plugin_id.h"
#include "project/clip_address.h"
#include "project/controller_mapping.h"
#include "project/instrument_slot.h"
#include "project/param_address.h"
#include "ui/controls/takeover.h"
import std.compat;

namespace deluge::ports {
namespace {

/// A positional read's position with no region held: the playhead (`View::setModRegion`'s default).
constexpr uint32_t kAtPlayhead = 0xFFFFFFFF;

/// Whether a control at @p layer reads a scalar (the baseline or the clip value) that control_value() answers, rather
/// than what plays.
constexpr bool reads_scalar(deluge::model::ControlLayer layer) {
	return layer == deluge::model::ControlLayer::Baseline || layer == deluge::model::ControlLayer::ClipValue;
}

/// The knobs' reads, answered from the running app: params' live values, stutter, note tails, the playing outputs and
/// the params' rows.
class HostControlFacts final : public deluge::ui::controls::Facts {
public:
	[[nodiscard]] bool allows_note_tails(deluge::project::SlotAddress slot,
	                                     std::optional<deluge::project::ClipAddress> clip) const override;
	[[nodiscard]] std::optional<deluge::project::ParamAddress>
	playing_address(const deluge::project::ParamAddress& address) const override;
	[[nodiscard]] std::optional<int32_t> param_value(const deluge::project::ParamAddress& address) const override;
	[[nodiscard]] bool param_automated(const deluge::project::ParamAddress& address) const override;
	[[nodiscard]] std::optional<int32_t> clip_param_value(const deluge::project::ParamAddress& address,
	                                                      std::optional<uint32_t> pos) const override;
	[[nodiscard]] std::optional<int32_t> param_value_at(const deluge::project::ParamAddress& address,
	                                                    uint32_t pos) const override {
		if (currentSong == nullptr) {
			return std::nullopt;
		}
		// A read at a held region's position is the region's (its automation there); at the playhead (legacy's
		// 0xFFFFFFFF, the mod knobs' read with no region held) the control's
		const deluge::model::ControlContext context{.pad_selected = pos != kAtPlayhead};
		if (reads_scalar(deluge::model::control_layer(*currentSong, address, context))) {
			return deluge::model::control_value(*currentSong, address, context);
		}
		return deluge::bridge::paramValueAt(*currentSong, address, pos);
	}
	[[nodiscard]] std::optional<int32_t> param_value_shown(const deluge::project::ParamAddress& address,
	                                                       uint32_t pos) const override {
		if (currentSong == nullptr || pos != kAtPlayhead) {
			return param_value_at(address, pos);
		}
		// #5425's view: a stopped knob shows the value a turn edits; a playing one the value its automation plays
		if (reads_scalar(deluge::model::control_layer(*currentSong, address, {}))) {
			return deluge::model::control_value(*currentSong, address, {.follows_playing = true});
		}
		return deluge::bridge::paramValueAt(*currentSong, address, pos);
	}
	[[nodiscard]] bool stutter_active() const override {
		return currentSong != nullptr && currentSong->live.stutter.active();
	}
	[[nodiscard]] std::optional<uint8_t> compressor_meter() const override {
		// `potentiallyUpdateCompressorLEDs` meters only with
		// `currentUIMode == UI_MODE_NONE` (`origin/main:src/deluge/gui/ui/ui.h`): a record count-in or a running stem
		// export held that mode too.
		if (currentSong == nullptr || !deluge::ports::view::none_held() || deluge::gui::ui::engine_mode_active()) {
			return std::nullopt;
		}
		return currentSong->live.master_channel.core().compressor().dsp().gain_reduction();
	}
	[[nodiscard]] bool alt_delay() const override {
		return runtimeFeatureSettings.isOn(RuntimeFeatureSettingType::AltGoldenKnobDelayParams);
	}
	[[nodiscard]] std::span<const deluge::ui::controls::PlayingOutput> playing_outputs() const override;
	[[nodiscard]] std::span<const deluge::ui::controls::KitRow> sound_rows(uint32_t clip_id) const override;
	[[nodiscard]] const plugin::ParamInfo* param_info(plugin::PluginId plugin,
	                                                  const project::ParamTarget& target) const override {
		return deluge::ui::scenes::bind::deluge_param_info(plugin, target);
	}
	[[nodiscard]] deluge::ui::controls::TakeoverInputs takeover_inputs(bool cable_relative) const override {
		return {.mode = static_cast<deluge::ui::controls::TakeoverMode>(midiEngine.midiTakeover),
		        .cable_relative = cable_relative,
		        .recording = playbackHandler.isEitherClockActive() && playbackHandler.recording != RecordingMode::OFF};
	}
	[[nodiscard]] std::optional<std::pair<int32_t, int32_t>>
	step_region(std::optional<uint32_t> clip_id) const override {
		const ::Clip* clip = clip_id && currentSong != nullptr ? currentSong->clipForId(*clip_id) : nullptr;
		if (clip == nullptr || !deluge::ports::step_edit_region_holds(*clip)) {
			return std::nullopt;
		}
		return std::pair{static_cast<int32_t>(deluge::ports::mod_pos()),
		                 static_cast<int32_t>(deluge::ports::mod_length())};
	}

private:
	/// What playing_outputs() and sound_rows() answer, rebuilt by each call.
	mutable std::vector<deluge::ui::controls::PlayingOutput> outputs_;
	mutable std::vector<deluge::ui::controls::KitRow> rows_;
};

bool HostControlFacts::allows_note_tails(deluge::project::SlotAddress slot,
                                         std::optional<deluge::project::ClipAddress> clip) const {
	::Sound* sound = currentSong != nullptr ? deluge::bridge::soundAt(*currentSong, slot) : nullptr;
	if (sound == nullptr) {
		return true;
	}
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
	if (slot.kind == deluge::project::SlotAddress::Kind::DRUM) {
		// As the drum's row in its kit's clip plays it (bridge::lane_clip).
		auto* drum = static_cast<SoundDrum*>(sound);
		ModelStackWithThreeMainThings* stack =
		    drum->kit != nullptr && drum->lane()
		        ? deluge::bridge::drum_stack_at(memory, *currentSong, *drum->kit,
		                                        deluge::bridge::lane_clip(*currentSong, *drum->kit), *drum->lane())
		        : nullptr;
		if (stack == nullptr || stack->paramManager == nullptr) {
			return true;
		}
		return drum->allowNoteTails(stack->addSoundFlags(), /*disregardSampleLoop=*/true);
	}
	// A synth's tails read the envelopes in a clip's params: the turn's, as `View::modEncoderAction` asks, or else the
	// clip its output plays.
	if (!clip) {
		auto* instrument = static_cast<::SoundInstrument*>(sound);
		const ::Clip* active = currentSong->getClipWithOutput(instrument, true);
		if (active == nullptr) {
			active = currentSong->getClipWithOutput(instrument);
		}
		if (active == nullptr) {
			return true;
		}
		clip = deluge::project::ClipAddress{active->id()};
	}
	const deluge::ui::scenes::bind::KnobFocus focus{
	    .owner = deluge::ui::scenes::bind::SoundFocus{.slot = slot, .clip = clip}};
	// The sound's flags are read off its engine stack (sound setup, a2c3c).
	const std::optional<deluge::bridge::LaneTarget> owner = deluge::bridge::knobLaneAt(*currentSong, focus);
	return !owner || sound->allowNoteTails(deluge::bridge::owner_stack_of(*owner, memory)->addSoundFlags());
}

std::optional<deluge::project::ParamAddress>
HostControlFacts::playing_address(const deluge::project::ParamAddress& address) const {
	using deluge::project::OwnerId;
	using deluge::project::SlotAddress;
	if (currentSong == nullptr || address.space != deluge::project::ParamSpace::ENGINE
	    || (address.owner.kind != OwnerId::Kind::INSTRUMENT && address.owner.kind != OwnerId::Kind::DRUM)) {
		return address;
	}
	const SlotAddress slot{address.owner.kind == OwnerId::Kind::DRUM ? SlotAddress::Kind::DRUM
	                                                                 : SlotAddress::Kind::OUTPUT,
	                       address.owner.id};
	const ::Sound* sound = deluge::bridge::soundAt(*currentSong, slot);
	if (sound == nullptr) {
		return address; // a kit's or an audio track's own effects: no engine
	}
	const std::optional<plugin::ParamId> playing =
	    deluge::instruments::classic::playing_target(sound->getSynthMode(), address.id);
	if (!playing) {
		return std::nullopt;
	}
	deluge::project::ParamAddress out = address;
	out.id = *playing;
	return out;
}

std::optional<int32_t> HostControlFacts::param_value(const deluge::project::ParamAddress& address) const {
	if (currentSong == nullptr) {
		return std::nullopt;
	}
	return deluge::model::control_value(*currentSong, address, {});
}

bool HostControlFacts::param_automated(const deluge::project::ParamAddress& address) const {
	if (currentSong == nullptr) {
		return false;
	}
	const std::optional<deluge::bridge::LaneTarget> lane = deluge::bridge::lane_at(*currentSong, address);
	return lane && lane->auto_param != nullptr && !deluge::bridge::doc_of(*lane)->nodes().empty();
}

std::optional<int32_t> HostControlFacts::clip_param_value(const deluge::project::ParamAddress& address,
                                                          std::optional<uint32_t> pos) const {
	if (currentSong == nullptr) {
		return std::nullopt;
	}
	// A read at a position is a region's (MIDI Follow's while a step edit holds one): its automation there
	if (pos) {
		return deluge::model::control_value(*currentSong, address,
		                                    {.pad_selected = true, .region_pos = static_cast<int32_t>(*pos)});
	}
	// MIDI Follow's feedback (#5425's getValueForFollow): stopped the value a CC edits, playing what the automation
	// plays, so a controller follows the curve
	if (reads_scalar(deluge::model::control_layer(*currentSong, address, {}))) {
		return deluge::model::control_value(*currentSong, address, {.follows_playing = true});
	}
	// The clip's own lane, not a take's
	const std::optional<deluge::bridge::LaneTarget> lane = deluge::bridge::lane_at(*currentSong, address);
	if (!lane || lane->auto_param == nullptr) {
		return std::nullopt;
	}
	return deluge::players::shownValue(*currentSong, address);
}

std::span<const deluge::ui::controls::PlayingOutput> HostControlFacts::playing_outputs() const {
	using Kind = deluge::ui::controls::PlayingOutput::Kind;
	outputs_.clear();
	if (currentSong == nullptr) {
		return outputs_;
	}
	for (const ::Output* output = currentSong->live.media.first_output; output != nullptr; output = output->next) {
		const ::Clip* active = output->getActiveClip();
		if (active == nullptr || !output->id()) {
			continue;
		}
		Kind kind = Kind::Other;
		deluge::project::OwnerId param_owner = deluge::project::OwnerId::instrument(*output->id());
		switch (output->type) {
		case OutputType::SYNTH:
			kind = Kind::Synth;
			break;
		case OutputType::KIT:
			kind = Kind::Kit;
			break;
		case OutputType::AUDIO:
			kind = Kind::Audio;
			param_owner = deluge::project::OwnerId::clip(active->id());
			break;
		default:
			break;
		}
		outputs_.push_back({.owner = {deluge::project::ControlsAddress::Kind::OUTPUT, *output->id()},
		                    .param_owner = param_owner,
		                    .kind = kind,
		                    .clip_id = active->id()});
	}
	return outputs_;
}

std::span<const deluge::ui::controls::KitRow> HostControlFacts::sound_rows(uint32_t clip_id) const {
	rows_.clear();
	const ::Clip* found = currentSong != nullptr ? currentSong->clipForId(clip_id) : nullptr;
	if (found == nullptr || found->type != ClipType::INSTRUMENT) {
		return rows_;
	}
	for (const ::NoteRow& row : static_cast<const ::InstrumentClip*>(found)->noteRows) {
		const ::Drum* drum = row.drum;
		if (drum != nullptr && drum->type == DrumType::SOUND && drum->id()) {
			rows_.push_back({.drum_id = *drum->id(), .param_owner = deluge::project::OwnerId::drum(*drum->id())});
		}
	}
	return rows_;
}

} // namespace

const deluge::ui::controls::Facts& control_facts() {
	static const HostControlFacts facts;
	return facts;
}

} // namespace deluge::ports
