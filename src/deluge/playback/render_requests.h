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
#pragma once

#include "base/notify/outcome.h"
#include "project/owner_key.h"

import std.compat;

class Clip;
class Song;
class Output;

/// The render's hand-over of interaction-owned work.
///
/// Playback runs on the render, and some of what it does changes state only the interaction tier owns: the gold
/// knobs' focus, MIDI follow's stored clips, the song load's arm, the display. The render never writes that state. It
/// posts a request, and the interaction tier does the work before its next job. Called on the interaction tier, the
/// same entry points do the work at once, so an immediate and an armed song swap run one code path.
namespace deluge::playback {

/// @brief The tempo a song swap kept playing (an external clock's, or one the swap was asked to keep), composed for the
///        incoming song's clock scale: the incoming song's record takes it on the swap's interaction side.
struct SwapTempo {
	uint64_t samples_per_timer_tick_big;
	int32_t clock_scale;
};

/// @brief [render] or [interaction] A song swap has taken @p outgoing out of play and made its successor current: do
///        the interaction tier's side of the swap.
///
/// That side is: stop the outgoing song's auditioning, let go of the gold knobs if they are on the outgoing song,
/// forget MIDI follow's stored clips from the outgoing song, tell the instrument load a song was made current, move the
/// song load's arm to "new song playing", and show the load's LOADING animation. On the interaction tier it is done at
/// once. On the render it is posted, and done before the interaction tier's next job: until then an interaction handler
/// the render preempted sees everything still naming @p outgoing, which stays alive until the interaction tier hands it
/// to AudioEngine::retire(Song*) -- which applies the requests first.
/// @param outgoing the song swapped out, or nullptr when there was none (it was already retired)
/// @param incoming the song the swap made current, whose record takes @p tempo on the interaction side
/// @param tempo the tempo the swap kept playing; none when the swap played the incoming song's own
void songSwappedOut(Song* outgoing, Song* incoming = nullptr, std::optional<SwapTempo> tempo = std::nullopt);

/// @brief [render] songSwappedOut() as the render calls it: posted, so the placement walk reaches none of the
///        interaction tier's side (PlaybackHandler::doSongSwapRendered()).
void songSwappedOutRendered(Song* outgoing, Song* incoming, std::optional<SwapTempo> tempo);

/// @brief [render] A repeat of the armed launch has passed and more remain: the interaction tier shows how many
///        (Session::showLaunchRepeatsRemaining()) at its next request run (Session::considerLaunchEvent()).
void launchRepeatCountedRendered();

/// @brief [render] The launch tick armed @p section next, with nothing to sync to: playback restarts on it
///        (Session::restartPlaybackOnSection()), done by the interaction tier at its next request run, after the
///        queue's, so a job later than the tick that found it. Ends and sets up playback, which the render never runs.
///        A newer request replaces one not yet run.
/// @param repeats the repeats the section is armed for
void sectionRestartWantedRendered(uint8_t section, int32_t repeats);
/// @brief [render] A MIDI transpose arrived on the render: post it, to be applied (MIDITranspose::doTranspose) at the
///        interaction tier's next request run. A transpose moves notes and records undo, which allocates, so it never
///        runs on the render; its amount is worked out from the key when it is applied, after any transposes before it.
///        A transpose posted before a song swap is dropped: it was the outgoing song's.
/// @param on   A note-on (a note-off changes nothing today).
/// @param note The note or CC value received.
void postMidiTranspose(bool on, int32_t note);

/// @brief [interaction] Do, in order, everything the render has asked for since the last call.
///
/// Called before every app-loop job (deluge_app_service()), by AudioEngine::retire(Clip*) and retire(Song*) before
/// they hand anything over (requests name only songs and clips), so no request is left naming an object once the
/// interaction tier has let go of it, and by each entry point above on the interaction tier before its own work.
/// Interaction tier only: it is the queue's one consumer.
void applyRenderRequests();

/// Interaction-owned state the render must not write, for the host harness's watch.
enum class InteractionOwned : uint8_t {
	MidiFollowStoredClips,  ///< MidiFollow's clipForLastNoteReceived
	LoadingAnimation,       ///< the display's working / loading animation
	InstrumentLoadNotified, ///< InstrumentLoad::songMadeCurrent()
	SongArm,                ///< SongLoader::arm_state()
	LoadSongFlag,           ///< SongLoader::deletedPartsOfOldSong
	Auditioning,            ///< Song::stopAllAuditioning()
	SongSettingsRecord,     ///< Song::writeSettings(): the song's settings record
	ClockMatch,             ///< deluge::project::Song::clock_match, the clock's match published on the model
	kCount,
};

#if defined(DELUGE_HOST)
/// @brief Host only: count a write to @p what, and count it as a render write when made on the audio tier while
///        watched. Called from the writers that are functions; the plain globals are watched per render block.
void noteInteractionOwnedWrite(InteractionOwned what);
/// @brief Host only: start or stop counting render writes to interaction-owned state, and reset the counts.
void watchRenderInteractionWrites(bool on);
/// @brief Host only: writes to @p what made by the render while watched.
int32_t renderInteractionWrites(InteractionOwned what);
/// @brief Host only: writes to @p what on any tier, watched or not.
int32_t interactionOwnedWrites(InteractionOwned what);
/// @brief Host only: fill the request queue at the render's next song swap, so the swap's place in it is lost and
///        only its own slot carries it.
void floodRenderRequestsAtNextSwap();
/// @brief Host only: how many of the render's requests found the queue full.
int32_t renderRequestOverflows();
/// @brief Host only: whether the outgoing song of the last swap whose interaction side ran still had an output
///        auditioning after it (1) or not (0), or -1 if no swap's side has run since the last call.
int32_t outgoingAuditioningAfterLastSwap();
/// @brief Host only: put around a render block; counts it as a render write to each plain global it changed.
///
/// Reads the song loader's arm state and SongLoader::deletedPartsOfOldSong, plain globals the interaction tier writes,
/// on the render: a harness probe for the single-executor golden_vt_render, not for use under the TSan lens, where it
/// would itself be a race.
class RenderBlockInteractionWatch {
public:
	RenderBlockInteractionWatch();
	~RenderBlockInteractionWatch();
	RenderBlockInteractionWatch(const RenderBlockInteractionWatch&) = delete;
	RenderBlockInteractionWatch& operator=(const RenderBlockInteractionWatch&) = delete;

private:
	bool watching_;
	deluge::base::notify::ArmState arm_{};
	bool armEngaged_ = false;
	bool loadSongFlag_ = false;
};

/// @brief Host only: start or stop counting the render blocks that change the knobs' published owner, and reset the
///        count. Off by default, so a threaded host render never reads it for this.
void watchRenderStackWrites(bool on);
/// @brief Host only: how many render blocks changed the knobs' published owner while watched.
int32_t renderStackWrites();
/// @brief Host only: put around a render block; counts it when the knobs' published owner differs at its end from its
///        start. A probe for the single-executor golden_vt_render, not for use under the TSan lens.
class RenderBlockStackWatch {
public:
	RenderBlockStackWatch();
	~RenderBlockStackWatch();
	RenderBlockStackWatch(const RenderBlockStackWatch&) = delete;
	RenderBlockStackWatch& operator=(const RenderBlockStackWatch&) = delete;

private:
	bool watching_;
	std::optional<project::OwnerKey> owner_before_;
};
#else
inline void noteInteractionOwnedWrite(InteractionOwned) {
}
#endif

} // namespace deluge::playback
