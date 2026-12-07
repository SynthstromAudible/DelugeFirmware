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
#include "model/note/note_row.h"
#include "model/project_bridge/param_held.h"
#include "model/song/song.h"
#include "modulation/params/param_manager.h"
#include "processing/audio_output.h"
#include "processing/players/player_commands.h"
#include "processing/sound/sound_drum.h"
#include "processing/sound/sound_instrument.h"

namespace deluge::players {

#if ALPHA_OR_BETA_VERSION
uint32_t playerShadowBlocks = 0;
uint32_t playerShadowMismatches = 0;
uint32_t playerShadowSwitched = 0;
ShadowMismatch playerShadowFirst{};
uint32_t playerLateBinds = 0;
uint32_t playerManagerReads = 0;
uint32_t playerTakeLoops = 0;
uint32_t playerTakeLoopChanges = 0;
#endif

void noteManagerRead() {
#if ALPHA_OR_BETA_VERSION
	if (memory::onRenderTier()) {
		playerManagerReads++;
	}
#endif
}

bool onRenderTier() {
	return memory::onRenderTier();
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
	if (manager == nullptr || !manager->containsAnyMainParamCollections()) {
		player.unbind();
		return;
	}
	Bound<Sources> sources;
	(of_clip ? sources.clip : sources.track) = sources_of(*manager);
	player.bind(sources, at);
}

/// The sets an output's own player plays: its active clip's, else its clipless set.
ParamManagerForTimeline* own_sets(Output& output) {
	if (Clip* clip = output.getActiveClip()) {
		return &clip->paramManager;
	}
	return static_cast<ParamManagerForTimeline*>(bridge::held_params(output, nullptr));
}

/// Call @p visit with each sound-family player of @p song, the sets its instance renders from, and its switch routine.
template <class Visit>
void forEachPlayer(::Song& song, Visit visit) {
	for (Output* output = song.live.media.first_output; output != nullptr; output = output->next) {
		Clip* clip = output->getActiveClip();
		if (output->type == OutputType::SYNTH) {
			auto& synth = *static_cast<SoundInstrument*>(output);
			visit(synth.player(), own_sets(*output), [&] { synth.bindPlayer(); });
		}
		else if (output->type == OutputType::KIT) {
			auto& kit = *static_cast<Kit*>(output);
			visit(kit.track_player(), own_sets(*output), [&] { kit.bindTrack(); });
			for (Drum* drum : kit.drums()) {
				if (drum->type != DrumType::SOUND) {
					continue;
				}
				auto& sound = *static_cast<SoundDrum*>(drum);
				NoteRow* row = clip != nullptr ? static_cast<InstrumentClip*>(clip)->getNoteRowForDrum(drum) : nullptr;
				if (clip != nullptr && row == nullptr) {
					continue; // not rendered while this clip plays
				}
				visit(sound.player(), row != nullptr ? &row->paramManager : sound.clipless_params(),
				      [&] { kit.bindDrum(sound); });
			}
		}
		else if (output->type == OutputType::AUDIO) {
			visit(output->track_player(), own_sets(*output), [&] { output->bindPlayer(); });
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

void applyPlayerCommands(::Song& song) {
	PlayerCommand command;
	for (std::size_t n = 0; n < 64 && popPlayerCommand(command); n++) {
		forEachPlayer(song, [&](auto& player, ParamManagerForTimeline* /*manager*/, auto&& /*rebind*/) {
			if (player.bound() && player.serves(command)) {
				player.apply(command);
			}
		});
	}
}

void playBlock(::Song& song) {
	applyPlayerCommands(song);
#if ALPHA_OR_BETA_VERSION
	uint32_t mismatches = 0;
	int32_t switched = 0;
#endif
	forEachPlayer(song, [&](auto& player, ParamManagerForTimeline* manager, auto&& rebind) {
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
			player.follow({});
		}
#if ALPHA_OR_BETA_VERSION
		if (player.bound()) {
			const bool had = playerShadowFirst.collection != nullptr;
			mismatches += player.mismatches(&playerShadowFirst, switched);
			if (!had && playerShadowFirst.collection != nullptr) {
				playerShadowFirst.block = playerShadowBlocks;
			}
		}
#endif
	});
#if ALPHA_OR_BETA_VERSION
	playerShadowBlocks++;
	playerShadowMismatches += mismatches;
	playerShadowSwitched += static_cast<uint32_t>(switched);
#endif
}

} // namespace deluge::players
