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
#include "model/clip/instrument_clip.h"
#include "model/instrument/kit.h"
#include "model/note/note_row.h"
#include "model/song/song.h"
#include "modulation/params/param_manager.h"
#include "processing/players/player_commands.h"
#include "processing/sound/sound_drum.h"
#include "processing/sound/sound_instrument.h"

namespace deluge::players {

#if ALPHA_OR_BETA_VERSION
uint32_t playerShadowBlocks = 0;
uint32_t playerShadowMismatches = 0;
ShadowMismatch playerShadowFirst{};
#endif

namespace {

/// Where @p clip (nullptr: none) stands, or @p row in it when the row plays on its own.
Position position_of(Clip* clip, NoteRow* row) {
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

/// Bind @p player to @p manager, the sets its instance renders from (a clip's or row's when @p of_clip, else the
/// clipless set), taking the manager's cursors; or, already bound to it, follow it.
template <class Player, class Sources>
void play(Player& player, ParamManagerForTimeline* manager, bool of_clip, const Position& at,
          Sources (*sources_of)(ParamManagerForTimeline&)) {
	if (manager == nullptr || !manager->containsAnyMainParamCollections()) {
		player.unbind();
		return;
	}
	if (player.bound() && player.sources().playing().manager == manager) {
		player.follow(at);
		return;
	}
	Bound<Sources> sources;
	(of_clip ? sources.clip : sources.track) = sources_of(*manager);
	player.bind(sources, at);
	player.adopt_cursors();
}

/// Call @p visit with each sound-family player of @p song and the sets its instance renders from.
template <class Visit>
void forEachPlayer(::Song& song, Visit visit) {
	for (Output* output = song.live.media.first_output; output != nullptr; output = output->next) {
		Clip* clip = output->getActiveClip();
		if (output->type == OutputType::SYNTH) {
			auto& synth = *static_cast<SoundInstrument*>(output);
			visit(synth.player(), clip != nullptr ? &clip->paramManager : output->clipless_params(), clip != nullptr,
			      position_of(clip, nullptr));
		}
		else if (output->type == OutputType::KIT) {
			auto& kit = *static_cast<Kit*>(output);
			visit(kit.track_player(), clip != nullptr ? &clip->paramManager : output->clipless_params(),
			      clip != nullptr, position_of(clip, nullptr));
			for (Drum* drum : kit.drums()) {
				if (drum->type != DrumType::SOUND) {
					continue;
				}
				auto& sound = *static_cast<SoundDrum*>(drum);
				NoteRow* row = clip != nullptr ? static_cast<InstrumentClip*>(clip)->getNoteRowForDrum(drum) : nullptr;
				visit(sound.player(), row != nullptr ? &row->paramManager : sound.clipless_params(), row != nullptr,
				      position_of(clip, row));
			}
		}
		else if (output->type == OutputType::AUDIO) {
			visit(output->track_player(), clip != nullptr ? &clip->paramManager : output->clipless_params(),
			      clip != nullptr, position_of(clip, nullptr));
		}
	}
}

} // namespace

void applyPlayerCommands(::Song& song) {
	PlayerCommand command;
	for (std::size_t n = 0; n < 64 && popPlayerCommand(command); n++) {
		forEachPlayer(
		    song, [&](auto& player, ParamManagerForTimeline* /*manager*/, bool /*of_clip*/, const Position& /*at*/) {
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
#endif
	forEachPlayer(song, [&](auto& player, ParamManagerForTimeline* manager, bool of_clip, const Position& at) {
		if constexpr (requires { player.bind(Bound<SoundSources>{}, at); }) {
			play(player, manager, of_clip, at, &soundSourcesOf);
		}
		else {
			play(player, manager, of_clip, at, &trackSourcesOf);
		}
#if ALPHA_OR_BETA_VERSION
		if (player.bound()) {
			const bool had = playerShadowFirst.collection != nullptr;
			mismatches += player.mismatches(&playerShadowFirst);
			if (!had && playerShadowFirst.collection != nullptr) {
				playerShadowFirst.block = playerShadowBlocks;
			}
		}
#endif
	});
#if ALPHA_OR_BETA_VERSION
	playerShadowBlocks++;
	playerShadowMismatches += mismatches;
#endif
}

} // namespace deluge::players
