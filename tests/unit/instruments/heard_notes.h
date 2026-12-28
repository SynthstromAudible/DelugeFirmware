// Notes heard as they play: the song played and rendered as the audio routine plays and renders it, each note a sound
// plays heard as a voice starting and releasing.
#pragma once

#include "CppUTest/TestHarness.h"
#include "firmware_host.h"
#include "instruments.h"
#include "model/clip/deferred_note_ons.h"
#include "model/global_effectable/output_stage_gain.h"
#include "model/voice/voice.h"
#include "playback/playback_handler.h"
#include "processing/engines/audio_engine.h"
#include "util/waves.h"
#include <algorithm>
#include <format>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace heard_notes {
constexpr int32_t kSamplesPerTick = 2205; // The tests' tempo (Instruments)
constexpr size_t kRenderSize = 128;

// The velocity a voice was started with, from its velocity source (Voice::noteOn()).
inline int32_t velocityOf(Voice const& voice) {
	const int32_t source = voice.sourceValues[util::to_underlying(PatchSource::VELOCITY)];
	return source == 2147483647 ? 128 : (source / 33554432) + 64;
}

// A note heard: which sound played it, its note and velocity, and when its voice started and released, in ticks since
// playback started (or -1 if it's still sounding).
struct Heard {
	std::string sound;
	int32_t note;
	int32_t velocity;
	double on;
	double off;
};

// Each voice the sounds start, by the order it sounded in (Voice::orderSounded), and when it's released.
class Listener {
public:
	explicit Listener(std::vector<std::pair<std::string, Sound*>> sounds) : sounds_(std::move(sounds)) {}

	void startAt(uint32_t sample) { start_ = sample; }
	void listen(uint32_t now) {
		std::vector<uint32_t> present;
		for (auto const& [name, sound] : sounds_) {
			for (auto const& active : sound->voices()) {
				Voice const& voice = *active;
				present.push_back(voice.orderSounded);
				auto [it, added] = index_.try_emplace(voice.orderSounded, heard.size());
				if (added) {
					heard.push_back({.sound = name,
					                 .note = voice.noteCodeAfterArpeggiation,
					                 .velocity = velocityOf(voice),
					                 .on = ticks(now),
					                 .off = -1});
				}
				Heard& note = heard[it->second];
				if (note.off < 0 && voice.envelopes[0].state >= EnvelopeStage::RELEASE) {
					note.off = ticks(now);
				}
			}
		}
		for (auto const& [order, index] : index_) {
			if (heard[index].off < 0 && std::ranges::find(present, order) == present.end()) {
				heard[index].off = ticks(now);
			}
		}
	}
	// Each note heard, in the order they started: "<sound> <note> v<velocity> <on>-<off>".
	[[nodiscard]] std::string text() const {
		std::string out;
		for (Heard const& note : heard) {
			out += std::format("{}{}{} v{} {:.2f}-{:.2f}", out.empty() ? "" : ", ",
			                   note.sound.empty() ? "" : note.sound + " ", note.note, note.velocity, note.on, note.off);
		}
		return out.empty() ? "nothing" : out;
	}
	// Stops every voice and lets go of the voices' storage, which is made with the first voice and kept
	void silence() const {
		for (auto const& [name, sound] : sounds_) {
			sound->killAllVoices();
		}
		AudioEngine::VoicePool::get().clear();
	}

	std::vector<Heard> heard;

private:
	[[nodiscard]] double ticks(uint32_t now) const { return static_cast<double>(now - start_) / kSamplesPerTick; }
	std::vector<std::pair<std::string, Sound*>> sounds_;
	std::map<uint32_t, size_t> index_;
	uint32_t start_ = 0;
};

// One clip playing alone on the internal clock, as pressing play starts it, and rendered as the audio routine renders
// (AudioEngine::routine()): each render cut short at the song's next tick, which is actioned at its start, then the
// note-ons waiting for a voice started, then the clip's output rendered as the song renders it (Song::renderAudio()),
// once before playback starts as well.
// The song's other outputs aren't rendered: the audio output monitors an input, which the host hasn't got. The random
// numbers start afresh before each tick and each render, from where in the song it is (seedAt()), so what the arp
// draws depends only on when it draws: not on which tests ran before, nor on how many the voices drew before it, as
// their noise does while it's on.
class Playing {
public:
	Playing(Instruments& world, Clip* clip, Listener& listener) : world_(world), clip_(clip), listener_(listener) {
		for (int32_t i = 0; i < world.song->sessionClips.getNumElements(); ++i) {
			Clip* each = world.song->sessionClips.getClipAtIndex(i);
			each->activeIfNoSolo = each == clip;
		}
		firmware_host::voicesStart() = true;
		// The audio routine renders while playback is stopped too, as it did before play was pressed
		std::array<StereoSample, kRenderSize> buffer{};
		std::array<int32_t, kRenderSize> reverb{};
		seedAt(Stage::RENDER);
		render(buffer, reverb.data());
		AudioEngine::audioSampleTimer += kRenderSize;
		listener.startAt(AudioEngine::audioSampleTimer);
		playbackHandler.setupPlaybackUsingInternalClock();
	}
	~Playing() {
		playbackHandler.endPlayback();
		firmware_host::voicesStart() = false;
		listener_.silence();
	}
	Playing(const Playing&) = delete;
	Playing& operator=(const Playing&) = delete;
	Playing(Playing&&) = delete;
	Playing& operator=(Playing&&) = delete;

	// Plays and renders on for some ticks, listening after each render.
	void play(int32_t ticks) {
		const uint32_t end = AudioEngine::audioSampleTimer + (static_cast<uint32_t>(ticks) * kSamplesPerTick);
		std::array<StereoSample, kRenderSize> buffer{};
		std::array<int32_t, kRenderSize> reverb{};
		while (static_cast<int32_t>(end - AudioEngine::audioSampleTimer) > 0) {
			auto next = static_cast<uint32_t>(playbackHandler.timeNextTimerTickBig >> 32);
			bool swung = false;
			if (playbackHandler.swungTickScheduled
			    && static_cast<int32_t>(playbackHandler.scheduledSwungTickTime - next) < 0) {
				next = playbackHandler.scheduledSwungTickTime;
				swung = true;
			}
			if (static_cast<int32_t>(next - AudioEngine::audioSampleTimer) <= 0) {
				seedAt(Stage::TICK);
				if (swung) {
					playbackHandler.actionSwungTick();
					playbackHandler.scheduleSwungTick();
				}
				else {
					playbackHandler.actionTimerTick();
				}
				continue;
			}
			const uint32_t size = std::min({static_cast<uint32_t>(kRenderSize), next - AudioEngine::audioSampleTimer,
			                                end - AudioEngine::audioSampleTimer});
			DeferredNoteOns::sendWhatCanStart();
			std::ranges::fill(buffer, StereoSample{});
			std::ranges::fill(reverb, 0);
			seedAt(Stage::RENDER);
			render(std::span(buffer.data(), size), reverb.data());
			listener_.listen(AudioEngine::audioSampleTimer);
			AudioEngine::audioSampleTimer += size;
		}
	}

private:
	enum class Stage : uint32_t { RENDER, TICK };
	// The random numbers as they start at this point in the song, for a tick or a render
	void seedAt(Stage stage) const {
		const uint32_t point = ((AudioEngine::audioSampleTimer - started_) * 2) + util::to_underlying(stage);
		jcong = 380116160 ^ (point * 2654435761U); // From where util/waves.cpp starts them
	}
	void render(std::span<StereoSample> buffer, int32_t* reverb) {
		Song& song = *world_.song;
		const int32_t volume_post_fx =
		    getFinalParameterValueVolume(134217728,
		                                 cableToLinearParamShortcut(song.paramManager.getUnpatchedValueForRender(
		                                     deluge::modulation::params::UNPATCHED_VOLUME)))
		    >> kSongVolumeAdjustmentShift;
		std::array<char, MODEL_STACK_MAX_SIZE> memory{};
		const bool active = song.isClipActive(clip_);
		clip_->output->renderOutput(world_.stack(memory), buffer, reverb, volume_post_fx >> 1, 0, !active, active);
	}
	Instruments& world_;
	Clip* clip_;
	Listener& listener_;
	// When this started, as the audio routine counts samples
	uint32_t started_ = AudioEngine::audioSampleTimer;
};
} // namespace heard_notes
