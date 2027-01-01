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
#include "definitions.h"
#include "definitions_cxx.hpp"
#include "libdeluge/system.h"
#include "memory/heaps.h"
#include "model/clip/instrument_clip.h"
#include "model/instrument/instrument.h"
#include "model/instrument/kit.h"
#include "model/model_stack.h"
#include "model/note/note_row.h"
#include "model/note/row_params.h"
#include "model/project_bridge/param_held.h"
#include "model/song/clip_iterators.h"
#include "model/song/song.h"
#include "model/topology/render_walk.h"
#include "modulation/params/lane_publication.h"
#include "modulation/params/param_manager.h"
#include "playback/playback_handler.h"
#include "processing/audio_output.h"
#include "processing/engines/audio_engine.h"
#include "processing/players/active_clip_sets.h"
#include "processing/players/binding.h"
#include "processing/players/clip_player.h"
#include "processing/players/param_reads.h"
#include "processing/players/played_set.h"
#include "processing/players/row_player.h"
#include "processing/players/sound_player.h"
#include "processing/sound/sound_drum.h"
#include "processing/sound/sound_instrument.h"

#include "project/lane_play.h"
#include "project/owner_key.h"
#include "project/param_address.h"
import std.compat;

namespace deluge::players {

#if ALPHA_OR_BETA_VERSION
uint32_t playerLateBinds = 0;
uint32_t playerDemandBinds = 0;
uint32_t playerManagerReads = 0;
std::array<uint32_t, std::to_underlying(ManagerReadSite::Count)> playerManagerReadsBy{};
uint32_t playerReactions = 0;
uint32_t soundLpfReactions = 0;
uint32_t playerTakeLoops = 0;
uint32_t playerTakeLoopChanges = 0;
#endif
#ifdef DELUGE_HOST
uint32_t playerStaleBindings = 0;
uint32_t playerRoomMisses = 0;
uint32_t playerOwnerMismatches = 0;
#endif

void noteManagerRead(ManagerReadSite site) {
#if ALPHA_OR_BETA_VERSION
	if (memory::onRenderTier()) {
		playerManagerReads++;
		playerManagerReadsBy[std::to_underlying(site)]++;
	}
#endif
}

bool onRenderTier() {
	return memory::onRenderTier();
}

bool OwnerPlayers::has_automation() const {
	return (instance != nullptr && instance->has_automation())
	       || (clip != nullptr && (row_id ? clip->has_automation_of_id(*row_id) : clip->has_automation_of(row)));
}

void OwnerPlayers::pingponged() const {
	if (instance != nullptr) {
		instance->pingponged_all();
	}
	if (clip != nullptr) {
		if (row_id) {
			clip->pingponged_of_id(*row_id);
		}
		else {
			clip->pingponged_of(row);
		}
	}
}

std::optional<int32_t> OwnerPlayers::advance(const Advance& advance) const {
	std::optional<int32_t> next;
	const auto earliest = [&](std::optional<int32_t> ticks) {
		if (ticks) {
			next = std::min(next.value_or(*ticks), *ticks);
		}
	};
	if (instance != nullptr) {
		earliest(instance->advance(advance));
	}
	if (clip != nullptr) {
		earliest(row_id ? clip->advance_of_id(*row_id, advance) : clip->advance_of(row, advance));
	}
	return next;
}

bool songParamsAutomated(::Song& song) {
	TrackPlayer& player = song.track_player();
	if (player.plays(song.paramManager)) {
		return player.has_automation();
	}
	// No block has bound the song's player yet (playBlock binds it at the next): the manager's word, counted
	noteManagerRead(ManagerReadSite::TickAutomation);
	return song.paramManager.mightContainAutomation();
}

std::optional<int32_t> stepSongParams(::Song& song, int32_t ticksSinceLast) {
	TrackPlayer& player = song.track_player();
	if (!player.plays(song.paramManager)) {
		return std::nullopt; // nothing plays the song's sets yet: there is nothing to step
	}
	alignas(ModelStackWithThreeMainThings) char memory[MODEL_STACK_MAX_SIZE];
	const ModelStackWithThreeMainThings& stack = *song.addToModelStack(setupModelStackWithSong(memory, &song));
	return player.advance(advanceAt(stack, ticksSinceLast, false, false, true));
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
		const int32_t length = row->heard_loop_length();
		const RowPlayView view = row_play_view(*static_cast<InstrumentClip*>(clip), *row);
		return {.pos = view.pos, .length = length != 0 ? length : clip->loopLength(), .reversed = view.reversed};
	}
	return {.pos = clip->lastProcessedPos, .length = clip->loopLength(), .reversed = clip->currentlyPlayingReversed};
}

Position positionOf(InstrumentClip& clip, int32_t slot) {
	const std::optional<SlotPlay> row = clip.player().slot_play(slot);
	if (row && row->independent) {
		return {.pos = row->pos, .length = row->length, .reversed = row->reversed};
	}
	return {.pos = clip.lastProcessedPos, .length = clip.loopLength(), .reversed = clip.currentlyPlayingReversed};
}

namespace {

/// Whether @p manager's sets are gone (a box a relink or a removal retired, which a published table may still name):
/// a bind skips them (ParamCollection::gone()).
bool sets_gone(ParamManagerForTimeline& manager) {
	const ParamCollection* first = manager.summaries[0].paramCollection;
	return first != nullptr && first->gone();
}

template <class Player, class Sources>
void bind_with(Player& player, ParamManagerForTimeline* manager, bool of_clip, const Position& at,
               const std::optional<project::OwnerKey>& owner, Sources (*sources_of)(ParamManagerForTimeline&)) {
	// The render reads only published lanes. A set it reaches already (bound to a player) has its lanes carried by
	// the batch, with the rows the same operations changed. One it reaches first here is built before the render is
	// held off (the build allocates) and installed inside the bind's hold: one whose snapshot is its lanes keeps it,
	// one whose lanes moved with no walk to see it (held back, or hibernating) takes them now. The render's own late
	// bind finds what is published.
	const bool gone = manager != nullptr && sets_gone(*manager);
	modulation::DirectInstall first;
	if (!memory::onRenderTier() && manager != nullptr && !gone) {
		for (ParamCollectionSummary& summary : manager->summaries) {
			if (summary.paramCollection == nullptr) {
				break;
			}
			if (summary.paramCollection->binding() == nullptr) {
				(void)first.build(*summary.paramCollection, *manager);
			}
		}
	}
	// A bind is many writes the render must not see half made: on the interaction tier the render is held off
	std::optional<AudioExcludedSection> section;
	if (!memory::onRenderTier()) {
		section.emplace();
		first.install(modulation::DirectInstall::Reach::Held);
	}
	if (manager == nullptr || gone || !manager->containsAnyMainParamCollections()) {
		player.unbind();
		return;
	}
	Bound<Sources> sources;
	Sources& made = of_clip ? sources.clip : sources.track;
	made = sources_of(*manager);
	made.owner = owner;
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

/// Call @p visit with each sound-family player of @p song, the sets its instance renders from, where it stands (a
/// callable, worked out only when needed), and its switch routine.
template <class Visit>
void forEachPlayer(::Song& song, Visit visit) {
	deluge::model::for_each_output(song, [&](Output& each) {
		Output* const output = &each;
		Clip* clip = output->getActiveClip();
		if (output->type == OutputType::SYNTH) {
			auto& synth = *static_cast<SoundInstrument*>(output);
			visit(
			    synth.player(), own_sets(*output), [&] { return positionOf(clip, nullptr); },
			    [&] { synth.bindPlayer(); });
		}
		else if (output->type == OutputType::KIT) {
			auto& kit = *static_cast<Kit*>(output);
			visit(
			    kit.track_player(), own_sets(*output), [&] { return positionOf(clip, nullptr); },
			    [&] { kit.bindTrack(); });
			auto* kit_clip = static_cast<InstrumentClip*>(clip);
			if (kit_clip != nullptr && kit_clip->player().plays_published()) {
				// The drums the clip plays, by its row players (a drum with no row is not rendered while it plays)
				ClipPlayer& rows = kit_clip->player();
				for (RowPlayer& row : rows.row_players()) {
					if (row.pending || row.params == nullptr || row.drum == nullptr
					    || row.drum->type != DrumType::SOUND) {
						continue;
					}
					auto& sound = *static_cast<SoundDrum*>(row.drum);
					const int32_t slot = rows.slot_of(row);
					visit(
					    sound.player(), &row.params->manager, [&] { return positionOf(*kit_clip, slot); },
					    [&] { kit.bindDrum(sound); });
				}
			}
			else if (kit_clip != nullptr) {
				// The drums the clip plays, by its rows (a drum with no row is not rendered while it plays)
				for (NoteRow& row : kit_clip->noteRows) {
					if (row.drum == nullptr || row.drum->type != DrumType::SOUND) {
						continue;
					}
					auto& sound = *static_cast<SoundDrum*>(row.drum);
					visit(
					    sound.player(), &row.params(), [&] { return positionOf(clip, &row); },
					    [&] { kit.bindDrum(sound); });
				}
			}
			else {
				for (Drum* drum : kit.drums()) {
					if (drum->type == DrumType::SOUND) {
						auto& sound = *static_cast<SoundDrum*>(drum);
						visit(
						    sound.player(), sound.clipless_params(), [] { return positionOf(nullptr, nullptr); },
						    [&] { kit.bindDrum(sound); });
					}
				}
			}
		}
		else if (output->type == OutputType::AUDIO) {
			auto& audio = *static_cast<AudioOutput*>(output);
			visit(
			    audio.track_player(), own_sets(*output), [&] { return positionOf(clip, nullptr); },
			    [&] { audio.bindPlayer(); });
		}
	});
	// The sample preview's drum, on its own params
	if (AudioEngine::sampleForPreview != nullptr) {
		visit(
		    AudioEngine::sampleForPreview->player(), AudioEngine::paramManagerForSamplePreview,
		    [] { return positionOf(nullptr, nullptr); }, [] { AudioEngine::bindPreviewPlayer(); });
	}
}

/// Call @p visit with each instrument's expression player and the clip it should play (its active instrument clip).
template <class Visit>
void forEachClipPlayer(::Song& song, Visit visit) {
	deluge::model::for_each_output(song, [&](Output& each) {
		Output* const output = &each;
		if (output->type != OutputType::SYNTH && output->type != OutputType::KIT && output->type != OutputType::MIDI_OUT
		    && output->type != OutputType::CV) {
			return;
		}
		auto& instrument = *static_cast<Instrument*>(output);
		if (auto* clip = static_cast<InstrumentClip*>(output->getActiveClip())) {
			visit(instrument.active_sets(), *clip);
		}
	});
}

} // namespace

void bindTo(SoundPlayer& player, ParamManagerForTimeline* manager, bool of_clip, const Position& at,
            const std::optional<project::OwnerKey>& owner) {
	bind_with(player, manager, of_clip, at, owner, &soundSourcesOf);
}

void bindTo(TrackPlayer& player, ParamManagerForTimeline* manager, bool of_clip, const Position& at,
            const std::optional<project::OwnerKey>& owner) {
	bind_with(player, manager, of_clip, at, owner, &trackSourcesOf);
}

std::optional<project::OwnerKey> ownerKeyOf(const Output& output) {
	const Clip* clip = output.getActiveClip();
	if (clip != nullptr && clip->type == ClipType::AUDIO) {
		return project::OwnerKey{.owner = project::OwnerId::clip(clip->id())};
	}
	const std::optional<uint32_t> id = output.id();
	if (!id) {
		return std::nullopt;
	}
	return project::OwnerKey{.owner = project::OwnerId::instrument(*id),
	                         .clip_id = clip != nullptr ? std::optional{clip->id()} : std::nullopt};
}

void reserveExpressionRoom(::Song& song) {
	static uint32_t seen = ~0u;
	static const ::Song* seenSong = nullptr;
	const uint32_t changes = ParamCollection::anySetChanges();
	if (changes == seen && seenSong == &song) {
		return;
	}
	seen = changes;
	seenSong = &song;
	bool grew = false;
	for (Clip* clip : AllClips::everywhere(&song)) {
		if (clip->type != ClipType::INSTRUMENT || clip->output == nullptr) {
			continue;
		}
		auto& instrument_clip = *static_cast<InstrumentClip*>(clip);
		const auto rows = static_cast<int32_t>(std::ssize(instrument_clip.noteRows));
		(void)instrument_clip.player().reserve_rows(rows);
		const int32_t room = rowRoomFor(clip->output->type, rows);
		if (room > 0) {
			grew = static_cast<Instrument*>(clip->output)->active_sets().reserve_rows(room) || grew;
		}
	}
	if (grew) {
		// Rows a bind had no room for are taken at the render's next block start
		ParamCollection::noteSetChanged();
		seen = ParamCollection::anySetChanges();
	}
}

#ifdef DELUGE_HOST
namespace {
/// Count each bound player of @p song whose owner key names another owner than its owner names now.
void countOwnerMismatches(::Song& song) {
	const auto agree = [](const std::optional<project::OwnerKey>& held, const std::optional<project::OwnerId>& now) {
		if (held.has_value() != now.has_value() || (held && held->owner != *now)) {
			playerOwnerMismatches++;
		}
	};
	const auto ownerOf = [](const Output& output) -> std::optional<project::OwnerId> {
		const std::optional<project::OwnerKey> key = ownerKeyOf(output);
		return key ? std::optional{key->owner} : std::nullopt;
	};
	deluge::model::for_each_output(song, [&](Output& each) {
		Output* const output = &each;
		if (output->type == OutputType::SYNTH) {
			const SoundPlayer& player = static_cast<SoundInstrument*>(output)->player();
			if (player.bound()) {
				agree(player.sources().playing().owner, ownerOf(*output));
			}
		}
		else if (output->type == OutputType::KIT) {
			auto& kit = *static_cast<Kit*>(output);
			if (kit.track_player().bound()) {
				agree(kit.track_player().sources().playing().owner, ownerOf(*output));
			}
			for (Drum* drum : kit.drums()) {
				if (drum->type == DrumType::SOUND && static_cast<SoundDrum*>(drum)->player().bound()) {
					agree(static_cast<SoundDrum*>(drum)->player().sources().playing().owner,
					      drum->id() ? std::optional{project::OwnerId::drum(*drum->id())} : std::nullopt);
				}
			}
		}
		else if (output->type == OutputType::AUDIO) {
			const TrackPlayer& player = static_cast<AudioOutput*>(output)->track_player();
			if (player.bound()) {
				agree(player.sources().playing().owner, ownerOf(*output));
			}
		}
	});
}
} // namespace
#endif

void playBlock(::Song& song) {
#ifdef DELUGE_HOST
	countOwnerMismatches(song);
#endif
	// Nothing any set plays changed since the last block: the players have nothing to follow
	static uint32_t followed = ~0u;
	const uint32_t changes = ParamCollection::anySetChanges();
	const bool changed = changes != followed;
	followed = changes;
	// The song's own params: its track player, bound to the song's manager, its slots derived from the model (outside
	// automation mode its automated lanes play their bases: the song's manager is stepped only in the arranger).
	// Checked every block, as nothing may announce a song swapped in (a load publishes before an armed swap, whose old
	// song's blocks take the announcements)
	if (song.paramManager.containsAnyMainParamCollections() && !song.track_player().plays(song.paramManager)) {
		song.track_player().unbind();
		bindTo(song.track_player(), &song.paramManager, false,
		       Position{.pos = song.getLastProcessedPos(), .length = song.getLoopLength()},
		       project::OwnerKey{.owner = project::OwnerId::song()});
		if (!song.runtimeView.paramsInAutomationMode) {
			song.track_player().play_automated_bases();
		}
	}
	if (!changed) {
		// Nothing was published and no structure changed (a row, a drum, a clip's sets: each edit announces itself
		// through ParamCollection::noteSetChanged): every player already plays what it should, so no walk
#ifdef DELUGE_HOST
		forEachPlayer(song, [&](auto& player, ParamManagerForTimeline* manager, auto&&, auto&&) {
			if (manager != nullptr && manager->containsAnyMainParamCollections()
			    && (!player.plays(*manager) || !player.playsExpressionOf(*manager))) {
				playerStaleBindings++; // an edit that changed what a player should play without announcing it
			}
		});
		forEachClipPlayer(song, [&](ActiveClipSets& player, InstrumentClip& clip) {
			if (!player.plays(clip)) {
				playerStaleBindings++;
			}
		});
#endif
		return;
	}
	song.track_player().follow(Position{.pos = song.getLastProcessedPos(), .length = song.getLoopLength()});
	forEachClipPlayer(song, [&](ActiveClipSets& player, InstrumentClip& clip) {
		if (!player.plays(clip)) {
			player.bind(&clip); // its rows changed: the same sets keep where they stand, new rows join
		}
		player.follow(); // and what was published in the same window (a kept set's lanes may have moved)
	});
	forEachPlayer(song, [&](auto& player, ParamManagerForTimeline* manager, auto&& at, auto&& rebind) {
		if (manager == nullptr || !manager->containsAnyMainParamCollections() || sets_gone(*manager)) {
			return; // a gone set's player let go of it when it went (ParamCollection::mark_gone)
		}
		if (!player.plays(*manager)) {
#if ALPHA_OR_BETA_VERSION
			playerLateBinds++;
#endif
			rebind();
		}
		else if (changed) {
			player.follow(at()); // a moved row keeps its sets: the player plays on from them
			if (!player.playsExpressionOf(*manager)) {
				player.followExpression(*manager); // an expression set made or gone beside them (each announces)
			}
		}
	});
}

} // namespace deluge::players
