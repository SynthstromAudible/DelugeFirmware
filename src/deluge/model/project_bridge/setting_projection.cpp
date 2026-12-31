#include "model/project_bridge/setting_projection.h"
#include "base/error.h"
#include "definitions_cxx.hpp"
#include "effects/state.h"
#include "libdeluge/system.h"
#include "modulation/params/arp_param_set.h"
#include "modulation/sync.h"
#include "plugin/types/param.h"
#include "plugin/types/setting.h"
#include "project/arp_record.h"
#include "project/clip_address.h"
#include "project/clip_values.h"
#include "project/doc_clip_fields.h"
#include "project/instrument_slot.h"
#include "project/lane_write_scope.h"

#include "effects/reverb.h"
#include "model/clip/audio_clip.h"
#include "model/clip/instrument_clip.h"
#include "model/drum/drum.h"
#include "model/instrument/cv_instrument.h"
#include "model/instrument/instrument.h"
#include "model/instrument/kit.h"
#include "model/instrument/midi_instrument.h"
#include "model/instrument/non_audio_instrument.h"
#include "model/model_stack.h"
#include "model/note/note_row.h"
#include "model/output.h"
#include "model/project_bridge/arp_bridge.h"
#include "model/project_bridge/controls_bridge.h"
#include "model/project_bridge/param_held.h"
#include "model/project_bridge/row_stack.h"
#include "model/project_bridge/slot_bridge.h"
#include "model/sample/sample.h"
#include "model/song/clip_iterators.h"
#include "model/song/song.h"
#include "modulation/arpeggiator.h"
#include "modulation/params/param_manager.h"
#include "modulation/params/param_set.h"
#include "playback/move_section.h"
#include "playback/playback_handler.h"
#include "plugin/types/arp.h"
#include "plugin/types/sync.h"
#include "processing/audio_output.h"
#include "processing/engines/audio_engine.h"
#include "processing/sound/sound_instrument.h"
#include "project/audio_input.h"
#include "project/fraction.h"
#include "project/sequence_direction.h"
#include "project/setting_group.h"
#include "project/topology/ids.h"
#include "serialization/tree.h"
#include "util/misc.h"

import std.compat;

import deluge.base.text.number_format;
import deluge.note_devices.arp.params;

namespace deluge::bridge {

namespace {

using project::SettingGroupId;
using serialization::Value;

/// @brief The song's output with durable id @p id, playing or hibernating.
::Output* findOutput(::Song& song, uint32_t id) {
	for (::Output* output = song.live.media.first_output; output != nullptr; output = output->next) {
		if (output->id() == id) {
			return output;
		}
	}
	for (::Output* sleeping : song.live.parked.parked()) {
		if (sleeping->id() == id) {
			return sleeping;
		}
	}
	return nullptr;
}

/// @brief Drum @p drum_id of kit @p kit_id.
::Drum* findDrum(::Song& song, uint32_t kit_id, uint32_t drum_id) {
	::Output* output = findOutput(song, kit_id);
	if (output == nullptr || output->type != OutputType::KIT) {
		return nullptr;
	}
	return static_cast<::Kit*>(output)->drum(project::KitRowId{drum_id});
}

/// @brief The song's clip with durable id @p id and type @p type.
::Clip* findClip(::Song& song, uint32_t id, ClipType type) {
	for (::Clip* clip : AllClips::everywhere(&song)) {
		if (clip->id() == id && clip->type == type) {
			return clip;
		}
	}
	return nullptr;
}

/// @brief The song's clip with durable id @p id, of either type.
::Clip* findAnyClip(::Song& song, uint32_t id) {
	::Clip* clip = findClip(song, id, ClipType::INSTRUMENT);
	return clip != nullptr ? clip : findClip(song, id, ClipType::AUDIO);
}

std::optional<int32_t> integer_of(const Value& value) {
	return serialization::int_of(&value);
}

/// @brief Reverb path @p path's write, for the engine's one reverb: the model rebuilds the reverb; the knobs, the pan
///        and the sidechain's reach the render with the pass's settings part (model/song/settings_publication.h).
/// @return Error::UNSPECIFIED when @p path is not a reverb path.
Error applyReverbSetting(std::string_view path, int32_t v) {
	if (path == "reverb/model") {
		AudioEngine::setReverbModel(static_cast<effects::ReverbModel>(v));
	}
	else if (path != "reverb/roomSize" && path != "reverb/dampening" && path != "reverb/width" && path != "reverb/hpf"
	         && path != "reverb/lpf" && path != "reverb/pan" && path != "reverb/compressor/attack"
	         && path != "reverb/compressor/release" && path != "reverb/compressor/volume"
	         && path != "reverb/compressor/shape" && path != "reverb/compressor/syncLevel") {
		return Error::UNSPECIFIED;
	}
	AudioEngine::mustUpdateReverbParamsBeforeNextRender = true;
	return Error::NONE;
}

/// @brief The engine reverb's value at reverb path @p path, in the record's form: the model as the engine last
///        prepared it, the rest as the render plays them (its working copies, set when it takes the song's settings
///        part), read with the render held off. On auto the sidechain's rates are the candidate's, which no record
///        holds: those read @p song's record.
std::optional<Value> engineReverbValue(const ::Song& song, std::string_view path) {
	using project::q31_of;
	auto number = [](int64_t v) { return Value::make_integer(v); };
	const AudioExcludedSection section;
	if (path == "reverb/model") {
		return number(std::to_underlying(AudioEngine::reverb.model()));
	}
	const effects::Reverb::Settings& knobs = AudioEngine::reverb.settings();
	if (path == "reverb/roomSize") {
		return number(q31_of(knobs.room_size));
	}
	if (path == "reverb/dampening") {
		return number(q31_of(knobs.damping));
	}
	if (path == "reverb/width") {
		return number(q31_of(knobs.width));
	}
	if (path == "reverb/hpf") {
		return number(q31_of(knobs.hpf));
	}
	if (path == "reverb/lpf") {
		return number(q31_of(knobs.lpf));
	}
	if (path == "reverb/pan") {
		return number(AudioEngine::played_reverb_pan());
	}
	if (path == "reverb/compressor/volume") {
		return number(AudioEngine::played_reverb_sidechain_volume());
	}
	if (path == "reverb/compressor/shape") {
		return number(AudioEngine::played_reverb_sidechain_shape());
	}
	const bool on_auto = AudioEngine::played_reverb_sidechain_volume() < 0;
	const effects::SidechainState sidechain = AudioEngine::played_reverb_sidechain();
	const project::ReverbSettings& recorded = song.settings().reverb;
	if (path == "reverb/compressor/attack") {
		return number(on_auto ? recorded.sidechain_attack : sidechain.attack);
	}
	if (path == "reverb/compressor/release") {
		return number(on_auto ? recorded.sidechain_release : sidechain.release);
	}
	if (path == "reverb/compressor/syncLevel") {
		return number(deluge::plugin::index_of(on_auto ? recorded.sidechain_sync : sidechain.sync_level));
	}
	return std::nullopt;
}

} // namespace

project::SettingGroupId trackGroupOf(std::string_view path) {
	return path == "name" || path == "bendRange" || path == "bendRangeMPE" || path == "trackLink"
	           ? SettingGroupId::TRACK
			   : SettingGroupId::INSTRUMENT_DEVICE;
}

// ---------------------------------------------------------------------------------------------
// Applying

Error applySongSetting(::Song& song, std::string_view path, const Value& value) {
	const std::optional<int32_t> v = integer_of(value);
	if (!v) {
		return Error::UNSPECIFIED;
	}
	if (path == "swingInterval") {
		playbackHandler.follow_settings(song); // the record holds it: the clock lays its ticks out again
		return Error::NONE;
	}
	if (path == "syncScalingClip") {
		::Clip* clip = *v < 0 ? nullptr : findAnyClip(song, static_cast<uint32_t>(*v));
		if (*v >= 0 && clip == nullptr) {
			return Error::UNSPECIFIED;
		}
		// The input clock's scale follows the clip's length; the internal ticks re-sync to it.
		song.setInputTickScaleClip(clip);
		playbackHandler.resyncInternalTicksToInputTicks(&song);
		return Error::NONE;
	}
	if (path.starts_with("scales/disabled/")) {
		// The engine reads the scale record itself: there is no copy to make.
		return Error::NONE;
	}
	if (path.starts_with("reverb/")) {
		// The engine has one reverb, the current song's; another song's reaches it when that song becomes current
		// (its settings part, promoted at the swap).
		return &song == currentSong ? applyReverbSetting(path, *v) : Error::NONE;
	}
	return Error::UNSPECIFIED;
}

namespace {

/// @brief Tell a MIDI or CV track the range it bends with now: it caches its playing set's.
void cacheBendRange(::Output& output, int32_t which, uint8_t semitones) {
	if (output.type != OutputType::MIDI_OUT && output.type != OutputType::CV) {
		return;
	}
	auto& instrument = static_cast<::NonAudioInstrument&>(output);
	instrument.cachedBendRanges[which] = semitones;
	if (output.type == OutputType::MIDI_OUT) {
		auto& midi = static_cast<::MIDIInstrument&>(instrument);
		midi.ratio =
		    float(midi.cachedBendRanges[BEND_RANGE_FINGER_LEVEL]) / float(midi.cachedBendRanges[BEND_RANGE_MAIN]);
	}
}

/// @brief The expression set a melodic track with no clip plays, made if @p create, or nullptr (a track with a clip,
///        whose set the clip took, or one holding no clipless collections).
ExpressionParamSet* cliplessExpression(::Output& output, bool create) {
	if (output.getActiveClip() != nullptr || output.type == OutputType::KIT || output.type == OutputType::AUDIO) {
		return nullptr;
	}
	ParamManager* params = held_params(output, nullptr);
	if (params == nullptr) {
		return nullptr;
	}
	return create ? params->getOrCreateExpressionParamSet() : params->getExpressionParamSet();
}

/// @brief The range a track path names, or -1 for a path that is not one.
int32_t trackBendRangeOf(std::string_view path) {
	return path == "bendRange" ? BEND_RANGE_MAIN : path == "bendRangeMPE" ? BEND_RANGE_FINGER_LEVEL : -1;
}

/// @brief What a track's unset range @p which reads as in the record: its TRACK row's default.
int32_t trackBendRangeRecordDefault(int32_t which) {
	const std::string_view path = which == BEND_RANGE_MAIN ? "bendRange" : "bendRangeMPE";
	for (const plugin::SettingInfo& row : project::table_of(project::SettingGroupId::TRACK)) {
		if (row.path == path) {
			return row.default_value;
		}
	}
	return 0;
}

} // namespace

Error applyTrackSetting(::Output& output, std::string_view path, const Value& value) {
	if (path == "name") {
		output.setName(value.str());
		return Error::NONE;
	}
	if (path == "trackLink") {
		return Error::NONE; // the record alone holds it: the engine plays no differently
	}
	// A clipless track's range goes on the set it plays; a track with a clip plays its clip's, which took the set
	if (const int32_t which = trackBendRangeOf(path); which >= 0) {
		const std::optional<int32_t> range = integer_of(value);
		if (!range) {
			return Error::UNSPECIFIED;
		}
		const bool created = cliplessExpression(output, false) == nullptr;
		if (ExpressionParamSet* expression = cliplessExpression(output, true)) {
			expression->setBendRange(which, static_cast<uint8_t>(*range));
			cacheBendRange(output, which, static_cast<uint8_t>(*range));
			// A set made for this range gives the other one the device's default. The record holds it when that is
			// not what the unset record reads as, so the record reads what plays; a match records nothing, so a save
			// writes no range the track never set.
			const int32_t other = which == BEND_RANGE_MAIN ? BEND_RANGE_FINGER_LEVEL : BEND_RANGE_MAIN;
			if (created && output.doc() != nullptr) {
				auto field =
				    other == BEND_RANGE_MAIN ? &project::DocOutput::bend_range : &project::DocOutput::bend_range_mpe;
				if (!(output.doc()->*field) && expression->bendRange(other) != trackBendRangeRecordDefault(other)) {
					auto record = output.writeDoc();
					(*record).*field = expression->bendRange(other);
				}
			}
		}
		return Error::NONE;
	}
	const std::optional<int32_t> v = integer_of(value);
	const bool non_audio = output.type == OutputType::MIDI_OUT || output.type == OutputType::CV;
	if (path == "channel" && non_audio && v) {
		static_cast<::NonAudioInstrument&>(output).setChannel(*v);
		return Error::NONE;
	}
	if (output.type == OutputType::CV) {
		if (path == "cv2Source" && v) {
			static_cast<::CVInstrument&>(output).setCV2Mode(static_cast<CVMode>(*v));
			return Error::NONE;
		}
		return Error::UNSPECIFIED;
	}
	if (output.type != OutputType::MIDI_OUT) {
		return Error::UNSPECIFIED;
	}
	auto& midi = static_cast<::MIDIInstrument&>(output);
	if (path == "deviceDefinitionFileName") {
		midi.setDeviceDefinitionFileName(value.str());
		return Error::NONE;
	}
	if (path.starts_with("ccLabels/")) {
		const std::optional<int64_t> cc = plugin::whole_number(path.substr(std::string_view{"ccLabels/"}.size()));
		if (!cc) {
			return Error::UNSPECIFIED;
		}
		midi.setNameForCC(static_cast<int32_t>(*cc), value.str());
		// A device's labels are saved with the track only once it counts as edited.
		midi.markEdited();
		return Error::NONE;
	}
	if (!v) {
		return Error::UNSPECIFIED;
	}
	if (path == "channelSuffix") {
		midi.setChannelSuffix(*v);
	}
	else if (path == "outputMpeY") {
		midi.setOutputMPEY(static_cast<CCNumber>(*v));
		midi.markEdited(); // the device definition saves it only once the track counts as edited
	}
	else if (path == "collapseAftertouch") {
		midi.setCollapseAftertouch(*v != 0);
		midi.markEdited();
	}
	else if (path == "collapseMpe") {
		midi.setCollapseMPE(*v != 0);
		midi.markEdited();
	}
	else if (path == "hideUnlabeledCC") {
		midi.hideUnlabeledCC = *v != 0;
		midi.markEdited();
	}
	else {
		return Error::UNSPECIFIED;
	}
	return Error::NONE;
}

Error applyLaneSetting(::Drum& drum, std::string_view path, const Value& value) {
	if (path != "name") {
		return Error::UNSPECIFIED;
	}
	drum.setName(value.str());
	return Error::NONE;
}

namespace {

/// @brief The slot a sound routing group's @p owner names: a kit lane's drum, else a synth track's output.
project::SlotAddress routedSlot(const project::SettingOwner& owner) {
	if (const auto* lane = std::get_if<project::LaneAddress>(&owner)) {
		return {.kind = project::SlotAddress::Kind::DRUM, .id = lane->drum_id};
	}
	return {.kind = project::SlotAddress::Kind::OUTPUT, .id = std::get<project::TrackAddress>(owner).output_id};
}

} // namespace

Error applyNoteRowSetting(::NoteRow& row, ::InstrumentClip& clip, ::Song& song, std::string_view path,
                          const Value& value, const Value* previous) {
	if (path == "bendRange") {
		const std::optional<int32_t> v = integer_of(value);
		ExpressionParamSet* expression = row.params().getOrCreateExpressionParamSet(true);
		if (!v || expression == nullptr) {
			return Error::UNSPECIFIED;
		}
		expression->setBendRange(BEND_RANGE_FINGER_LEVEL, static_cast<uint8_t>(*v));
		return Error::NONE;
	}
	const std::optional<SequenceDirection> direction = project::parse_sequence_direction(value.str());
	if (path != "sequenceDirection" || !direction) {
		return Error::UNSPECIFIED;
	}
	int32_t index = 0;
	while (clip.noteRows.tryGet(index) != &row) {
		if (clip.noteRows.tryGet(index) == nullptr) {
			return Error::UNSPECIFIED;
		}
		index++;
	}
	// The row's setter recomputes its play position from the clip's, which it reads off the model stack.
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
	ModelStackWithNoteRow* stack =
	    setupModelStackWithTimelineCounter(memory, &song, &clip)->addNoteRow(clip.getNoteRowId(&row, index), &row);
	if (previous != nullptr) {
		if (const auto before = project::parse_sequence_direction(previous->str())) {
			row.setSequenceDirectionModeRaw(*before);
		}
	}
	row.setSequenceDirectionMode(stack, *direction);
	return Error::NONE;
}

void withVoiceReseated(::AudioClip& clip, ::Song& song, const std::function<void()>& change) {
	const bool active =
	    playbackHandler.isEitherClockActive() && song.isClipActive(&clip) && clip.voiceSample != nullptr;
	clip.unassignVoiceSample(false);
	change();
	if (clip.sampleHolder.audioFile == nullptr) {
		return;
	}
	clip.sampleHolder.claimClusterReasons(clip.sampleControls.isCurrentlyReversed(), CLUSTER_ENQUEUE);
	if (active) {
		deluge::playback::MoveSection section{"withVoiceReseated"};
		alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
		clip.resumePlayback(setupModelStackWithTimelineCounter(memory, &song, &clip), true);
	}
}

Error applyAudioInputSetting(::AudioOutput& output, ::Song& song, std::string_view path, const Value& value) {
	if (path == "mode") {
		const auto mode = project::index_of_word(project::kAudioModeWords, value.str());
		if (!mode) {
			return Error::UNSPECIFIED;
		}
		output.setMode(static_cast<AudioOutputMode>(*mode));
		return Error::NONE;
	}
	if (path == "inputChannel") {
		const auto channel = project::index_of_word(project::kInputChannelWords, value.str());
		if (!channel) {
			return Error::UNSPECIFIED;
		}
		// Leaving a specific track lets go of it and of its monitoring.
		if (output.playedInputChannel() == AudioInputChannel::SPECIFIC_OUTPUT
		    && *channel != project::kInputChannelSpecificTrack) {
			output.clearRecordingFrom();
		}
		output.setInputChannel(static_cast<AudioInputChannel>(*channel));
		return Error::NONE;
	}
	if (path == "outputRecordingFrom") {
		const std::optional<int32_t> id = integer_of(value);
		if (!id) {
			return Error::UNSPECIFIED;
		}
		::Output* source = *id < 0 ? nullptr : findOutput(song, static_cast<uint32_t>(*id));
		if (*id >= 0 && (source == nullptr || !output.canRecordFrom(source))) {
			return Error::UNSPECIFIED;
		}
		output.setOutputRecordingFrom(source);
		return Error::NONE;
	}
	return Error::UNSPECIFIED;
}

Error applyClipSetting(::Clip& clip, ::Song& song, std::string_view path, const Value& value) {
	if (path == "name") {
		clip.setName(value.str());
		return Error::NONE;
	}
	const std::optional<SequenceDirection> direction = project::parse_sequence_direction(value.str());
	if (path != "sequenceDirection" || !direction) {
		return Error::UNSPECIFIED;
	}
	// The setter mirrors the play position when the direction turns, and resumes a playing clip.
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
	clip.setSequenceDirectionMode(setupModelStackWithTimelineCounter(memory, &song, &clip), *direction);
	return Error::NONE;
}

namespace {

/// @brief @p clip's expression set @p expression plays the range @p which at @p semitones, and a MIDI or CV instrument,
///        which bends with the ranges it cached from its active clip, takes it.
void playClipBendRange(::InstrumentClip& clip, ExpressionParamSet& expression, int32_t which, uint8_t semitones) {
	expression.setBendRange(which, semitones);
	if (clip.output != nullptr && clip.isActiveOnOutput()) {
		cacheBendRange(*clip.output, which, expression.bendRange(which));
	}
}

} // namespace

Error applyClipValueSetting(::InstrumentClip& clip, ::Song& /*song*/, std::string_view path, const Value& value) {
	const std::optional<int32_t> v = integer_of(value);
	if (!v) {
		return Error::UNSPECIFIED;
	}
	if (path == "bendRange" || path == "bendRangeMPE") {
		const int32_t which = path == "bendRange" ? BEND_RANGE_MAIN : BEND_RANGE_FINGER_LEVEL;
		const bool created = clip.paramManager.getExpressionParamSet() == nullptr;
		ExpressionParamSet* expression = clip.paramManager.getOrCreateExpressionParamSet();
		if (expression == nullptr) {
			return Error::UNSPECIFIED;
		}
		playClipBendRange(clip, *expression, which, static_cast<uint8_t>(*v));
		// A set made for this range gives the other one the device's default, which a save writes; the clip's values
		// hold it too.
		if (created) {
			const int32_t other = which == BEND_RANGE_MAIN ? BEND_RANGE_FINGER_LEVEL : BEND_RANGE_MAIN;
			clip.update_fields([&](project::DocClipFields& own) {
				(other == BEND_RANGE_MAIN ? own.values.bend_range : own.values.bend_range_mpe) =
				    expression->bendRange(other);
			});
		}
		return Error::NONE;
	}
	if (path == "midiBank") {
		clip.midiBank = static_cast<uint8_t>(*v);
	}
	else if (path == "midiSub") {
		clip.midiSub = static_cast<uint8_t>(*v);
	}
	else if (path == "midiPGM") {
		clip.midiPGM = static_cast<uint8_t>(*v);
	}
	else {
		return Error::UNSPECIFIED;
	}
	// A playing MIDI clip's device hears its new program at once.
	if (clip.output != nullptr && clip.output->type == OutputType::MIDI_OUT && clip.isActiveOnOutput()) {
		clip.sendMIDIPGM();
	}
	return Error::NONE;
}

namespace {

/// @brief The arp param host value @p path names (`arpeggiator/<name>`), or nullopt for any other path.
std::optional<plugin::ParamId> hostParam(std::string_view path) {
	constexpr std::string_view kPrefix = "arpeggiator/";
	if (!path.starts_with(kPrefix)) {
		return std::nullopt;
	}
	return note_devices::arp::params::find_by_setting_name(path.substr(kPrefix.size()));
}

/// @brief Set @p id's word on every arp set that plays @p owner's arp: the clip's own, or the row of the drum in every
///        clip that plays its kit.
void setHostWord(const ArpOwner& owner, ::Song& song, plugin::ParamId id, int32_t word) {
	if (owner.clip != nullptr) {
		if (ArpParamSet* set = owner.clip->paramManager.getArpParamSet()) {
			set->set_word(id, word);
		}
		return;
	}
	if (owner.drum == nullptr || owner.kit == nullptr) {
		return;
	}
	for (::Clip* clip : AllClips::everywhere(&song)) {
		if (clip->output != owner.kit || clip->type != ClipType::INSTRUMENT) {
			continue;
		}
		if (::NoteRow* row = static_cast<::InstrumentClip*>(clip)->getNoteRowForDrum(owner.drum)) {
			if (ArpParamSet* set = row->params().getArpParamSet()) {
				set->set_word(id, word);
			}
		}
	}
}

/// @brief The index of @p value among the choices of arp row @p path, or nullopt.
std::optional<int32_t> arpChoice(std::string_view path, const Value& value) {
	const plugin::SettingInfo* row = plugin::find_setting(plugin::kArpSettingRows, path);
	if (row == nullptr || row->kind != plugin::SettingKind::Choice) {
		return std::nullopt;
	}
	const auto at = std::ranges::find(row->choices, value.str());
	return at == row->choices.end() ? std::nullopt : std::optional<int32_t>{at - row->choices.begin()};
}

/// @brief Silence what @p owner's arp plays, as its menu does when the arp turns on or off: a kit row's voices, a whole
///        kit's every row, a MIDI or CV clip's notes, a synth's notes and its arp. Only an owner that is playing: a
///        clip active on its output, a kit row whose kit plays a clip.
void silenceArp(const ArpOwner& owner, ::Song& song) {
	if (owner.drum != nullptr) {
		if (owner.kit != nullptr && owner.kit->getActiveClip() != nullptr) {
			owner.drum->killAllVoices();
		}
		return;
	}
	::InstrumentClip* clip = owner.clip;
	if (clip == nullptr || clip->output == nullptr || !clip->isActiveOnOutput()) {
		return;
	}
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
	ModelStackWithTimelineCounter* stack = setupModelStackWithTimelineCounter(memory, &song, clip);
	switch (clip->output->type) {
	case OutputType::KIT:
		static_cast<::Kit*>(clip->output)->cutAllSound();
		break;
	case OutputType::MIDI_OUT:
	case OutputType::CV:
		clip->stopAllNotesForMIDIOrCV(stack);
		break;
	case OutputType::SYNTH: {
		auto* sound = static_cast<::SoundInstrument*>(clip->output);
		ModelStackWithThreeMainThings* three = stack->addOtherTwoThingsButNoNoteRow(sound, &clip->paramManager);
		sound->allNotesOff(three, sound->getArp());
		sound->reassessRenderSkippingStatus(three->addSoundFlags());
		break;
	}
	default:
		break;
	}
}

/// @brief Makes @p clip's arp play @p record, as its setting applier does: silenced where the mode changes, restarted.
///        Nothing where it plays it already; a host value the record leaves to the arp is not compared.
void playClipArp(::Song& song, ::InstrumentClip& clip, const project::ArpRecord& record) {
	const ArpOwner owner{.clip = &clip};
	const bool host = arpHostValuesAreSettings(owner);
	project::ArpRecord playing = arpRecordOf(clip.arpSettings, host);
	for (const plugin::SettingInfo& row : plugin::kArpHostRows) {
		if (!project::host_value(record, row.path)) {
			project::set_host_value(playing, row.path, std::nullopt);
		}
	}
	if (playing == record) {
		return;
	}
	if (util::to_underlying(clip.arpSettings.mode) != record.mode) {
		silenceArp(owner, song);
	}
	applyArpRecord(clip.arpSettings, record, host);
	clip.arpSettings.flagForceArpRestart = true;
}

} // namespace

void put_clip_arp(::Song& song, ::Clip& clip, const std::optional<project::ArpRecord>& record) {
	if (clip.type != ClipType::INSTRUMENT || clip.fields().values.arp == record) {
		return;
	}
	clip.write_fields().values.arp = record;
	if (record) {
		playClipArp(song, static_cast<::InstrumentClip&>(clip), *record);
	}
}

void project_clip_fields(::Song& song, ::Clip& clip) {
	const project::DocClipFields& fields = clip.fields();
	if (clip.name != fields.name) {
		clip.name = fields.name;
	}
	if (clip.sequenceDirectionMode != fields.sequence_direction) {
		(void)applyClipSetting(clip, song, "sequenceDirection",
		                       Value::make_text(std::string{project::to_string(fields.sequence_direction)}));
	}
	if (clip.type != ClipType::INSTRUMENT) {
		return;
	}
	auto& instrument_clip = static_cast<::InstrumentClip&>(clip);
	const project::ClipValues& values = fields.values;
	const auto program = [](std::optional<int32_t> value) {
		return static_cast<uint8_t>(value.value_or(project::kNoMidiProgram));
	};
	if (instrument_clip.midiBank != program(values.midi_bank) || instrument_clip.midiSub != program(values.midi_sub)
	    || instrument_clip.midiPGM != program(values.midi_pgm)) {
		instrument_clip.midiBank = program(values.midi_bank);
		instrument_clip.midiSub = program(values.midi_sub);
		instrument_clip.midiPGM = program(values.midi_pgm);
		// A playing MIDI clip's device hears its program at once.
		if (clip.output != nullptr && clip.output->type == OutputType::MIDI_OUT && clip.isActiveOnOutput()) {
			instrument_clip.sendMIDIPGM();
		}
	}
	if (values.arp) {
		playClipArp(song, instrument_clip, *values.arp);
	}
	if (ExpressionParamSet* expression = instrument_clip.paramManager.getExpressionParamSet()) {
		const project::SettingAddress address{SettingGroupId::CLIP_VALUES, project::ClipAddress{clip.id()}};
		for (const int32_t which : {BEND_RANGE_MAIN, BEND_RANGE_FINGER_LEVEL}) {
			const std::optional<Value> range =
			    project::read_setting(song.project, address, which == BEND_RANGE_MAIN ? "bendRange" : "bendRangeMPE");
			const std::optional<int32_t> semitones = range ? integer_of(*range) : std::nullopt;
			if (semitones && expression->bendRange(which) != *semitones) {
				playClipBendRange(instrument_clip, *expression, which, static_cast<uint8_t>(*semitones));
			}
		}
	}
}

const ::ExpressionParamSet* expressionSetAt(::Song& song, const project::SettingAddress& address) {
	if (address.group == SettingGroupId::CLIP_VALUES) {
		auto* clip = static_cast<::InstrumentClip*>(
		    findClip(song, std::get<project::ClipAddress>(address.owner).clip_id, ClipType::INSTRUMENT));
		return clip != nullptr ? clip->paramManager.getExpressionParamSet() : nullptr;
	}
	if (address.group == SettingGroupId::NOTE_ROW) {
		::NoteRow* row = row_at(song, std::get<project::NoteRowAddress>(address.owner));
		return row != nullptr ? row->params().getExpressionParamSet() : nullptr;
	}
	if (address.group == SettingGroupId::TRACK) {
		::Output* output = findOutput(song, std::get<project::TrackAddress>(address.owner).output_id);
		return output != nullptr ? cliplessExpression(*output, false) : nullptr;
	}
	return nullptr;
}

void seedArpRecordAt(::Song& song, const project::SettingAddress& address) {
	const deluge::project::DefaultWriteScope record_scope{
	    deluge::project::LaneWrite::Fresh}; // an arp's record seeded from the arp before its first write
	if (const auto* lane = std::get_if<project::LaneAddress>(&address.owner);
	    lane != nullptr && address.group == project::SettingGroupId::LANE_ARP) {
		::Drum* drum = drumWithId(song, lane->drum_id);
		if (drum != nullptr && drum->doc() != nullptr) {
			seedArpRecord(drum->writeDoc()->arp.write(), drum->recordedArp(), drum->type != DrumType::SOUND);
		}
		return;
	}
	if (const auto* clip = std::get_if<project::ClipAddress>(&address.owner);
	    clip != nullptr && address.group == project::SettingGroupId::CLIP_ARP) {
		::Clip* found = song.clipForId(clip->clip_id);
		if (found != nullptr && found->type == ClipType::INSTRUMENT && found->docClip_ != nullptr) {
			auto& instrument_clip = *static_cast<::InstrumentClip*>(found);
			found->update_fields([&](project::DocClipFields& own) {
				seedArpRecord(own.values.arp, instrument_clip.arpSettings,
				              arpHostValuesAreSettings({.clip = &instrument_clip}));
			});
		}
	}
}

bool arpHostValuesAreSettings(const ArpOwner& owner) {
	if (owner.drum != nullptr) {
		return owner.drum->type != DrumType::SOUND;
	}
	return owner.clip != nullptr && owner.clip->output != nullptr
	       && (owner.clip->output->type == OutputType::MIDI_OUT || owner.clip->output->type == OutputType::CV);
}

Error applyArpSetting(::ArpeggiatorSettings& arp, const ArpOwner& owner, ::Song& song, std::string_view path,
                      const Value& value) {
	if (const std::optional<plugin::ParamId> id = hostParam(path)) {
		const std::optional<int32_t> v = integer_of(value);
		if (!v || !arpHostValuesAreSettings(owner)) {
			return Error::UNSPECIFIED;
		}
		// A host value is the engine's number: word + 2^31 for every value but the gate and the rate.
		const int32_t word = note_devices::arp::params::word_of_field(*id, *v);
		arp.host_values.set(*id, word);
		setHostWord(owner, song, *id, word);
		return Error::NONE;
	}
	if (path == "arpeggiator/preset") {
		const std::optional<int32_t> preset = arpChoice(path, value);
		if (!preset) {
			return Error::UNSPECIFIED;
		}
		if (arp.mode == ArpMode::OFF || *preset == util::to_underlying(ArpPreset::OFF)) {
			silenceArp(owner, song);
		}
		arp.preset = static_cast<ArpPreset>(*preset);
		arp.updateSettingsFromCurrentPreset();
		arp.flagForceArpRestart = true;
		return Error::NONE;
	}
	if (path == "arpeggiator/arpMode" || path == "arpeggiator/octaveMode" || path == "arpeggiator/noteMode"
	    || path == "arpeggiator/mpeVelocity") {
		const std::optional<int32_t> choice = arpChoice(path, value);
		if (!choice) {
			return Error::UNSPECIFIED;
		}
		if (path == "arpeggiator/mpeVelocity") {
			arp.mpeVelocity = static_cast<ArpMpeModSource>(*choice);
			return Error::NONE;
		}
		if (path == "arpeggiator/arpMode") {
			if (arp.mode == ArpMode::OFF || *choice == util::to_underlying(ArpMode::OFF)) {
				silenceArp(owner, song);
			}
			arp.mode = static_cast<ArpMode>(*choice);
		}
		else if (path == "arpeggiator/octaveMode") {
			arp.octaveMode = static_cast<ArpOctaveMode>(*choice);
			arp.flagForceArpRestart = true;
		}
		else {
			arp.noteMode = static_cast<ArpNoteMode>(*choice);
			// A clip's arp draws a new pattern for the pattern mode; a kit row's keeps its own.
			if (arp.noteMode == ArpNoteMode::PATTERN && owner.drum == nullptr) {
				arp.generateNewNotePattern();
			}
			arp.flagForceArpRestart = true;
		}
		arp.updatePresetFromCurrentSettings();
		return Error::NONE;
	}
	if (path == "arpeggiator/syncType") {
		const std::optional<int32_t> v = integer_of(value);
		if (!v) {
			return Error::UNSPECIFIED;
		}
		arp.syncType = static_cast<SyncType>(*v);
		return Error::NONE;
	}
	const std::optional<int32_t> v = integer_of(value);
	if (!v) {
		return Error::UNSPECIFIED;
	}
	if (path == "arpeggiator/numOctaves") {
		arp.numOctaves = static_cast<uint8_t>(*v);
	}
	else if (path == "arpeggiator/stepRepeat") {
		arp.numStepRepeats = static_cast<uint8_t>(*v);
	}
	else if (path == "arpeggiator/chordType") {
		arp.chordTypeIndex = static_cast<uint8_t>(*v);
		arp.flagForceArpRestart = true;
	}
	else if (path == "arpeggiator/syncLevel") {
		arp.syncLevel = static_cast<SyncLevel>(*v);
	}
	else if (path == "arpeggiator/randomizerLock") {
		arp.randomizerLock = *v != 0;
	}
	else if (path == "arpeggiator/kitArp") {
		arp.includeInKitArp = *v != 0;
	}
	else {
		return Error::UNSPECIFIED;
	}
	return Error::NONE;
}

Error applyAudioClipSetting(::AudioClip& clip, ::Song& song, std::string_view path, const Value& value) {
	const std::optional<int32_t> found = integer_of(value);
	if (!found) {
		return Error::UNSPECIFIED;
	}
	const int32_t v = *found;
	// A marker is copied alone: a gesture that moves one while the clip plays re-seats the voice around its Edit
	// (withVoiceReseated), and a clip-length change resumes the clip itself.
	if (path == "startSamplePos") {
		clip.setSampleStartPos(static_cast<uint64_t>(v));
	}
	else if (path == "endSamplePos") {
		clip.setSampleEndPos(static_cast<uint64_t>(v));
	}
	else if (path == "reversed") {
		withVoiceReseated(clip, song, [&] {
			clip.setReversed(v != 0);
			// Played backwards, the clip starts at its end marker, which must lie within the sample.
			if (clip.sampleHolder.audioFile != nullptr && clip.sampleControls.isCurrentlyReversed()) {
				const uint64_t length = static_cast<::Sample*>(clip.sampleHolder.audioFile)->lengthInSamples;
				if (clip.sampleHolder.endPos > length) {
					clip.setSampleEndPos(length);
				}
			}
		});
	}
	else if (path == "transpose" || path == "cents") {
		if (path == "transpose") {
			clip.setSampleTranspose(v);
		}
		else {
			clip.setSampleCents(v);
		}
		clip.sampleHolder.recalculateNeutralPhaseIncrement();
	}
	else if (path == "linearInterpolation") {
		clip.setInterpolationMode(v != 0 ? InterpolationMode::Linear : InterpolationMode::Smooth);
	}
	else if (path == "pitchSpeedIndependent") {
		clip.setPitchAndSpeedIndependent(v != 0);
	}
	else if (path == "attack") {
		clip.setAttack(v);
	}
	else if (path == "priority") {
		clip.setVoicePriority(static_cast<VoicePriority>(v));
	}
	else if (path == "overdubsShouldCloneAudioTrack") {
		clip.setOverdubsShouldCloneOutput(v != 0);
	}
	else {
		return Error::UNSPECIFIED;
	}
	return Error::NONE;
}

// ---------------------------------------------------------------------------------------------
// Projecting and reading back

Error projectSetting(::Song& song, const project::SettingAddress& address, std::string_view path, const Value* previous,
                     const Value* requested) {
	const std::optional<Value> value = requested != nullptr && project::is_derived_setting(address.group, path)
	                                       ? std::optional<Value>{*requested}
	                                       : project::read_setting(song.project, address, path);
	if (!value) {
		return Error::UNSPECIFIED;
	}
	switch (address.group) {
	case SettingGroupId::SONG:
		return applySongSetting(song, path, *value);
	case SettingGroupId::TRACK:
	case SettingGroupId::INSTRUMENT_DEVICE: {
		::Output* output = findOutput(song, std::get<project::TrackAddress>(address.owner).output_id);
		return output != nullptr ? applyTrackSetting(*output, path, *value) : Error::UNSPECIFIED;
	}
	case SettingGroupId::LANE: {
		const auto& lane = std::get<project::LaneAddress>(address.owner);
		::Drum* drum = findDrum(song, lane.kit_id, lane.drum_id);
		return drum != nullptr ? applyLaneSetting(*drum, path, *value) : Error::UNSPECIFIED;
	}
	case SettingGroupId::NOTE_ROW: {
		const auto& row_address = std::get<project::NoteRowAddress>(address.owner);
		::InstrumentClip* clip = instrument_clip_at(song, row_address.clip);
		::NoteRow* row = row_at(song, row_address);
		return row != nullptr ? applyNoteRowSetting(*row, *clip, song, path, *value, previous) : Error::UNSPECIFIED;
	}
	case SettingGroupId::AUDIO_CLIP: {
		auto* clip = static_cast<::AudioClip*>(
		    findClip(song, std::get<project::ClipAddress>(address.owner).clip_id, ClipType::AUDIO));
		return clip != nullptr ? applyAudioClipSetting(*clip, song, path, *value) : Error::UNSPECIFIED;
	}
	case SettingGroupId::CLIP: {
		::Clip* clip = findAnyClip(song, std::get<project::ClipAddress>(address.owner).clip_id);
		return clip != nullptr ? applyClipSetting(*clip, song, path, *value) : Error::UNSPECIFIED;
	}
	case SettingGroupId::AUDIO_INPUT: {
		::Output* output = findOutput(song, std::get<project::TrackAddress>(address.owner).output_id);
		return output != nullptr && output->type == OutputType::AUDIO
		           ? applyAudioInputSetting(static_cast<::AudioOutput&>(*output), song, path, *value)
				   : Error::UNSPECIFIED;
	}
	case SettingGroupId::CLIP_VALUES: {
		auto* clip = static_cast<::InstrumentClip*>(
		    findClip(song, std::get<project::ClipAddress>(address.owner).clip_id, ClipType::INSTRUMENT));
		return clip != nullptr ? applyClipValueSetting(*clip, song, path, *value) : Error::UNSPECIFIED;
	}
	case SettingGroupId::CLIP_ARP: {
		auto* clip = static_cast<::InstrumentClip*>(
		    findClip(song, std::get<project::ClipAddress>(address.owner).clip_id, ClipType::INSTRUMENT));
		return clip != nullptr ? applyArpSetting(clip->arpSettings, {.clip = clip}, song, path, *value)
		                       : Error::UNSPECIFIED;
	}
	case SettingGroupId::LANE_ARP: {
		const auto& lane = std::get<project::LaneAddress>(address.owner);
		::Drum* drum = findDrum(song, lane.kit_id, lane.drum_id);
		if (drum == nullptr) {
			return Error::UNSPECIFIED;
		}
		auto* kit = static_cast<::Kit*>(findOutput(song, lane.kit_id));
		// The row's arp is the render's, which takes the record at the take: the engine follows here only in the
		// silence of a mode turned on or off, which the setting applied to a copy of the arp as played gives.
		ArpeggiatorSettings played{ArpeggiatorSettings::UndrawnPattern{}};
		{
			const AudioExcludedSection section; // the render's arp
			static_cast<ArpSettings&>(played) = drum->arpSettings;
		}
		const bool was_off = played.mode == ArpMode::OFF;
		const Error error = applyArpSetting(played, {.drum = drum, .kit = kit}, song, path, *value);
		if (error == Error::NONE && was_off != (played.mode == ArpMode::OFF)) {
			// Silenced now, so the render's arp turns on or off now too: a note-on before the take would start it in
			// the mode the silence ended
			drum->seedPlayed();
		}
		return error;
	}
	case SettingGroupId::SOUND_ROUTING: {
		// A bound sound plays its record's routing: projecting is setting the runtime's copies from it.
		::Sound* sound = bridge::soundAt(song, routedSlot(address.owner));
		if (sound == nullptr || &sound->routing() != project::sound_routing(song.project, address.owner)) {
			return Error::UNSPECIFIED;
		}
		sound->applyRouting();
		return Error::NONE;
	}
	case SettingGroupId::DEVICE:
		return Error::UNSPECIFIED; // no song holds the device's own settings; the host's device port stores them
	}
	return Error::UNSPECIFIED;
}

void projectCliplessBendRanges(::Output& output) {
	if (output.doc() == nullptr) {
		return;
	}
	for (const auto& [path, range] : {std::pair{std::string_view{"bendRange"}, output.doc()->bend_range},
	                                  std::pair{std::string_view{"bendRangeMPE"}, output.doc()->bend_range_mpe}}) {
		if (range) {
			(void)applyTrackSetting(output, path, Value::make_integer(*range));
		}
	}
}

/// @brief @p output's engine copy at track or instrument-device path @p path, in the record's form.
std::optional<Value> engineTrackValue(::Output& output, std::string_view path) {
	if (path == "name") {
		return Value::make_text(output.name);
	}
	if (path == "trackLink") {
		// The record alone holds it (applyTrackSetting): the engine's value is the record's
		const deluge::project::DocOutput* record = output.doc();
		return Value::make_integer(record != nullptr && record->track_link ? 1 : 0);
	}
	if (const int32_t which = trackBendRangeOf(path); which >= 0) {
		// The clipless set's; a track with a clip (whose set the clip took), or with none made yet, holds no copy of
		// its own, so the record's value is the one it has
		if (const ExpressionParamSet* expression = cliplessExpression(output, false)) {
			return Value::make_integer(expression->bendRange(which));
		}
		const deluge::project::DocOutput* record = output.doc();
		const std::optional<int32_t> recorded = record == nullptr          ? std::nullopt
		                                        : which == BEND_RANGE_MAIN ? record->bend_range
		                                                                   : record->bend_range_mpe;
		return Value::make_integer(recorded.value_or(which == BEND_RANGE_MAIN ? 2 : 48)); // the record's defaults
	}
	if (output.type == OutputType::CV) {
		auto& cv = static_cast<::CVInstrument&>(output);
		if (path == "channel") {
			return Value::make_integer(cv.getChannel());
		}
		if (path == "cv2Source") {
			return Value::make_integer(std::to_underlying(cv.getCV2Mode()));
		}
		return std::nullopt;
	}
	if (output.type != OutputType::MIDI_OUT) {
		return std::nullopt;
	}
	auto& midi = static_cast<::MIDIInstrument&>(output);
	if (path == "channel") {
		return Value::make_integer(midi.getChannel());
	}
	if (path == "channelSuffix") {
		return Value::make_integer(midi.channelSuffix);
	}
	if (path == "deviceDefinitionFileName") {
		return Value::make_text(midi.deviceDefinitionFileName);
	}
	if (path == "outputMpeY") {
		return Value::make_integer(static_cast<int32_t>(midi.mpeYCc()));
	}
	if (path == "collapseAftertouch") {
		return Value::make_integer(midi.collapsesAftertouch() ? 1 : 0);
	}
	if (path == "collapseMpe") {
		return Value::make_integer(midi.collapsesMpe() ? 1 : 0);
	}
	if (path == "hideUnlabeledCC") {
		return Value::make_integer(midi.hideUnlabeledCC ? 1 : 0);
	}
	if (path.starts_with("ccLabels/")) {
		const std::optional<int64_t> cc = plugin::whole_number(path.substr(std::string_view{"ccLabels/"}.size()));
		return cc ? std::optional<Value>{Value::make_text(std::string{midi.getNameFromCC(static_cast<int32_t>(*cc))})}
		          : std::nullopt;
	}
	return std::nullopt;
}

/// @brief @p clip's engine copy at audio clip path @p path, in the record's form. The attack and the voice priority
///        have no copy: the clip reads its record for them.
std::optional<Value> engineAudioClipValue(::AudioClip& clip, std::string_view path) {
	auto number = [](int64_t v) { return std::optional<Value>{Value::make_integer(v)}; };
	if (path == "startSamplePos") {
		return number(static_cast<int64_t>(clip.sampleHolder.startPos));
	}
	if (path == "endSamplePos") {
		return number(static_cast<int64_t>(clip.sampleHolder.endPos));
	}
	if (path == "transpose") {
		return number(clip.sampleHolder.transpose);
	}
	if (path == "cents") {
		return number(clip.sampleHolder.cents);
	}
	if (path == "linearInterpolation") {
		return number(clip.sampleControls.interpolationMode == InterpolationMode::Linear ? 1 : 0);
	}
	if (path == "pitchSpeedIndependent") {
		return number(clip.sampleControls.pitchAndSpeedAreIndependent ? 1 : 0);
	}
	if (path == "reversed") {
		return number(clip.sampleControls.reversed ? 1 : 0);
	}
	if (path == "attack") {
		return number(clip.attack());
	}
	if (path == "priority") {
		return number(std::to_underlying(clip.voicePriority()));
	}
	if (path == "overdubsShouldCloneAudioTrack") {
		return number(clip.overdubsShouldCloneOutput ? 1 : 0);
	}
	return std::nullopt;
}

std::optional<Value> engineSettingValue(::Song& song, const project::SettingAddress& address, std::string_view path) {
	if (address.group == SettingGroupId::CLIP_ARP || address.group == SettingGroupId::LANE_ARP) {
		::ArpeggiatorSettings* arp = nullptr;
		std::optional<::ArpeggiatorSettings> recorded;
		ArpOwner owner;
		if (address.group == SettingGroupId::CLIP_ARP) {
			owner.clip = static_cast<::InstrumentClip*>(
			    findClip(song, std::get<project::ClipAddress>(address.owner).clip_id, ClipType::INSTRUMENT));
			arp = owner.clip != nullptr ? &owner.clip->arpSettings : nullptr;
		}
		else {
			const auto& lane = std::get<project::LaneAddress>(address.owner);
			owner.drum = findDrum(song, lane.kit_id, lane.drum_id);
			if (owner.drum != nullptr) {
				recorded = owner.drum->recordedArp(); // the row's arp as the render plays it from the take
				arp = &*recorded;
			}
		}
		const bool host = plugin::find_setting(plugin::kArpHostRows, path) != nullptr;
		if (arp == nullptr || (host && !arpHostValuesAreSettings(owner))) {
			return std::nullopt; // no engine arp, or a host value that is a param here
		}
		return project::arp_setting_value(arpRecordOf(*arp, arpHostValuesAreSettings(owner)), path);
	}
	if (address.group == SettingGroupId::TRACK || address.group == SettingGroupId::INSTRUMENT_DEVICE) {
		::Output* output = findOutput(song, std::get<project::TrackAddress>(address.owner).output_id);
		return output != nullptr ? engineTrackValue(*output, path) : std::nullopt;
	}
	if (address.group == SettingGroupId::SOUND_ROUTING) {
		const ::Sound* sound = bridge::soundAt(song, routedSlot(address.owner));
		if (sound == nullptr) {
			return std::nullopt;
		}
		if (path == "sideChainSend") {
			return Value::make_integer(sound->sideChainSendLevel);
		}
		if (path == "midiOutput/channel") {
			return Value::make_text(deluge::base::text::int_text(sound->outputMidiChannel));
		}
		if (path == "midiOutput/noteForDrum") {
			return Value::make_integer(sound->outputMidiNoteForDrum);
		}
		return std::nullopt;
	}
	if (address.group == SettingGroupId::AUDIO_INPUT) {
		::Output* output = findOutput(song, std::get<project::TrackAddress>(address.owner).output_id);
		if (output == nullptr || output->type != OutputType::AUDIO) {
			return std::nullopt;
		}
		auto& audio = static_cast<::AudioOutput&>(*output);
		if (path == "mode") {
			return Value::make_text(std::string{project::kAudioModeWords[util::to_underlying(audio.playedMode())]});
		}
		if (path == "inputChannel") {
			const int32_t channel = std::max(0, util::to_underlying(audio.playedInputChannel()));
			return channel < std::ssize(project::kInputChannelWords)
			           ? std::optional<Value>{Value::make_text(std::string{project::kInputChannelWords[channel]})}
					   : std::nullopt;
		}
		if (path == "outputRecordingFrom") {
			::Output* source = audio.getOutputRecordingFrom();
			return Value::make_integer(source != nullptr && source->id() ? int64_t{*source->id()} : -1);
		}
		return std::nullopt;
	}
	if (address.group == SettingGroupId::CLIP_VALUES) {
		auto* clip = static_cast<::InstrumentClip*>(
		    findClip(song, std::get<project::ClipAddress>(address.owner).clip_id, ClipType::INSTRUMENT));
		if (clip == nullptr) {
			return std::nullopt;
		}
		if (path == "midiBank") {
			return Value::make_integer(clip->midiBank);
		}
		if (path == "midiSub") {
			return Value::make_integer(clip->midiSub);
		}
		if (path == "midiPGM") {
			return Value::make_integer(clip->midiPGM);
		}
		if (path == "bendRange" || path == "bendRangeMPE") {
			const bool main = path == "bendRange";
			const ExpressionParamSet* expression = clip->paramManager.getExpressionParamSet();
			return expression != nullptr
			           ? Value::make_integer(expression->bendRange(main ? BEND_RANGE_MAIN : BEND_RANGE_FINGER_LEVEL))
					   : Value::make_integer(main ? 2 : 48); // the factory ranges, as the record's
		}
		return std::nullopt;
	}
	if (address.group == SettingGroupId::CLIP) {
		::Clip* clip = findAnyClip(song, std::get<project::ClipAddress>(address.owner).clip_id);
		if (clip == nullptr) {
			return std::nullopt;
		}
		if (path == "name") {
			return Value::make_text(clip->name);
		}
		return path == "sequenceDirection" ? std::optional<Value>{Value::make_text(
		                                         std::string{project::to_string(clip->sequenceDirectionMode)})}
		                                   : std::nullopt;
	}
	if (address.group == SettingGroupId::AUDIO_CLIP) {
		auto* clip = static_cast<::AudioClip*>(
		    findClip(song, std::get<project::ClipAddress>(address.owner).clip_id, ClipType::AUDIO));
		return clip != nullptr ? engineAudioClipValue(*clip, path) : std::nullopt;
	}
	if (address.group == SettingGroupId::LANE) {
		const auto& lane = std::get<project::LaneAddress>(address.owner);
		::Drum* drum = findDrum(song, lane.kit_id, lane.drum_id);
		return drum != nullptr && path == "name" ? std::optional<Value>{Value::make_text(drum->name())} : std::nullopt;
	}
	if (address.group == SettingGroupId::NOTE_ROW) {
		::NoteRow* row = row_at(song, std::get<project::NoteRowAddress>(address.owner));
		if (row != nullptr && path == "bendRange") {
			const ExpressionParamSet* expression = row->params().getExpressionParamSet();
			return Value::make_integer(expression != nullptr ? expression->bendRange(BEND_RANGE_FINGER_LEVEL) : 48);
		}
		return row != nullptr && path == "sequenceDirection" ? std::optional<Value>{Value::make_text(std::string{
		                                                           project::to_string(row->sequenceDirectionMode())})}
		                                                     : std::nullopt;
	}
	if (address.group == SettingGroupId::SONG) {
		if (path == "swingInterval") {
			return Value::make_integer(deluge::plugin::index_of(song.settings().groove.swing_interval));
		}
		if (path == "syncScalingClip") {
			::Clip* clip = song.getSyncScalingClip();
			return Value::make_integer(clip != nullptr ? int64_t{clip->id()} : -1);
		}
		if (path.starts_with("reverb/")) {
			return engineReverbValue(song, path);
		}
		if (path.starts_with("scales/disabled/")) {
			return project::read_setting(song.project, address, path); // the engine reads the record
		}
	}
	return std::nullopt;
}

// ---------------------------------------------------------------------------------------------
// Addresses

std::optional<project::TrackAddress> trackAddressOf(::Output& output, ::Song& song) {
	const std::optional<uint32_t> id = output.id();
	if (!id || findOutput(song, *id) != &output || song.project.output_structure.find(*id) == nullptr) {
		return std::nullopt;
	}
	return project::TrackAddress{.output_id = *id};
}

std::optional<project::TrackAddress> trackAddressOf(::AudioOutput& output, ::Song& song) {
	return trackAddressOf(static_cast<::Output&>(output), song);
}

std::optional<project::LaneAddress> laneAddressOf(::Drum& drum, ::Song& song) {
	const std::optional<uint32_t> drum_id = drum.id();
	if (!drum_id || song.project.drum_structure.find(*drum_id) == nullptr) {
		return std::nullopt;
	}
	// A hibernating kit keeps its rows' records, as a playing one does.
	for (::Output* first : {song.live.media.first_output.head(), song.live.parked.parked().head()}) {
		for (::Output* output = first; output != nullptr; output = output->next) {
			if (output->type == OutputType::KIT && output->id() && findDrum(song, *output->id(), *drum_id) == &drum) {
				return project::LaneAddress{.kit_id = *output->id(), .drum_id = *drum_id};
			}
		}
	}
	return std::nullopt;
}

std::optional<project::NoteRowAddress> noteRowAddressOf(::NoteRow& row, ::InstrumentClip& clip, ::Song& song) {
	if (findClip(song, clip.id(), ClipType::INSTRUMENT) != &clip || clip.output == nullptr) {
		return std::nullopt;
	}
	return address_of(clip, row);
}

std::optional<project::ClipAddress> clipAddressOf(::Clip& clip, ::Song& song) {
	if (findClip(song, clip.id(), clip.type) != &clip || song.project.clip_structure.find(clip.id()) == nullptr) {
		return std::nullopt;
	}
	return project::ClipAddress{.clip_id = clip.id()};
}

std::optional<project::ClipAddress> clipAddressOf(::InstrumentClip& clip, ::Song& song) {
	return clipAddressOf(static_cast<::Clip&>(clip), song);
}

std::optional<project::ClipAddress> audioClipAddressOf(::AudioClip& clip, ::Song& song) {
	if (findClip(song, clip.id(), ClipType::AUDIO) != &clip
	    || song.project.audio_clip_structure.find(clip.id()) == nullptr) {
		return std::nullopt;
	}
	return project::ClipAddress{.clip_id = clip.id()};
}

} // namespace deluge::bridge
