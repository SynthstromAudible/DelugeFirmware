/*
 * Copyright © 2026 Synthstrom Audible Limited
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

#include "processing/players/player_block.h"
#include "memory/heaps.h"
#include "model/clip/instrument_clip.h"
#include "model/instrument/kit.h"
#include "model/model_stack.h"
#include "model/note/note_row.h"
#include "model/project_bridge/param_held.h"
#include "model/song/song.h"
#include "modulation/params/param_manager.h"
#include "playback/playback_handler.h"
#include "processing/audio_output.h"
#include "processing/engines/audio_engine.h"
#include "processing/sound/sound_drum.h"
#include "processing/sound/sound_instrument.h"

#include "board_config.h" // PLACE_SDRAM_TEXT: thread-mode work
#include <algorithm>
#include <optional>

namespace deluge::players {

#if ALPHA_OR_BETA_VERSION
uint32_t playerLateBinds = 0;
uint32_t playerDemandBinds = 0;
uint32_t playerManagerReads = 0;
uint32_t soundFamilyManagerSteps = 0;
uint32_t soundFamilyManagerTicks = 0;
uint32_t playerReactions = 0;
uint32_t soundLpfReactions = 0;
uint32_t playerTakeLoops = 0;
uint32_t playerTakeLoopChanges = 0;
#endif
#ifdef DELUGE_HOST
uint32_t playerStaleBindings = 0;
#endif

void noteManagerRead() {
#if ALPHA_OR_BETA_VERSION
	if (memory::onRenderTier()) {
		playerManagerReads++;
	}
#endif
}

namespace {
[[maybe_unused]] bool soundFamilySet(ParamCollection& collection) {
	// Any tier: a playback step is the render's work, which a host harness may run outside its render block. Only a
	// player's sets are ever played by one: an expression set never is
	return collection.playedByPlayers();
}
} // namespace

void noteManagerStep([[maybe_unused]] ParamCollection& collection) {
#if ALPHA_OR_BETA_VERSION && defined(DELUGE_HOST)
	if (soundFamilySet(collection)) {
		soundFamilyManagerSteps++;
	}
#endif
}

void noteManagerTick([[maybe_unused]] ParamCollection& collection) {
#if ALPHA_OR_BETA_VERSION && defined(DELUGE_HOST)
	if (soundFamilySet(collection)) {
		soundFamilyManagerTicks++;
	}
#endif
}

bool onRenderTier() {
	return memory::onRenderTier();
}

Binding* playerOf(ParamManagerForTimeline& manager) {
	ParamCollection* first = manager.summaries[0].paramCollection;
	return first != nullptr ? first->binding() : nullptr;
}

std::optional<int32_t> stepParams(ParamManagerForTimeline& manager, ModelStackWithThreeMainThings& stack,
                                  int32_t ticksSinceLast, bool reversed, bool didPingpong, bool mayInterpolate) {
	Binding* player = playerOf(manager);
	if (player == nullptr) {
		if (!manager.mightContainAutomation()) {
			return std::nullopt;
		}
		manager.processCurrentPos(&stack, ticksSinceLast, reversed, didPingpong, mayInterpolate);
		return manager.ticksTilNextEvent;
	}
	std::optional<int32_t> next;
	if (manager.expressionMightContainAutomation()) {
		manager.processCurrentPos(&stack, ticksSinceLast, reversed, didPingpong, mayInterpolate,
		                          manager.expressionSummaryIfAny());
		next = manager.ticksTilNextEvent;
	}
	if (const std::optional<int32_t> played =
	        player->advance(advanceAt(stack, ticksSinceLast, reversed, didPingpong, mayInterpolate))) {
		next = std::min(next.value_or(*played), *played);
	}
	return next;
}

bool paramsToTick(ParamManagerForTimeline& manager) {
	if (playerOf(manager) != nullptr) {
		return manager.expressionInterpolating();
	}
	for (ParamCollectionSummary* summary = manager.summaries; summary->paramCollection != nullptr; summary++) {
		if (std::ranges::any_of(summary->whichParamsAreInterpolating, [](uint32_t word) { return word != 0u; })) {
			return true;
		}
	}
	return false;
}

void tickParams(ParamManagerForTimeline& manager, ModelStackWithThreeMainThings& stack, int32_t samples) {
	if (playerOf(manager) != nullptr) {
		if (ParamCollectionSummary* expression = manager.expressionSummaryIfAny()) {
			manager.tickSamples(samples, &stack, expression);
		}
	}
	else {
		manager.tickSamples(samples, &stack);
	}
}

project::lane_play::Recording recordingAt(const ModelStackWithNoteRow& stack) {
	namespace lane_play = project::lane_play;
	const bool recording = playbackHandler.isCurrentlyRecording();
	return {
	    .active = recording,
	    .arranging_song =
	        playbackHandler.recording == RecordingMode::ARRANGEMENT && stack.getTimelineCounter() == stack.song,
	    .ticks_to_clear = recording ? static_cast<int32_t>((uint16_t)lane_play::kSamplesToClearAfterRecord
	                                                       / playbackHandler.getTimePerInternalTick())
	                                : 0,
	    .cut_pos = recording ? stack.getPosAtWhichPlaybackWillCut() : 0,
	};
}

Advance advanceAt(const ModelStackWithNoteRow& stack, int32_t ticksSinceLast, bool reversed, bool didPingpong,
                  bool mayInterpolate) {
	return {.ticks_since_last = ticksSinceLast,
	        .at = {.pos = stack.getLastProcessedPos(),
	               .length = stack.getLoopLength(),
	               .reversed = reversed,
	               .pingponged = didPingpong,
	               .may_interpolate = mayInterpolate},
	        .recording = recordingAt(stack)};
}

Position positionOf(Clip* clip, NoteRow* row) {
	if (clip == nullptr) {
		return {};
	}
	if (row != nullptr && row->hasIndependentPlayPos()) {
		const int32_t length = row->loopLengthIfIndependent();
		return {.pos = row->lastProcessedPosIfIndependent,
		        .length = length != 0 ? length : clip->loopLength(),
		        .reversed = row->currentlyPlayingReversedIfIndependent};
	}
	return {.pos = clip->lastProcessedPos, .length = clip->loopLength(), .reversed = clip->currentlyPlayingReversed};
}

namespace {

template <class Player, class Sources>
void bind_with(Player& player, ParamManagerForTimeline* manager, bool of_clip, const Position& at,
               Sources (*sources_of)(ParamManagerForTimeline&)) {
	// A bind is many writes the render must not see half made: on the interaction tier the render is held off
	std::optional<AudioExcludedSection> section;
	if (!memory::onRenderTier()) {
		section.emplace();
	}
	if (manager == nullptr || !manager->containsAnyMainParamCollections()) {
		player.unbind();
		return;
	}
	Bound<Sources> sources;
	(of_clip ? sources.clip : sources.track) = sources_of(*manager);
	player.bind(sources, at);
}

/// The sets an output's own player plays: its active clip's, else its clipless set (the held-set lookup only when it
/// has none: it searches, and this runs every block).
ParamManagerForTimeline* own_sets(Output& output) {
	if (Clip* clip = output.getActiveClip()) {
		return &clip->paramManager;
	}
	if (ParamManagerForTimeline* clipless = output.clipless_params()) {
		return clipless;
	}
	return static_cast<ParamManagerForTimeline*>(bridge::held_params(output, nullptr));
}

/// Call @p visit with each sound-family player of @p song, the sets its instance renders from, its clip and row (where
/// it stands, worked out only when needed), and its switch routine.
template <class Visit>
void forEachPlayer(::Song& song, Visit visit) {
	for (Output* output = song.live.media.first_output; output != nullptr; output = output->next) {
		Clip* clip = output->getActiveClip();
		if (output->type == OutputType::SYNTH) {
			auto& synth = *static_cast<SoundInstrument*>(output);
			visit(synth.player(), own_sets(*output), clip, nullptr, [&] { synth.bindPlayer(); });
		}
		else if (output->type == OutputType::KIT) {
			auto& kit = *static_cast<Kit*>(output);
			visit(kit.track_player(), own_sets(*output), clip, nullptr, [&] { kit.bindTrack(); });
			if (clip != nullptr) {
				// The drums the clip plays, by its rows (a drum with no row is not rendered while it plays)
				for (NoteRow& row : static_cast<InstrumentClip*>(clip)->noteRows) {
					if (row.drum == nullptr || row.drum->type != DrumType::SOUND) {
						continue;
					}
					auto& sound = *static_cast<SoundDrum*>(row.drum);
					visit(sound.player(), &row.paramManager, clip, &row, [&] { kit.bindDrum(sound); });
				}
			}
			else {
				for (Drum* drum : kit.drums()) {
					if (drum->type == DrumType::SOUND) {
						auto& sound = *static_cast<SoundDrum*>(drum);
						visit(sound.player(), sound.clipless_params(), nullptr, nullptr, [&] { kit.bindDrum(sound); });
					}
				}
			}
		}
		else if (output->type == OutputType::AUDIO) {
			auto& audio = *static_cast<AudioOutput*>(output);
			visit(audio.track_player(), own_sets(*output), clip, nullptr, [&] { audio.bindPlayer(); });
		}
	}
}

} // namespace

void bindTo(SoundPlayer& player, ParamManagerForTimeline* manager, bool of_clip, const Position& at) {
	bind_with(player, manager, of_clip, at, &soundSourcesOf);
}

void bindTo(TrackPlayer& player, ParamManagerForTimeline* manager, bool of_clip, const Position& at) {
	bind_with(player, manager, of_clip, at, &trackSourcesOf);
}

void playBlock(::Song& song) {
	// Nothing any set plays changed since the last block: the players have nothing to follow
	static uint32_t followed = ~0u;
	const uint32_t changes = ParamCollection::anySetChanges();
	const bool changed = changes != followed;
	followed = changes;
	if (!changed) {
		// Nothing was published and no structure changed (a row, a drum, a clip's sets: each edit announces itself
		// through ParamCollection::noteSetChanged): every player already plays what it should, so no walk
#ifdef DELUGE_HOST
		forEachPlayer(song, [&](auto& player, ParamManagerForTimeline* manager, Clip*, NoteRow*, auto&&) {
			if (manager != nullptr && manager->containsAnyMainParamCollections()
			    && (!player.plays(*manager) || player.sources().playing().manager != manager)) {
				playerStaleBindings++; // an edit that changed what a player should play without announcing it
			}
			player.poison(); // a reader left reading the manager reads the sentinel, every block
		});
#endif
		return;
	}
	forEachPlayer(song, [&](auto& player, ParamManagerForTimeline* manager, Clip* clip, NoteRow* row, auto&& rebind) {
		if (manager == nullptr || !manager->containsAnyMainParamCollections()) {
			return;
		}
		if (!player.plays(*manager)) {
#if ALPHA_OR_BETA_VERSION
			playerLateBinds++;
#endif
			rebind();
		}
		else {
			if (player.sources().playing().manager != manager) {
				player.repoint(manager); // its row moved: the same sets, held elsewhere
			}
			if (changed) {
				player.follow(positionOf(clip, row));
			}
		}
#ifdef DELUGE_HOST
		player.poison(); // a reader left reading the manager reads the sentinel
#endif
	});
}

} // namespace deluge::players
