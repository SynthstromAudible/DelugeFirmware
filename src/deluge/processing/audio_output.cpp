/*
 * Copyright © 2019-2023 Synthstrom Audible Limited
 *
 * This file is part of The Synthstrom Audible Deluge Firmware.
 *
 * The Synthstrom Audible Deluge Firmware is free software: you can redistribute it and/or modify it under the
 * terms of the GNU General Public License as published by the Free Software Foundation,
 * either version 3 of the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY;
 * without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along with this program.
 * If not, see <https://www.gnu.org/licenses/>.
 */

#include "processing/audio_output.h"
#include "board_config.h" // PLACE_SDRAM_TEXT: thread-mode work
#include "definitions.h"
#include "definitions_cxx.hpp"
#include "instruments/classic/audio/matrix/descriptors.h" // kParamNeutral, kParamRange
#include "memory/general_memory_allocator.h"
#include "memory/heaps.h"
#include "model/clip/audio_clip.h"
#include "model/fx/chain_codec.h"
#include "model/fx/effects_owner.h"
#include "model/fx/reverb_candidate.h"
#include "model/fx/stutter_gesture.h"
#include "model/fx/track_channel.h"
#include "model/model_stack.h"
#include "model/project_bridge/baseline_codec.h"
#include "model/project_bridge/param_held.h"
#include "model/project_bridge/param_reads.h"
#include "model/project_bridge/param_selection.h"
#include "model/song/song.h"
#include "modulation/params/param_manager.h"
#include "playback/mode/arrangement.h"
#include "playback/mode/playback_mode.h"
#include "playback/playback_handler.h"
#include "processing/engines/audio_engine.h"
#include "processing/players/param_reads.h"
#include "processing/players/player_block.h"
#include "project/audio_input.h"
#include "project/doc_output.h" // complete DocOutput type for the identity record
#include "project/lane_write_scope.h"
#include "storage/audio/audio_file.h"
#include "storage/storage_manager.h"
#include "storage/value_tree_deserializer.h"
#include "util/container/enum_to_string_map.hpp"
#include "util/functions.h"
#include "util/misc.h"
import std.compat;
import deluge.base.contract;
import deluge.instruments.classic.state;
import deluge.instruments.classic.params;
import deluge.serialization.value;

using namespace deluge::site::literals;
#include <cstddef>
#include <cstring>
import deluge.dsp.core;
import deluge.dsp.drivers;
import deluge.dsp.fixed.mix;
import deluge.dsp.fixed.curves;

namespace params = deluge::modulation::params;
EnumStringMap<AudioOutputMode, kNumAudioOutputModes> aoModeStringMap({{
    {AudioOutputMode::player, "Player"},
    {AudioOutputMode::sampler, "Sampler"},
    {AudioOutputMode::looper, "Looper/FX"},
}});
AudioOutputMode stringToAOMode(char const* string) {
	return aoModeStringMap(string);
}
char const* aoModeToString(AudioOutputMode mode) {
	return aoModeStringMap(mode);
}
AudioOutput::AudioOutput() : Output(OutputType::AUDIO) {
	modKnobMode = 0;
	inputChannelUnbound_ = AudioInputChannel::LEFT;
}

AudioOutput::~AudioOutput() {
	releaseMonitoringClaim();
	// An audio track destroyed in a song drops its record here, while its channel is alive: ~Output runs after the
	// channel is destroyed, and a record's removal hands the owner back what the record held.
	if (currentSong != nullptr && doc() != nullptr) {
		currentSong->removeDocOutput(this);
		unbindModel();
	}
	deluge::model::endStutterIfStuttering(channel_.core());
}

void AudioOutput::setMode(AudioOutputMode newMode) {
	if (doc() != nullptr) {
		writeDoc()->audio.write().audio_mode = static_cast<uint8_t>(util::to_underlying(newMode));
	}
	else {
		modeUnbound_ = newMode;
	}
	follow(outputRecordingFrom);
}

static_assert(deluge::project::kInputChannelWords[deluge::project::kInputChannelSpecificTrack] == "specificTrack"
              && deluge::project::kInputChannelSpecificTrack == util::to_underlying(AudioInputChannel::SPECIFIC_OUTPUT)
              && deluge::project::kInputChannelWords[util::to_underlying(AudioInputChannel::USB)] == "usb");

namespace {
/// @brief The record's word index for @p channel: UNSET saves as "none"; a channel with no word of its own is not
///        one a track keeps.
std::optional<int8_t> recordedChannel(AudioInputChannel channel) {
	const int32_t value = std::max(0, util::to_underlying(channel));
	return value < static_cast<int32_t>(std::size(deluge::project::kInputChannelWords))
	           ? std::optional<int8_t>{static_cast<int8_t>(value)}
			   : std::nullopt;
}

/// @brief The `outputRecordingIndex` saved for @p source: -1 when there is none or it isn't in @p song, since
///        getOutputIndex() returns 0 for such an output, which would reload as recording from the first track -
///        possibly one that records from us.
int32_t outputRecordingIndexForSave(Song* song, Output* source) {
	const int32_t index = song->getOutputIndex(source);
	return source != nullptr && song->getOutputFromIndex(index) == source ? index : -1;
}
} // namespace

void AudioOutput::setInputChannel(AudioInputChannel channel) {
	if (doc() == nullptr) {
		inputChannelUnbound_ = channel;
	}
	else if (const auto recorded = recordedChannel(channel)) {
		writeDoc()->audio.write().input_channel = *recorded;
	}
}

void AudioOutput::recordRecordingFrom() {
	if (doc() != nullptr) {
		writeDoc()->audio.write().recording_from_output_id =
		    outputRecordingFrom != nullptr ? outputRecordingFrom->id() : std::nullopt;
	}
}

void AudioOutput::seedDocOutputIdentity() {
	Output::seedDocOutputIdentity();
	if (doc() != nullptr) {
		recordRecordingFrom();
	}
}

void AudioOutput::recordUnboundSettings() {
	Output::recordUnboundSettings();
	if (doc() != nullptr) {
		writeDoc()->audio.write().audio_mode = static_cast<uint8_t>(util::to_underlying(modeUnbound_));
		if (const auto recorded = recordedChannel(inputChannelUnbound_)) {
			writeDoc()->audio.write().input_channel = *recorded;
		}
	}
}

void AudioOutput::followSource(Song& song) {
	if (doc() == nullptr) {
		follow(outputRecordingFrom);
		return;
	}
	const std::optional<uint32_t> id = doc()->audio->recording_from_output_id;
	follow(id ? song.outputForId(*id) : nullptr);
}

void AudioOutput::projectRecord(Song& song) {
	Output::projectRecord(song);
	if (doc() == nullptr) {
		return;
	}
	followSource(song);
	deluge::model::followRecord(*effectsOwner());
}

void AudioOutput::letGoOfSource() {
	releaseMonitoringClaim();
	if (doc() != nullptr) {
		outputRecordingFrom = nullptr; // the record keeps it, by id
	}
}

void AudioOutput::takeUpSource(Song& song) {
	if (doc() != nullptr) {
		const std::optional<uint32_t> id = doc()->audio->recording_from_output_id;
		Output* const source = id ? song.outputForId(*id) : nullptr;
		follow(source != nullptr && canRecordFrom(source) ? source : nullptr);
		return;
	}
	updateMonitoringClaim();
}

void AudioOutput::cloneFrom(AudioOutput* other) {
	bool originalBecomesPlayer = false;
	{
		const deluge::project::DefaultWriteScope record_scope{deluge::project::LaneWrite::Fresh}; // a clone being built
		channel_.cloneFrom(other->channel_);
		setInputChannel(other->playedInputChannel());

		auto mode = static_cast<AudioOutputMode>(
		    std::clamp<int>(util::to_underlying(other->playedMode()), 0, kNumAudioOutputModes - 1));
		follow(nullptr);
		// old style cloning overdubs
		if (mode == AudioOutputMode::looper || mode == AudioOutputMode::sampler) {
			// if the original track hasn't been recorded into then we'll just be a player. Avoids doubling monitoring
			if (other->isEmpty()) {
				mode = AudioOutputMode::player;
			}
			else {
				// otherwise we'll become the new sampler/looper and the og will become a player (below); the clone
				// takes the monitoring over
				originalBecomesPlayer = true;
			}
		}
		setMode(mode);

		if (playedInputChannel() == AudioInputChannel::SPECIFIC_OUTPUT) {
			// now steal the monitoring of the original track if necessary (i.e. we're a looper or sampler)
			follow(other->outputRecordingFrom);
			recordRecordingFrom();
		}
	}
	if (originalBecomesPlayer && other->doc() == nullptr) {
		other->modeUnbound_ = AudioOutputMode::player;
	}
	else if (originalBecomesPlayer) {
		// The original's record, which a history may hold: no step records the change, and the history stays
		const deluge::project::DefaultWriteScope record_scope{deluge::project::LaneWrite::Runtime};
		other->writeDoc()->audio.write().audio_mode =
		    static_cast<uint8_t>(util::to_underlying(AudioOutputMode::player));
	}
}

void AudioOutput::renderOutput(ModelStack* modelStack, std::span<StereoSample> output, deluge::dsp::Q<31>* reverbBuffer,
                               int32_t reverbAmountAdjust, int32_t sideChainHitPending, bool shouldLimitDelayFeedback,
                               bool isClipActive) {

	ParamManager* paramManager = getParamManager(modelStack->song);

	ModelStackWithTimelineCounter* modelStackWithTimelineCounter = modelStack->addTimelineCounter(activeClip);

	const deluge::players::ManagerReads managerReads{*paramManager};
	channel_.render(modelStackWithTimelineCounter, track_reads(managerReads), *paramManager, output,
	                {.reverb_buffer = reverbBuffer,
	                 .reverb_amount_adjust = reverbAmountAdjust,
	                 .side_chain_hit_pending = sideChainHitPending,
	                 .should_limit_delay_feedback = shouldLimitDelayFeedback,
	                 .is_clip_active = isClipActive,
	                 .output_type = OutputType::AUDIO,
	                 .recorder = recorder},
	                [&](const deluge::model::ContentBlock& c) {
		                return renderContent(modelStackWithTimelineCounter, c.buffer, nullptr, c.reverb_buffer,
						                     *c.adjustments, c.side_chain_hit_pending, c.should_limit_delay_feedback,
						                     c.is_clip_active, deluge::dsp::q<30>(0.125), deluge::dsp::q<30>(0.125));
	                });
	if (playbackHandler.isEitherClockActive() && !playbackHandler.ticksLeftInCountIn && isClipActive) {
		track_player().tick_samples(static_cast<int32_t>(output.size()));
	}
}

void AudioOutput::resetEnvelope() {
	if (activeClip) {
		AudioClip* activeAudioClip = (AudioClip*)activeClip;

		const bool directlyToDecay = (activeAudioClip->attack() == -2147483648);
		std::ignore = envelope.start({
		    .attack = directlyToDecay ? deluge::instruments::classic::audio::modulation::AttackStart::SkipToDecay
			                          : deluge::instruments::classic::audio::modulation::AttackStart::Attack,
		    .sustain = deluge::dsp::Q<31>::max(),
		});
	}
	amplitudeLastTime = {};
	overrideAmplitudeEnvelopeReleaseRate = 0;
}

bool AudioOutput::modeAllowsMonitoring() const {
	if (playedMode() == AudioOutputMode::player) {
		return false;
	}
	if (playedMode() == AudioOutputMode::sampler) {
		// Reachable with a null activeClip via the SPECIFIC_OUTPUT branch, which renders a record-source output
		// directly and so bypasses the inValidState guard in Song::renderAudio.
		if (!activeClip) {
			return false;
		}
		auto& activeAudioClip = static_cast<AudioClip&>(*activeClip);
		return activeAudioClip.isEmpty();
	}
	if (playedMode() == AudioOutputMode::looper) {
		return true;
	}
	return false;
}

// Beware - unlike usual, modelStack, a ModelStackWithThreeMainThings*,  might have a NULL timelineCounter
bool AudioOutput::renderContent(ModelStackWithTimelineCounter* modelStack, std::span<StereoSample> render,
                                int32_t* bufferToTransferTo, deluge::dsp::Q<31>* reverbBuffer,
                                deluge::model::RenderAdjustments& adjustments, int32_t sideChainHitPending,
                                bool shouldLimitDelayFeedback, bool isClipActive, deluge::dsp::Q<30> amplitudeAtStart,
                                deluge::dsp::Q<30> amplitudeAtEnd) {
	bool rendered = false;
	// audio outputs can have an activeClip while being muted
	if (isClipActive) {
		auto& activeAudioClip = static_cast<AudioClip&>(*activeClip);
		if (activeAudioClip.voiceSample) {

			int32_t attackNeutralValue = deluge::synth::matrix::kParamNeutral[deluge::bridge::patchedIndex(
			    deluge::instruments::classic::params::kEnv1Attack)];
			// The attack's neutral read at Q31 (its units are the envelope's rate); the negated knob, a quarter, is
			// its octaves at Q26
			int32_t attack =
			    deluge::dsp::fixed::exp_curve(deluge::dsp::Q<31>::from_raw(attackNeutralValue),
				                              deluge::dsp::Q<26>::from_raw(-(activeAudioClip.attack() / 4)))
			        .raw();

renderEnvelope:
			// The centred envelope made unipolar: halved, plus a half
			const deluge::dsp::Q<31> amplitudeLocal = add_wrap(
			    halve_floor(envelope
				                .render_clip(render.size(),
				                             {
			                                     // Raw: the attack's word is the envelope's rate
			                                     .attack = deluge::dsp::UQ<23>::from_raw(static_cast<uint32_t>(attack)),
			                                     .decay = deluge::dsp::UQ<23>::one(),
			                                     .release = {},
			                                     .sustain = deluge::dsp::Q<31>::max(),
			                                 })
				                .level),
			    deluge::dsp::q<31>(0.5));

			if (envelope.stage() >= deluge::instruments::classic::audio::modulation::EnvelopeStage::Off) {
				if (activeAudioClip.doingLateStart) {
					resetEnvelope();
					goto renderEnvelope;
				}

				else {
					// I think we can only be here for one shot audio clips, so maybe we shouldn't keep it?
					activeAudioClip.unassignVoiceSample(false);
				}
			}

			else {

				if (amplitudeLastTime == deluge::dsp::Q<31>{}
				    && attack > deluge::instruments::classic::state::kInstantAttack) {
					amplitudeLastTime = amplitudeLocal;
				}

				// Each Q31 envelope amplitude times the clip's Q30 amplitude, the high word: the sample reader's
				// amplitude word
				int32_t amplitudeEffectiveStart = mul(amplitudeLastTime, amplitudeAtStart).raw();
				int32_t amplitudeEffectiveEnd = mul(amplitudeLocal, amplitudeAtEnd).raw();

				int32_t amplitudeIncrementEffective =
				    static_cast<int32_t>(static_cast<double>(amplitudeEffectiveEnd - amplitudeEffectiveStart)
				                         / static_cast<double>(render.size()));

				std::span render_mono{reinterpret_cast<deluge::dsp::Q<31>*>(render.data()), render.size()};
				activeAudioClip.render(modelStack, render_mono, amplitudeEffectiveStart, amplitudeIncrementEffective,
				                       adjustments.pitch());
				rendered = true;
				amplitudeLastTime = amplitudeLocal;

				// If we need to duplicate mono to stereo...
				if (AudioOutput::willRenderAsOneChannelOnlyWhichWillNeedCopying()) {
					// If can write directly into Song buffer...
					if (bufferToTransferTo != nullptr) {
						std::ranges::transform(render_mono, reinterpret_cast<StereoSample*>(bufferToTransferTo),
						                       StereoSample::from_mono);
					}

					// Or, if duplicating within same rendering buffer (cos there's FX to be applied)
					else {
						std::ranges::transform(render_mono.rbegin(), render_mono.rend(), render.rbegin(),
						                       StereoSample::from_mono);
					}
				}
			}
		}
	}

	std::span<StereoSample> output = (bufferToTransferTo != nullptr)
	                                     ? std::span{reinterpret_cast<StereoSample*>(bufferToTransferTo), render.size()}
	                                     : render;

	// add in the monitored audio if in sampler or looper mode. Suppress until the codec ADC has settled after
	// power-on, then fade it in (issue #4517) - otherwise its power-on transient gets passed straight through to the
	// output.
	const deluge::dsp::Q<31> monitoring_gain_end =
	    AudioEngine::inputMonitor.gain(AudioEngine::audioSampleTimer + render.size());
	if (monitoring_gain_end != deluge::dsp::Q<31>{} && modeAllowsMonitoring()
	    && modelStack->song->isOutputActiveInArrangement(this)
	    && playedInputChannel() != AudioInputChannel::SPECIFIC_OUTPUT) {
		rendered = true;
		int32_t const* __restrict__ input_ptr = AudioEngine::getInputReadPos(playedInputChannel());
		int32_t const* const input_end = AudioEngine::getInputBufferEnd(playedInputChannel());

		AudioInputChannel input_channel = playedInputChannel();
		if (input_channel == AudioInputChannel::USB) {
			input_channel = AudioInputChannel::STEREO; // Just a stereo input, from a different buffer
			AudioEngine::usbInputMonitoredByTrack = true;
		}
		if (input_channel == AudioInputChannel::STEREO && !AudioEngine::renderInStereo) {
			input_channel = AudioInputChannel::NONE; // 0 means combine channels
		}

		deluge::dsp::Q<30> amplitude_start = amplitudeAtStart;
		deluge::dsp::Q<30> amplitude_end = amplitudeAtEnd;
		if (!AudioEngine::inputMonitor.warmed_up()) {
			// The amplitude times the warming monitor's gain (InputMonitor::gain's Q31 word), moved back to Q30
			using deluge::dsp::Q;
			amplitude_start =
			    mul_as_wrap<Q<30>>(amplitude_start, AudioEngine::inputMonitor.gain(AudioEngine::audioSampleTimer));
			amplitude_end = mul_as_wrap<Q<30>>(amplitude_end, monitoring_gain_end);
		}

		using deluge::dsp::fixed::TrackMonitor;
		TrackMonitor::Mode mode = TrackMonitor::Mode::STEREO;
		switch (input_channel) {
		case AudioInputChannel::LEFT:
			mode = TrackMonitor::Mode::LEFT;
			break;
		case AudioInputChannel::RIGHT:
			mode = TrackMonitor::Mode::RIGHT;
			break;
		case AudioInputChannel::BALANCED:
			mode = TrackMonitor::Mode::BALANCED;
			break;
		case AudioInputChannel::NONE: // Means combine channels
			mode = TrackMonitor::Mode::COMBINE;
			break;
		default: // STEREO. There is no case for echoing the "output" channel: you are already hearing it
			break;
		}

		// The block's input frames, copied out of the ring in the two segments a wrap leaves. A render is at most
		// SSI_TX_BUFFER_NUM_SAMPLES frames, and the ring far longer, so it wraps at most once.
		static_assert(NUM_MONO_INPUT_CHANNELS == 2, "the input ring holds stereo frames");
		const int32_t* const ring_start = input_end - (SSI_RX_BUFFER_NUM_SAMPLES * NUM_MONO_INPUT_CHANNELS);
		std::array<StereoSample, SSI_TX_BUFFER_NUM_SAMPLES> input_frames;
		const std::span<StereoSample> input = std::span{input_frames}.first(output.size());
		const std::size_t before_wrap =
		    std::min<std::size_t>(input.size(), (input_end - input_ptr) / NUM_MONO_INPUT_CHANNELS);
		std::memcpy(input.data(), input_ptr, before_wrap * sizeof(StereoSample));
		std::memcpy(input.data() + before_wrap, ring_start, (input.size() - before_wrap) * sizeof(StereoSample));

		deluge::dsp::Mono<TrackMonitor> monitor{{
		    .amplitude_start = amplitude_start,
		    .amplitude_end = amplitude_end,
		    .mode = mode,
		}};
		monitor.render_block(output, input, output);
	}
	// Only render the record-source if it has an active clip: Output::renderOutput is documented to be called only
	// when there's an activeClip, but this branch bypasses the inValidState guard in Song::renderAudio.
	else if (modeAllowsMonitoring() && modelStack->song->isOutputActiveInArrangement(this)
	         && playedInputChannel() == AudioInputChannel::SPECIFIC_OUTPUT && (playedSource() != nullptr)
	         && (playedSource()->getActiveClip() != nullptr)) {
		rendered = true;
		alignas(ModelStackWithAutoParam) std::byte modelStackMemory[MODEL_STACK_MAX_SIZE];
		ModelStack* songModelStack = setupModelStackWithSong(modelStackMemory, currentSong);
		playedSource()->renderOutput(songModelStack, output, reverbBuffer, adjustments.reverbAmount(),
		                             sideChainHitPending, shouldLimitDelayFeedback, isClipActive);
	}
	return rendered;
}

bool AudioOutput::willRenderAsOneChannelOnlyWhichWillNeedCopying() {
	return (activeClip && ((AudioClip*)activeClip)->voiceSample
	        && (((AudioClip*)activeClip)->sampleHolder.audioFile->numChannels == 1 || !AudioEngine::renderInStereo));
}

void AudioOutput::cutAllSound() {
	if (activeClip) {
		((AudioClip*)activeClip)->unassignVoiceSample(false);
		((AudioClip*)activeClip)->abortRecording(); // Needed for when this is being called as part of a song-swap - we
		                                            // can't leave recording happening in such a case.
	}
}

deluge::model::ReverbCandidate AudioOutput::reverbCandidate(deluge::model::ReverbCandidate best) {
	if (activeClip == nullptr) {
		return best;
	}
	const deluge::players::ManagerReads managerReads{activeClip->paramManager};
	return channel_.reverbCandidate(best, track_reads(managerReads));
}

// Unlike for Instruments, AudioOutputs will only be written as part of a Song, so clipForSavingOutputOnly will always
// be NULL
bool AudioOutput::writeDataToFile(Serializer& writer, Clip* clipForSavingOutputOnly, Song* song) {

	// Read the DOM identity record's name when bound (rebuilt at save); fall back to the native field when
	// unbound.
	writer.writeAttribute("name", doc() != nullptr ? doc()->identity->name.c_str() : name.c_str());

	// The input is the record's when the track has one: the source track by id, saved by its place in the song.
	if (doc() != nullptr) {
		writer.writeAttribute("mode", deluge::project::kAudioModeWords[doc()->audio->audio_mode].data());
		writer.writeAttribute("inputChannel", deluge::project::kInputChannelWords[doc()->audio->input_channel].data());
		Output* source = doc()->audio->recording_from_output_id
		                     ? song->outputForId(*doc()->audio->recording_from_output_id)
		                     : nullptr;
		writer.writeAttribute("outputRecordingIndex", outputRecordingIndexForSave(song, source));
	}
	else {
		writer.writeAttribute("mode", aoModeToString(modeUnbound_));
		writer.writeAttribute("inputChannel", inputChannelToString(inputChannelUnbound_));
		writer.writeAttribute("outputRecordingIndex", outputRecordingIndexForSave(song, playedSource()));
	}
	Output::writeDataToFile(writer, clipForSavingOutputOnly, song);

	deluge::model::writeChainAttributes(writer, *effectsOwner());

	writer.writeOpeningTagEnd();

	ParamManager* paramManager = nullptr;
	// If no activeClip, that means no Clip has this Instrument, so there should be a backedUpParamManager that we
	// should use / save
	if (!activeClip) {
		paramManager = deluge::bridge::held_params(this, NULL);
	}

	deluge::model::writeEffectTags(writer, *effectsOwner(), paramManager, true, song, ownControlsAddress());
	if (clipForSavingOutputOnly == nullptr) {
		deluge::bridge::writeBaselines(writer, *song, deluge::bridge::baselineOwnerOf(*this),
		                               deluge::bridge::BaselineHolder::AudioTrack);
	}

	return true;
}

// clip will always be NULL and is of no consequence - see note in parent output.h
Error AudioOutput::readFromFile(Deserializer& reader, Song* song, Clip* clip, int32_t readAutomationUpToPos) {
	const deluge::project::LaneWriteScope load_scope{deluge::project::LaneWrite::Load}; // a read: no history holds it
	const deluge::serialization::Value* element = deluge::storage::treeReaderOf(reader).currentElement();
	if (element == nullptr) {
		return Error::FILE_CORRUPTED;
	}
	char const* tagName;

	ParamManagerForTimeline paramManager;

	while (*(tagName = reader.readNextTagOrAttributeName())) {

		if (!strcmp(tagName, "echoingInput")) {
			int echoing = reader.readTagOrAttributeValueInt();
			if (echoing) {
				// loopers behave like old monitored clips
				modeUnbound_ = AudioOutputMode::looper;
			}
			reader.exitTag("echoingInput");
		}
		else if (!strcmp(tagName, "mode")) {
			modeUnbound_ = stringToAOMode(reader.readTagOrAttributeValue());
			reader.exitTag("mode");
		}

		else if (!strcmp(tagName, "inputChannel")) {
			inputChannelUnbound_ = stringToInputChannel(reader.readTagOrAttributeValue());
			reader.exitTag("inputChannel");
		}

		else if (!strcmp(tagName, "outputRecordingIndex")) {
			outputRecordingFromIndex = reader.readTagOrAttributeValueInt();
		}

		else if (deluge::bridge::readBaselineTag(reader, tagName, static_cast<const Output*>(this),
		                                         deluge::bridge::BaselineHolder::AudioTrack)) {}
		else if (Output::readTagFromFile(reader, tagName)) {}

		else {

			Error result = deluge::model::readEffectTag(reader, tagName, *effectsOwner(), &paramManager, 0, nullptr,
			                                            nullptr, song);
			if (result == Error::NONE) {}
			else if (result == Error::RESULT_TAG_UNUSED) {
				reader.exitTag();
			}
			else {
				return result;
			}
		}
	}

	deluge::model::readEffectsFromElement(*effectsOwner(), *element, song->getInputTickMagnitude());

	if (paramManager.containsAnyMainParamCollections()) {
		deluge::bridge::hold_params(this, NULL, &paramManager);
	}

	return Error::NONE;
}

void AudioOutput::deleteBackedUpParamManagers(Song* song) {
	deluge::bridge::drop_held_params(this);
}

Clip* AudioOutput::createNewClipForArrangementRecording(ModelStack* modelStack) {

	// Allocate memory for audio clip
	void* clipMemory = deluge::memory::alloc_fast(sizeof(AudioClip));
	if (!clipMemory) {
		return nullptr;
	}

	AudioClip* newClip = new (clipMemory) AudioClip(*modelStack->song);
	Error error = newClip->setOutput(modelStack->addTimelineCounter(newClip), this);

	// A Clip without param collections would crash as soon as its params are accessed. Bail in all builds - the
	// caller handles NULL as insufficient RAM.
	if (error != Error::NONE || !newClip->paramManager.summaries[0].paramCollection) {
		if constexpr (ALPHA_OR_BETA_VERSION) {
			deluge::contract::check(error != Error::NONE, "E422"_f);
		}
		newClip->~AudioClip();
		delugeDealloc(clipMemory);
		return nullptr;
	}

	return newClip;
}

bool AudioOutput::wantsToBeginArrangementRecording() {
	return (playedInputChannel() > AudioInputChannel::NONE && Output::wantsToBeginArrangementRecording());
}

bool AudioOutput::setActiveClip(ModelStackWithTimelineCounter* modelStack, PgmChangeSend maySendMIDIPGMs) {
	if (activeClip
	    && (!modelStack || activeClip != modelStack->getTimelineCounter()
	        || (playbackHandler.playbackState && currentPlaybackMode == &arrangement))) {
		((AudioClip*)activeClip)->unassignVoiceSample(false);
	}
	bool clipChanged = Output::setActiveClip(modelStack, maySendMIDIPGMs);

	if (clipChanged) {
		bindPlayer();
	}

	return clipChanged;
}

deluge::players::OwnerPlayers AudioOutput::playersFor(Clip& clip) {
	return {.instance = track_player_.plays(clip.paramManager) ? &track_player_ : nullptr};
}

void AudioOutput::bindPlayer() {
	auto* sets = activeClip != nullptr
	                 ? &activeClip->paramManager
	                 : static_cast<ParamManagerForTimeline*>(deluge::bridge::held_params(*this, nullptr));
	deluge::players::bindTo(track_player(), sets, activeClip != nullptr,
	                        deluge::players::positionOf(activeClip, nullptr), deluge::players::ownerKeyOf(*this));
	AudioEngine::mustUpdateReverbParamsBeforeNextRender = true;
}

bool AudioOutput::isSkippingRendering() {
	return playedMode() == AudioOutputMode::player && (!activeClip || !((AudioClip*)activeClip)->voiceSample);
}

AudioOutputMode AudioOutput::playedMode() const {
	if (deluge::memory::onRenderTier()) {
		return static_cast<AudioOutputMode>(played().audio_mode);
	}
	return doc() != nullptr ? static_cast<AudioOutputMode>(doc()->audio->audio_mode) : modeUnbound_;
}

AudioInputChannel AudioOutput::playedInputChannel() const {
	if (deluge::memory::onRenderTier()) {
		return played().input_channel;
	}
	return doc() != nullptr ? static_cast<AudioInputChannel>(doc()->audio->input_channel) : inputChannelUnbound_;
}

Output* AudioOutput::playedSource() const {
	return deluge::memory::onRenderTier() ? played().recording_from : outputRecordingFrom;
}
