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

#pragma once

#include "definitions_cxx.hpp"
#include "model/fx/effects_owner.h"
#include "model/fx/reverb_candidate.h"
#include "model/fx/track_channel.h"
#include "model/output.h"
#include "processing/players/player_block.h"
#include "processing/players/sound_player.h"
#include "util/misc.h"
import std.compat;
import deluge.dsp.core;
import deluge.instruments.classic.audio.modulation;

class ModelStackWithTimelineCounter;

/// Player: plays back a file or samples from input without monitoring
/// Sampler: Monitoring is enabled but disabled after recording. Overdubbing creates a new clip.
/// Looper/FX: monitoring always enabled. Overdubbing overdubs the existing audio
enum class AudioOutputMode : uint8_t { player, sampler, looper };
constexpr int kNumAudioOutputModes = 3;
AudioOutputMode stringToAOMode(char const* string);
char const* aoModeToString(AudioOutputMode mode);

class AudioOutput final : public Output {
public:
	AudioOutput();
	~AudioOutput() override;
	/// @brief Takes @p other's channel strip (TrackChannel::cloneFrom), input and mode, as a cloned audio track does.
	/// @param other The audio track cloned from.
	void cloneFrom(AudioOutput* other);
	/// @brief The track's channel strip: its chain, the chain's settings and its view.
	/// @return The channel.
	[[nodiscard]] deluge::model::TrackChannel& channel() { return channel_; }
	[[nodiscard]] const deluge::model::TrackChannel& channel() const { return channel_; }
	[[nodiscard]] std::optional<deluge::model::EffectsOwner> effectsOwner() { return channel_.asEffectsOwner(); }

	void renderOutput(ModelStack* modelStack, std::span<StereoSample> buffer, deluge::dsp::Q<31>* reverbBuffer,
	                  int32_t reverbAmountAdjust, int32_t sideChainHitPending, bool shouldLimitDelayFeedback,
	                  bool isClipActive) override;

	void resetEnvelope();
	bool matchesPreset(OutputType otherType, int32_t channel, int32_t channelSuffix, char const* otherName,
	                   char const* dirPath) override {
		return false;
	};

	void cutAllSound() override;
	Error readFromFile(Deserializer& reader, Song* song, Clip* clip, int32_t readAutomationUpToPos) override;
	bool writeDataToFile(Serializer& writer, Clip* clipForSavingOutputOnly, Song* song) override;
	void deleteBackedUpParamManagers(Song* song) override;
	void bindPlayer() override;
	/// @brief What this output's own chain plays, held for the render.
	[[nodiscard]] deluge::players::TrackPlayer& track_player() { return track_player_; }
	[[nodiscard]] const deluge::players::TrackPlayer* trackPlayer() const override { return &track_player_; }
	/// @brief [render] The track's player where it plays @p clip's sets.
	[[nodiscard]] deluge::players::OwnerPlayers playersFor(Clip& clip) override;
	bool setActiveClip(ModelStackWithTimelineCounter* modelStack,
	                   PgmChangeSend maySendMIDIPGMs = PgmChangeSend::ONCE) override;
	bool isSkippingRendering() override;
	[[nodiscard]] deluge::model::ReverbCandidate reverbCandidate(deluge::model::ReverbCandidate best) override;

	char const* getXMLTag() override { return "audioTrack"; }

	deluge::instruments::classic::audio::modulation::Envelope envelope;

	deluge::dsp::Q<31> amplitudeLastTime{};

	int32_t overrideAmplitudeEnvelopeReleaseRate{};

	/// Only used during loading - index changes as outputs are added/removed and this won't get updated. Pointer stays
	/// accurate through those changes.
	///
	/// int16 so it packs nicely with `echoing` below
	int16_t outputRecordingFromIndex{-1}; // int16 so it fits with the bool and mode

	/// @brief [interaction] Set the track's mode: in its record when it has one, else in what it holds unbound; then
	///        the monitoring it implies follows.
	void setMode(AudioOutputMode newMode);
	/// @brief [interaction] Set the track's input channel: in its record when it has one (a channel the record has
	///        no word for is not kept), else in what it holds unbound.
	void setInputChannel(AudioInputChannel channel);
	/// @copydoc Output::seedDocOutputIdentity
	void seedDocOutputIdentity() override;
	/// @copydoc Output::recordUnboundSettings
	void recordUnboundSettings() override;
	/// @copydoc Output::projectRecord
	/// The source and its monitoring follow the record (followSource()); the effects play the record's chain.
	void projectRecord(Song& song) override;
	/// @brief [interaction] The track recorded from is the one the record names in @p song (the one it holds, while
	///        it has no record): the old source's monitoring given back, the new one's claimed in a looper or sampler
	///        mode.
	void followSource(Song& song);

	Output* getOutputRecordingFrom() override { return outputRecordingFrom; }
	/// @return [audio] [interaction] The track's mode: on the render as the take published it, else its record's
	///         (what it holds while it has none).
	[[nodiscard]] AudioOutputMode playedMode() const;
	/// @return [audio] [interaction] The track's input, as playedMode() reads.
	[[nodiscard]] AudioInputChannel playedInputChannel() const;
	/// @return [audio] [interaction] The track it records from, as playedMode() reads; nullptr for none.
	[[nodiscard]] Output* playedSource() const;
	void clearRecordingFrom() override { setOutputRecordingFrom(nullptr); }
	/// The most tracks a chain of record-from links may hold behind a track: each renders the one it records from
	/// inside its own render, so a long chain overflows the stack as a cycle does (main #5385).
	static constexpr int32_t kMaxRecordFromChain = 8;
	// Specific-track recording only makes sense from another audio-capable output, and never from one that (directly or
	// through a chain of tracks) records from us - rendering a cycle recurses until the stack overflows - or that would
	// put more than kMaxRecordFromChain tracks behind us.
	bool canRecordFrom(Output* source) const {
		if (!source || source->type == OutputType::MIDI_OUT || source->type == OutputType::CV) {
			return false;
		}
		Output* link = source;
		for (int32_t depth = 0; link != nullptr; depth++) {
			if (link == this || depth >= kMaxRecordFromChain) {
				return false;
			}
			link = link->getOutputRecordingFrom();
		}
		return true;
	}
	/// @brief [interaction] Record from @p toRecordfrom (none for a source it can't record from): in the record when
	///        the track has one; then the source and its monitoring follow.
	void setOutputRecordingFrom(Output* toRecordfrom) {
		if (toRecordfrom && !canRecordFrom(toRecordfrom)) {
			// Can happen from bad save files or stale UI state.
			toRecordfrom = nullptr;
		}
		follow(toRecordfrom);
		recordRecordingFrom();
	}

	/// Give up the monitoring duty on outputRecordingFrom, but only if we're the one currently holding it. Several
	/// AudioOutputs can record from the same output (e.g. an overdub cloned from a sampler), and only the monitoring
	/// one suppresses that output's own rendering in the song - clearing another's claim would render it twice.
	void releaseMonitoringClaim() {
		if (outputRecordingFrom && outputRecordingFrom->getOutputRecordingThis() == this) {
			outputRecordingFrom->setRenderingToAudioOutput(false, nullptr);
		}
	}

	/// If we are a SAMPLER or a LOOPER then we're monitoring the audio, so tell the other output that we're in charge
	/// of rendering.
	void updateMonitoringClaim() {
		if (outputRecordingFrom && playedMode() != AudioOutputMode::player) {
			outputRecordingFrom->setRenderingToAudioOutput(true, this);
		}
		else {
			releaseMonitoringClaim();
		}
	}

	/// @brief Off the song's list: the monitoring duty given back, and the track recorded from kept by its record's id
	///        alone, since that track may leave the song while this one is off the list.
	void letGoOfSource();
	/// @brief Back on @p song's list: the track recorded from is the one the record names, monitored again in a looper
	///        or sampler mode.
	void takeUpSource(Song& song);

	/// @brief The mode @p offset steps from this one, wrapping.
	[[nodiscard]] AudioOutputMode scrolledMode(int offset) const {
		auto modeInt = (util::to_underlying(playedMode()) + offset) % kNumAudioOutputModes;
		return static_cast<AudioOutputMode>(std::clamp<int>(modeInt, 0, kNumAudioOutputModes - 1));
	}

private:
	/// @brief Record from @p source: the old source's monitoring given back, the new one's claimed in a looper or
	///        sampler mode.
	void follow(Output* source) {
		releaseMonitoringClaim();
		outputRecordingFrom = source;
		updateMonitoringClaim();
	}

	AudioInputChannel inputChannelUnbound_{AudioInputChannel::UNSET}; ///< the input while the track has no record
	AudioOutputMode modeUnbound_{AudioOutputMode::player};            ///< the mode while the track has no record

protected:
	Clip* createNewClipForArrangementRecording(ModelStack* modelStack) override;
	bool wantsToBeginArrangementRecording() override;
	bool willRenderAsOneChannelOnlyWhichWillNeedCopying();

	/// returns true for loopers and samplers without a file
	bool modeAllowsMonitoring() const;
	/// The record's copy of the track this one records from, by id.
	void recordRecordingFrom();
	/// Which output to record from. Only valid when inputChannel is AudioInputChannel::SPECIFIC_OUTPUT.
	Output* outputRecordingFrom{nullptr};

private:
	/// @brief Renders the audio track's active clip (its sample, or its input while monitoring) into its channel's
	/// buffer.
	/// @param modelStack The track's model stack; its timeline counter may be null.
	/// @param render The channel's buffer, zeroed; the clip renders into it.
	/// @param bufferToTransferTo Where to render instead of @p render, or null; the channel passes null.
	/// @param reverbBuffer The song's reverb send buffer.
	/// @param adjustments The track's pitch adjust and the record source's reverb send scaling; read only if the clip
	/// or the record source renders.
	/// @param sideChainHitPending The sidechain hit pending this block, Q31; 0 for none.
	/// @param shouldLimitDelayFeedback Whether a delay's feedback is capped below self-oscillation.
	/// @param isClipActive Whether the track's active clip plays.
	/// @param amplitudeAtStart The clip's amplitude at the block's start, Q30: the monitored input's gain, and, times
	/// the envelope, the sample reader's amplitude. The channel passes an eighth.
	/// @param amplitudeAtEnd The clip's amplitude at the block's end, Q30.
	/// @return Whether the clip rendered.
	bool renderContent(ModelStackWithTimelineCounter* modelStack, std::span<StereoSample> render,
	                   int32_t* bufferToTransferTo, deluge::dsp::Q<31>* reverbBuffer,
	                   deluge::model::RenderAdjustments& adjustments, int32_t sideChainHitPending,
	                   bool shouldLimitDelayFeedback, bool isClipActive, deluge::dsp::Q<30> amplitudeAtStart,
	                   deluge::dsp::Q<30> amplitudeAtEnd);
	/// The audio track's channel strip: the chain its clip renders into, its settings and view.
	deluge::model::TrackChannel channel_;

private:
	deluge::players::TrackPlayer track_player_{*this}; ///< see track_player()
};
