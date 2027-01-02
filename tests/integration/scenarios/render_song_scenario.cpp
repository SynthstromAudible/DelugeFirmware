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

/// @file
/// @brief Play a song as the device plays it: loaded through the real song loader, rendered in real time on the
/// audio tier, and reported with the evidence that each of those really happened.
///
/// Configured from the environment, so each gate is a registry entry:
///   - `RENDER_SONG`: the song's card path (required).
///   - `RENDER_BLOCKS`: the 128-frame blocks to render after playback starts (default 3000, about 8.7 s).
///   - `RENDER_REBUILD_DRUMS`: `1` replaces every drum with one built from its record once the song has loaded
///     (`harness::rebuild_every_drum`), so the render must be the loaded drums' (`drum-rebuild`).
///   - `RENDER_PCM_OUT`: where the harness writes the captured output (see `audio/host.rs`).
///   - `RENDER_FILL_DELAY_MS`, `RENDER_FILL_READ_US`: the storage model while playing -- how long the fill task waits
///   to
///     be scheduled, and how long each chunk's read takes. Both 0 by default.
///   - `RENDER_FILL_BURST`: `<start block>:<blocks>:<ms>`, a window of playback in which the fill task waits `ms`
///     instead: a song load or a large listing competing for the storage tier.
///   - `RENDER_STEREO`: `1` plugs headphones in from the scenario's start, so the app renders in stereo as the device
///     does through them (ping-pong delay alternates, panning applies). Mono otherwise, as through the device's
///     speaker.
///   - `RENDER_DELAY_SWITCH`: `<block>,<block>,...`, ascending: at each block, counted from playback's start, every
///     audio track's delay switches between analog and digital by the Edit a press of the gold knob on its delay
///     makes. None by default.
///   - `RENDER_MODFX_SWITCH`: `<block>:<type>[:<owner>],...`, ascending, each type as a file writes it: at each block,
///     counted from playback's start, the mod FX type of every audio track, or of the owner named (`master`, or the
///     outputs of that name: a synth, a kit, an audio track), is set to it by the Edit the mod FX type menu makes. None
///     by default.
///   - `RENDER_CLIP_RESIZE`: `<block>:<end|stretch>:<ticks>,...`, ascending: at each block, counted from playback's
///     start, the song's first audio clip is resized to @c ticks by the Edit its view's length gesture makes
///     (ResizeAudioClip): `end` drags the sample's end marker with the clip's end, `stretch` timestretches the sample
///     to the new length. None by default.
///   - `RENDER_PLAY_FROM`: `<tick>`: before the play press the arranger is scrolled to @c tick with its cross-screen
///     mode on, so the press starts playback there, as <> + play does. Unset by default.
///   - `RENDER_MODFX_CLEAR`: `<block>[:<owner>],...`, ascending: at each block, the mod FX memory of every audio
///     track, or of the owner named as for the switch, is cleared by model::clearModFXMemory, as a
///     sound's cut tail clears it (a chain's grain only once the render has made its processor). None by default.
///
/// Lines:
///   - `RS-LOADED name=<n> outputs=<k> view=<v> playing_clips=<c> notes=<m>`: the song that loaded, the view it
///     opened in (arrangement or session playback follows it), and the session clips set to play and their notes. A
///     failure unless the song loaded is the one asked for: a load that gives up leaves the previous song in place, and
///     a browser that cannot find the file loads the nearest one instead; either plays just as well.
///   - `RS-RENDER blocks=<n> stops=<k> first_stop=<b> voices_max=<v> direness_max=<d>`: blocks rendered since
///     playback started; how many times playback stopped, and at which block first (a failure if it stopped at all);
///     the most voices sounding at once; and the highest CPU direness seen, which culls voices when it rises.
///   - `RS-VOICES audio=<n> storage=<n> interaction=<n>`: sample-voice renders by tier during playback.
///   - `RS-TIER-SYNC-AUDIO total=<n>`: synchronous card calls the render made; the audio tier must make none.
///   - `RS-STREAM reads=<n>`: card reads while playing, which is the sample data streaming in.
///   - `RS-UNDERRUN wait=<n> unassign=<n>`: sample data playback needed and did not have.
///   - `RS-DELAY-OFF silenced=<n>`: blocks in which a delay that is OFF had feedback enough to sound and sound coming
///     in (deluge::effects::off_silenced_blocks); the check requires none.
///   - `RS-DELAY-ARENA shortfalls=<n> regions=<r> jobs=<j>`: tapes the render could not take from the host's tape
///     arena (the check requires none), the regions it holds at the end, and how often the render memory job ran.
///   - `RS-REACTIONS lpf=<n> patching=<n> arp_rate=<n> reverb_flag=<n> expression=<n> cc_send=<n>`: the reactions to
///     played values' changes, counted by kind whichever path made them; recorded with the render (`reactions`).
///   - `RS-PLAYER-READS manager_reads=<n> sound=<n> track=<n> song=<n> tick_automation=<n> tick_step=<n> arp=<n>
///     preview=<n> late_binds=<n>`: render reads of a manager, the sum and each site's (deluge::players::
///     ManagerReadSite); a failure on any site in kMustBeZero.
///   - `RS-PLAYER-ROOM misses=<n>`: row sets a clip player's bind had no room for; a failure on any.
///   - `RS-ADDRESS-INDEX render_lookups=<n> splits=<n>`: address lookups the render made, and lane lookups whose
///     address named another collection than the lane's (deluge::players::AddressIndex); a failure on any.
///   - `RS-PLAYER-BINDINGS stale=<n> owners=<n>`: blocks in which a player played other sets than its instance renders
///     from with no event announced, the walk playBlock no longer makes, and bound players whose owner key is not
///     their owner's now (host); a failure on any.
///   - `RS-STUTTER block=<b> begin|end owner=<o>` and `RS-STUTTER block=<b> rate=<v> owner=<o>`: a stutter begun or
///     ended, or its rate turned (RENDER_STUTTER, RENDER_STUTTER_RATE). After the run,
///     `RS-STUTTER applied=<n> asked=<m> stuttered=<k>`: a failure unless every begin and end was made, an owner
///     stuttered in some scenario tick, and the rate change asked for was made.
///   - `RS-RESIZE block=<b> kind=<k> length=<ticks> voice=<0|1> stretching=<0|1>`: the first audio clip resized at
///     block @c b (RENDER_CLIP_RESIZE), and whether it had a voice, and that voice a time stretcher, when the edit
///     applied. After the run, `RS-RESIZE applied=<n> asked=<m> live=<k>`: the resizes made, those asked for, and
///     those made while the voice stretched.
///   - `RS-PLAYFROM asked=<t> started=<s> late=<0|1>`: the tick playback was asked to start from (RENDER_PLAY_FROM),
///   the
///     tick the arrangement's playback started at, and whether an audio clip started late into its sample, which it
///     does only when playback starts part-way through it.
///   - `RS-TEMPO block=<b> bpm=<t>`: the song's tempo set at block @c b (RENDER_TEMPO).
///   - `RS-DELAY-SWITCH block=<b> analog=<0|1>`: one audio track's delay switched at block @c b, and its mode after.
///     Then, after the run, `RS-DELAY-SWITCH switches=<n> asked=<m> tracks=<k>`: a failure unless every switch asked
///     for switched exactly one audio track's delay.
///   - `RS-MODFX-SWITCH block=<b> type=<t> ring=<0|1> owner=<o>`: one owner's mod FX set to type @c t at block @c b,
///     and whether it holds a ring after. After the run, `RS-MODFX-SWITCH applied=<n> asked=<m> types=<t,...> ring=<r>
///     noring=<k>`: the track switches made, the switches asked for, the type each set in order, and how many left the
///     track holding a ring and how many holding none; a failure unless each switch set exactly one track's.
///   - `RS-MODFX-CLEAR block=<b> type=<t> ring=<0|1> owner=<o>`: one owner's comb mod FX memory cleared at block
///     @c b, its type @c t, and whether it held a ring, which the clear zeroes (otherwise it zeroes the phaser's
///     memories); `RS-MODFX-CLEAR block=<b> type=grainFX grain=1 owner=<o>` for a grain's. After the run,
///     `RS-MODFX-CLEAR applied=<n> asked=<m> ring=<r> noring=<k> grain=<g>`: the track clears made, the clears asked
///     for, how many comb clears cleared a ring and how many none, and how many cleared a grain; a failure unless each
///     clear cleared exactly one track's.
///   - `RS-REVERB-SWITCH block=<b> set=<setting>=<value> model=<0|1|2>`: the song's reverb setting changed at block
///     @c b as its menu changes it, and the model after. After the run, `RS-REVERB-SWITCH applied=<n> asked=<m>
///     models=<m,...>`: the switches made, the switches asked for, and the model after each in order; a failure
///     unless every switch asked for was applied.
///   - `RS-CAPTURE frames=<n> stereo=<0|1>`: frames captured, and whether headphones were plugged in. A failure if
///     the app rendered in the other width at any tick while playing.
///   - `RS-MODEL fill_delay_ms=<n> fill_read_us=<n> burst=<start>:<blocks>:<ms>`: the storage model it ran under.
///   - `RS-ALLOC render_allocations=<n>`: audio-tier allocations made while the output was captured, counted as
///     render_preset counts its own; a gate may hold it to a ceiling (`RENDER_ALLOC_MAX`, read by the check).
///   - `RS-MIDI-OUT messages=<n> hash=<16 hex>`, `RS-CV writes=<n> hash=<16 hex>`: every MIDI message and CV voltage
///     sent while the output was captured, counted and digested in order (util/output_trace.h); a gate may record them
///     (`RENDER_RECORD_OUTPUTS`, read by the check).
///   - `RS-RESULT failures=<n>`.

#include "definitions.h"
#include "effects/delay.h"
#include "host/memory/host_memory.h"
#include "memory/plugin_memory.h"
#include "model/edits/write_recorder.h"
#include "model/lane_owner.h"
#include "modulation/action/action_type.h"
#include "playback/mode/launch_command.h"
#include "ports/view.h"
#include "processing/players/param_reads.h"
#include "project/param_automation.h"
#include "project/param_edit.h"
#include "project/param_layers.h"
#include "project/param_node.h"
#include "project/reverb_settings.h"
#include "project/song_settings.h"
#include "project/topology/ids.h"
#include "project/while_recording.h"
#include "scenarios/drum_rebuild.h"
#include "scenarios/support/scenario_declare.h"
#include "scenarios/support/scenario_report.h"
#include "support/root_view_is.h"
#include "ui/scenes/root_kinds.h"

#include "definitions_cxx.hpp"
#include "effects/reverb.h"
#include "effects/words.h"
#include "harness/streaming_underrun.h"
#include "libdeluge/system.h"
#include "libdeluge/tier.h"
#include "memory/heaps.h"
#include "model/action/action.h"
#include "model/action/action_logger.h"
#include "model/channel/instance_copy.h"
#include "model/channel/take_repeats.h"
#include "model/clip/audio_clip.h"
#include "model/clip/instrument_clip.h"
#include "model/drum/drum.h"
#include "model/edits/change_effect.h"
#include "model/edits/clip_address_for.h"
#include "model/edits/edit.h"
#include "model/edits/param_address_for.h"
#include "model/edits/resize_audio_clip.h"
#include "model/edits/set_param_value.h"
#include "model/fx/effects_owner.h"
#include "model/fx/song_stutter.h"
#include "model/fx/stutter_gesture.h"
#include "model/instrument/live_note.h"
#include "model/instrument/melodic_instrument.h"
#include "model/model_stack.h"
#include "model/note/row_publication.h"
#include "model/output.h"
#include "model/project_bridge/param_ids.h"
#include "model/song/clip_iterators.h"
#include "model/song/song.h"
#include "model/topology/render_instances.h"
#include "model/topology/topology_publication.h"
#include "model/voice/voice_sample.h"
#include "modulation/automation/record_events.h"
#include "modulation/automation/working_copies.h"
#include "modulation/params/lane_publication.h"
#include "modulation/params/lane_snapshot.h"
#include "modulation/params/param.h"
#include "modulation/params/param_manager.h"
#include "modulation/params/staged_repeat.h"
#include "playback/mode/arrangement.h"
#include "playback/mode/session.h"
#include "playback/playback_handler.h"
#include "playback/playhead_checks.h"
#include "ports/session_root.h"
#include "ports/shell_guest_follow.h"
#include "processing/engines/audio_engine.h"
#include "processing/players/address_index.h"
#include "processing/players/player_block.h"
#include "processing/players/playing_value.h"
#include "processing/players/reaction_counts.h"
#include "project/capture_stores.h"
#include "scenarios/slot_coherence.h"
#include "storage/load/song_loader.h"
#include "support/lane_values.h"
#include "ui/scenes/services/follow.h"
#include "util/output_trace.h"
#include "util/structural_edit_probe.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <optional>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

import deluge.serialization.value;

using deluge::storage::load::songLoader;

// The app's printf.h aliases printf to an implementation that writes through putchar_, which the Rust BSP builds do not
// define; this harness links the Rust BSP, so the alias would leave every line below an undefined symbol.
#ifdef printf
#undef printf
#endif

DELUGE_SCENARIO_DECLARE(render_song);

// The harness's capture sink and render count (audio/host.rs).
extern "C" {
void deluge_host_capture_start(void);
uint64_t deluge_host_capture_stop(void);
uint64_t deluge_host_render_count(void);
uint64_t deluge_sim_card_reads(void);
void deluge_host_headphones(bool on);
// The fill task's modelled latencies (streaming_loader.rs).
void deluge_streaming_set_fill_latency_ms(uint32_t ms);
void deluge_streaming_set_fill_read_latency_us(uint32_t us);
}

// The app's input routine (deluge.cpp): reads the sockets, among them headphone detect, into the audio engine.
void inputRoutine();

namespace {

using deluge::scenarios::ScenarioReport;
using deluge::scenarios::Wait;
using deluge::scenarios::WaitState;

enum class Stage : uint8_t { Open, Loading, Play, Playing, Report, Done };

/// Ticks each load wait is given before it counts as a failure. A tick is about two virtual milliseconds.
constexpr int32_t kMaxWaitTicks = 20000;

Stage g_stage = Stage::Open;
ScenarioReport g_report{"RS"};

/// The sites the render must read players at, never a manager: every site (each set has a player).
constexpr std::array kMustBeZero{
    deluge::players::ManagerReadSite::SoundFallback, deluge::players::ManagerReadSite::TrackFallback,
    deluge::players::ManagerReadSite::SongFallback,  deluge::players::ManagerReadSite::TickAutomation,
    deluge::players::ManagerReadSite::TickStep,      deluge::players::ManagerReadSite::ArpFallback,
    deluge::players::ManagerReadSite::Preview};
static_assert(kMustBeZero.size() == static_cast<std::size_t>(deluge::players::ManagerReadSite::Count),
              "every render read of a manager is a missed path: every site must be zero");
/// The wait of the load.
Wait g_wait{g_report, "LOADED the load", kMaxWaitTicks};
/// The render's pre-roll: ticks run before the song's load begins. Every render baseline is of a load begun on the
/// fourth tick, and the rendered output depends on the tick the load starts on.
constexpr int32_t kPreRollTicks = 3;
/// Pre-roll ticks run so far.
int32_t g_openTicks = 0;
int32_t g_ticks = 0;

std::string g_songPath;
uint64_t g_blocksWanted = 3000;
bool g_stereo = false;

/// The storage model while playing (RENDER_FILL_DELAY_MS, RENDER_FILL_READ_US, RENDER_FILL_BURST): the fill task's
/// wait to be scheduled, each chunk's read time, and a window of blocks, counted from playback's start, in which the
/// wait is the burst's instead. All zero by default: a card that answers at once, and a fill task that runs at once.
struct StorageModel {
	uint32_t delayMs = 0;
	uint32_t readUs = 0;
	uint64_t burstStart = 0;
	uint64_t burstBlocks = 0;
	uint32_t burstMs = 0;
};
StorageModel g_model;
bool g_inBurst = false;

uint32_t envU32(const char* name) {
	const char* value = std::getenv(name);
	return value != nullptr ? static_cast<uint32_t>(std::strtoul(value, nullptr, 10)) : 0;
}

/// RENDER_FILL_BURST is `<start block>:<blocks>:<ms>`; anything else leaves no burst.
void readBurst(StorageModel& model) {
	const char* burst = std::getenv("RENDER_FILL_BURST");
	unsigned long long start = 0;
	unsigned long long blocks = 0;
	unsigned ms = 0;
	if (burst != nullptr && std::sscanf(burst, "%llu:%llu:%u", &start, &blocks, &ms) == 3) {
		model.burstStart = start;
		model.burstBlocks = blocks;
		model.burstMs = ms;
	}
}

/// RENDER_DELAY_SWITCH: the blocks, counted from playback's start, at which every audio track's delay switches between
/// analog and digital, ascending and comma-separated; empty by default. Each switch is the `delay/type` Edit the delay
/// type menu makes, so the same delay is switched while it rings.
std::vector<uint64_t> g_switchAt;
std::size_t g_switchesDone = 0;
int32_t g_tracksSwitched = 0;

void readSwitches() {
	g_switchAt.clear();
	const char* list = std::getenv("RENDER_DELAY_SWITCH");
	for (const char* at = list; at != nullptr && *at != '\0';) {
		char* end = nullptr;
		g_switchAt.push_back(std::strtoull(at, &end, 10));
		at = (end != nullptr && *end == ',') ? end + 1 : nullptr;
	}
}

/// RENDER_TEMPO: `<block>:<bpm>`, the render block at which the song's tempo is set to @c bpm, as the tempo encoder
/// sets it; empty by default.
uint64_t g_tempoAt = 0;
float g_tempoBpm = 0;
bool g_tempoAsked = false;
bool g_tempoDone = false;

/// RENDER_STUTTER: `<begin block>:<end block>:<owner>`, comma-separated: a stutter begun and ended as the gold knob's
/// press and release make them, on @c owner: `audio` (the first audio track), `kit` (the first kit), `synth` (the first
/// synth's Sound) or `master`. In a block,
/// ends are made before begins, as the performance view hands a stutter from one owner to the next.
struct StutterSpan {
	uint64_t begin = 0;
	uint64_t end = 0;
	std::string owner;
	bool begun = false;
	bool ended = false;
};
std::vector<StutterSpan> g_stutterAt;
int32_t g_stutterApplied = 0;
uint64_t g_stutteredTicks = 0;

/// RENDER_STUTTER_RATE: `<block>:<value>`, the stuttering owner's stutter-rate param set to @c value (signed Q31) by
/// the gold knob's SetParamValue Edit.
uint64_t g_stutterRateAt = 0;
int32_t g_stutterRateValue = 0;
bool g_stutterRateAsked = false;
bool g_stutterRateDone = false;

void readStutter() {
	g_stutterAt.clear();
	const char* list = std::getenv("RENDER_STUTTER");
	for (const char* at = list; at != nullptr && *at != '\0';) {
		StutterSpan span;
		char* end = nullptr;
		span.begin = std::strtoull(at, &end, 10);
		span.end = (end != nullptr && *end == ':') ? std::strtoull(end + 1, &end, 10) : 0;
		const char* name = (end != nullptr && *end == ':') ? end + 1 : nullptr;
		const char* stop = name != nullptr ? std::strchr(name, ',') : nullptr;
		span.owner = name != nullptr ? std::string(name, stop != nullptr ? stop - name : std::strlen(name)) : "";
		g_stutterAt.push_back(span);
		at = stop != nullptr ? stop + 1 : nullptr;
	}
	const char* rate = std::getenv("RENDER_STUTTER_RATE");
	if (rate != nullptr && *rate != '\0') {
		char* end = nullptr;
		g_stutterRateAt = std::strtoull(rate, &end, 10);
		g_stutterRateValue =
		    (end != nullptr && *end == ':') ? static_cast<int32_t>(std::strtoll(end + 1, nullptr, 0)) : 0;
		g_stutterRateAsked = end != nullptr && *end == ':';
	}
}

/// @return The stutter owner @p name names, and its param manager and timeline counter in @p params and @p clip.
deluge::model::LaneOwner stutterOwner(const std::string& name, ParamManagerForTimeline*& params,
                                      TimelineCounter*& clip) {
	if (name == "master") {
		params = &currentSong->paramManager;
		clip = nullptr;
		return &currentSong->live.master_channel;
	}
	const OutputType type = name == "kit" ? OutputType::KIT : name == "synth" ? OutputType::SYNTH : OutputType::AUDIO;
	for (Output* output = currentSong->live.media.first_output; output != nullptr; output = output->next) {
		if (output->type != type || output->getActiveClip() == nullptr) {
			continue;
		}
		Clip* active = output->getActiveClip();
		params = &active->paramManager;
		clip = active;
		return deluge::model::owner_of(*output);
	}
	return {};
}

/// @brief Sets @p owner's stutter-rate param to @p value as the gold knob does, by its SetParamValue Edit.
void turnStutterRate(deluge::model::LaneOwner owner, TimelineCounter* clip, ParamManagerForTimeline& params,
                     int32_t value) {
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
	ModelStackWithThreeMainThings* ms =
	    setupModelStackWithThreeMainThingsButNoNoteRow(memory, currentSong, owner, clip, &params);
	ParamCollectionSummary* summary = params.getUnpatchedParamSetSummary();
	ModelStackWithParamId* withId = ms->addParamCollectionAndId(
	    summary->paramCollection, summary, static_cast<int32_t>(deluge::modulation::params::UNPATCHED_STUTTER_RATE));
	ModelStackWithAutoParam* withParam = withId->paramCollection->getAutoParamFromId(withId);
	deluge::edits::Context context{*currentSong, currentSong->project};
	deluge::edits::SetParamValue edit{
	    *deluge::edits::addressFor(*withParam),      value, deluge::project::WhileRecording::Record, 0, 0,
	    deluge::edits::SetParamValue::Resolve::EXACT};
	deluge::edits::apply(context, edit);
}

/// @brief This block's stutter ends, then begins, then the rate change; and a scenario tick counted if an owner is
/// stuttering.
void runStutters(uint64_t block) {
	ParamManagerForTimeline* params = nullptr;
	TimelineCounter* clip = nullptr;
	for (StutterSpan& span : g_stutterAt) {
		if (span.begun && !span.ended && block >= span.end) {
			if (deluge::model::effects_owner_of(stutterOwner(span.owner, params, clip))) {
				deluge::model::endStutter(params);
				g_stutterApplied++;
				printf("RS-STUTTER block=%llu end owner=%s\n", static_cast<unsigned long long>(block),
				       span.owner.c_str());
			}
			span.ended = true;
		}
	}
	for (StutterSpan& span : g_stutterAt) {
		if (!span.begun && block >= span.begin) {
			if (const auto effects = deluge::model::effects_owner_of(stutterOwner(span.owner, params, clip))) {
				deluge::model::beginStutter(*effects, *params);
				g_stutterApplied++;
				printf("RS-STUTTER block=%llu begin owner=%s\n", static_cast<unsigned long long>(block),
				       span.owner.c_str());
			}
			span.begun = true;
		}
	}
	bool stuttering = false;
	for (StutterSpan& span : g_stutterAt) {
		const deluge::model::LaneOwner owner = stutterOwner(span.owner, params, clip);
		const auto effects = deluge::model::effects_owner_of(owner);
		const bool now = effects.has_value() && currentSong->live.stutter.isStuttering(*effects->core);
		if (now && g_stutterRateAsked && !g_stutterRateDone && block >= g_stutterRateAt) {
			turnStutterRate(owner, clip, *params, g_stutterRateValue);
			g_stutterRateDone = true;
			printf("RS-STUTTER block=%llu rate=%d owner=%s\n", static_cast<unsigned long long>(block),
			       static_cast<int>(g_stutterRateValue), span.owner.c_str());
		}
		stuttering = stuttering || now;
	}
	g_stutteredTicks += stuttering ? 1 : 0;
}

void readTempo() {
	const char* spec = std::getenv("RENDER_TEMPO");
	if (spec == nullptr || *spec == '\0') {
		return;
	}
	char* end = nullptr;
	g_tempoAt = std::strtoull(spec, &end, 10);
	g_tempoBpm = (end != nullptr && *end == ':') ? std::strtof(end + 1, nullptr) : 0;
	g_tempoAsked = g_tempoBpm > 0;
}

/// Switch every audio track's delay between analog and digital, as a press of the gold knob on its delay does, at
/// render block @p block.
void switchDelays(uint64_t block) {
	for (Output* output = currentSong->live.media.first_output; output != nullptr; output = output->next) {
		if (output->type != OutputType::AUDIO) {
			continue;
		}
		const deluge::model::LaneOwner owner = deluge::model::owner_of(*output);
		const bool analog =
		    deluge::model::effects_owner_of(owner)->effects().delay.type == deluge::effects::DelayType::Analog;
		deluge::edits::changeEffect(
		    owner, "delay/type",
		    deluge::serialization::Value::make_text(std::string(deluge::effects::to_string(
		        analog ? deluge::effects::DelayType::Digital : deluge::effects::DelayType::Analog))));
		g_tracksSwitched++;
		printf("RS-DELAY-SWITCH block=%llu analog=%d\n", static_cast<unsigned long long>(block),
		       deluge::model::effects_owner_of(owner)->effects().delay.type == deluge::effects::DelayType::Analog ? 1
		                                                                                                          : 0);
	}
}

/// The mod FX owners a hook entry names: @p name empty for every audio track, `master` for the song's master chain,
/// and otherwise every output of that name (a synth's sound, a kit's chain, an audio track's chain).
template <typename Visit>
void forEachModFxOwner(const std::string& name, Visit visit) {
	if (name == "master") {
		visit(deluge::model::LaneOwner{&currentSong->live.master_channel}, name);
		return;
	}
	for (Output* output = currentSong->live.media.first_output; output != nullptr; output = output->next) {
		if (name.empty() ? output->type != OutputType::AUDIO : output->name != name) {
			continue;
		}
		const deluge::model::LaneOwner owner = deluge::model::owner_of(*output);
		if (!deluge::model::is_none(owner)) {
			visit(owner, output->name);
		}
	}
}

/// RENDER_MODFX_SWITCH: `<block>:<type>[:<owner>],...`, ascending, each type as a file writes it (`chorus`,
/// `TapeWarble`); empty by default. At each block, counted from playback's start, the mod FX type of every audio track
/// (or of the owner named, see forEachModFxOwner) is set to that type by the Edit the mod FX type menu makes, which
/// reaches the owner's setModFXType, so the same mod FX switches type while it plays.
struct ModFxSwitch {
	uint64_t block;
	std::string type;
	std::string owner;
};
std::vector<ModFxSwitch> g_modFxSwitchAt;
std::size_t g_modFxSwitchesDone = 0;
int32_t g_tracksModFxSwitched = 0;
/// The type each track switch set, as a file writes it, comma-separated in the order they were made.
std::string g_modFxSwitchedTypes;
/// Switches after which the owner's mod FX holds a ring, after which its granular effect holds a ring, and after which
/// it holds neither. Each is the owner's own state, as the per-switch marker reports it.
int32_t g_modFxSwitchedRing = 0;
int32_t g_modFxSwitchedGrain = 0;
int32_t g_modFxSwitchedNoRing = 0;

void readModFxSwitches() {
	g_modFxSwitchAt.clear();
	const char* list = std::getenv("RENDER_MODFX_SWITCH");
	for (const char* at = list; at != nullptr && *at != '\0';) {
		char* end = nullptr;
		const uint64_t block = std::strtoull(at, &end, 10);
		if (end == nullptr || *end != ':') {
			break;
		}
		const char* type = end + 1;
		const char* comma = std::strchr(type, ',');
		const std::string item = comma != nullptr ? std::string(type, comma) : std::string(type);
		const std::size_t colon = item.find(':');
		g_modFxSwitchAt.push_back(
		    {block, item.substr(0, colon), colon == std::string::npos ? std::string() : item.substr(colon + 1)});
		at = comma != nullptr ? comma + 1 : nullptr;
	}
}

/// Set the mod FX type of the owners @p switched names to its type, as the mod FX type menu does, at render block
/// @p block.
void switchModFx(uint64_t block, const ModFxSwitch& switched) {
	forEachModFxOwner(switched.owner, [&](deluge::model::LaneOwner owner, const std::string& name) {
		deluge::edits::changeEffect(owner, "modFXType", deluge::serialization::Value::make_text(switched.type));
		g_tracksModFxSwitched++;
		const std::string now(
		    deluge::effects::to_string(deluge::model::effects_owner_of(owner)->effects().mod_fx.type));
		const bool ring = deluge::model::effects_owner_of(owner)->core->mod_fx().holds_ring();
		const bool grain = deluge::model::effects_owner_of(owner)->core->granular().holds_ring();
		g_modFxSwitchedTypes += (g_modFxSwitchedTypes.empty() ? "" : ",") + now;
		(ring ? g_modFxSwitchedRing : grain ? g_modFxSwitchedGrain : g_modFxSwitchedNoRing)++;
		printf("RS-MODFX-SWITCH block=%llu type=%s ring=%d grain=%d owner=%s\n", static_cast<unsigned long long>(block),
		       now.c_str(), ring ? 1 : 0, grain ? 1 : 0, name.c_str());
	});
}

/// RENDER_REVERB_SWITCH: `<block>:<setting>=<value>,...`, ascending; empty by default. At each block, counted from
/// playback's start, the song's reverb setting is changed as its menu changes it: `model` (0 Freeverb, 1 Mutable,
/// 2 Digital) as the reverb model menu does, which rebuilds the reverb at that model; `room`, `damping`, `width`,
/// `hpf` or `lpf` (a fraction, 0 to 1) as that knob's menu does, which writes the song's value and publishes the song's
/// knobs, which the render takes up at its next block.
struct ReverbSwitch {
	uint64_t block;
	std::string setting;
	float value;
};
std::vector<ReverbSwitch> g_reverbSwitchAt;
std::size_t g_reverbSwitchesDone = 0;
int32_t g_reverbSwitched = 0;
/// The model after each switch, as a file saves it, comma-separated in the order they were made.
std::string g_reverbSwitchedModels;

void readReverbSwitches() {
	g_reverbSwitchAt.clear();
	const char* list = std::getenv("RENDER_REVERB_SWITCH");
	for (const char* at = list; at != nullptr && *at != '\0';) {
		char* end = nullptr;
		const uint64_t block = std::strtoull(at, &end, 10);
		if (end == nullptr || *end != ':') {
			break;
		}
		const char* item = end + 1;
		const char* comma = std::strchr(item, ',');
		const std::string text = comma != nullptr ? std::string(item, comma) : std::string(item);
		const std::size_t equals = text.find('=');
		if (equals == std::string::npos) {
			break;
		}
		g_reverbSwitchAt.push_back({block, text.substr(0, equals), std::strtof(text.c_str() + equals + 1, nullptr)});
		at = comma != nullptr ? comma + 1 : nullptr;
	}
}

/// @brief The render plays @p knobs from its next block, as the take of the write's settings part makes it play them.
void play_knobs(const deluge::project::ReverbSettings& knobs) {
	AudioExcludedSection section;
	AudioEngine::playReverbSettings(knobs, AudioEngine::reverbSidechainSyncType);
}

/// Apply @p switched to the current song's reverb as its menu does, at render block @p block.
void switchReverb(uint64_t block, const ReverbSwitch& switched) {
	// The record written as the menu's SetSetting writes it; the engine takes it below, as the menu's projection does
	const deluge::project::RecordWriter<deluge::project::SongSettings> settings = currentSong->project.settings.write(
	    deluge::edits::sink<deluge::project::SongSettingsRecord>(currentSong->project));
	deluge::project::ReverbSettings& knobs = settings->reverb;
	const std::string& s = switched.setting;
	if (s == "model") {
		// gui/menu_item/reverb/model.cpp: Model::writeCurrentValue, whose SetSetting writes the record and rebuilds
		const auto value = static_cast<uint8_t>(switched.value);
		knobs.model = static_cast<deluge::project::ReverbModel>(value);
		AudioEngine::setReverbModel(static_cast<deluge::effects::ReverbModel>(value));
	}
	else if (s == "room") {
		knobs.room_size = switched.value;
		play_knobs(knobs);
	}
	else if (s == "damping") {
		knobs.damping = switched.value;
		play_knobs(knobs);
	}
	else if (s == "width") {
		knobs.width = switched.value;
		play_knobs(knobs);
	}
	else if (s == "hpf") {
		knobs.hpf = switched.value;
		play_knobs(knobs);
	}
	else if (s == "lpf") {
		knobs.lpf = switched.value;
		play_knobs(knobs);
	}
	else {
		return;
	}
	g_reverbSwitched++;
	const int32_t model = static_cast<int32_t>(AudioEngine::reverb.model()); // the engine's, not the song's field
	g_reverbSwitchedModels += (g_reverbSwitchedModels.empty() ? "" : ",") + std::to_string(model);
	printf("RS-REVERB-SWITCH block=%llu set=%s=%g model=%d\n", static_cast<unsigned long long>(block), s.c_str(),
	       static_cast<double>(switched.value), model);
}

/// RENDER_METRONOME: `<block>`; unset by default. At that block, counted from playback's start, the metronome is
/// toggled as its button does (PlaybackHandler::toggleMetronomeStatus), which, from a song that starts with it off,
/// switches it on.
std::optional<uint64_t> g_metronomeAt;
bool g_metronomeDone = false;

void readMetronome() {
	g_metronomeAt.reset();
	g_metronomeDone = false;
	const char* at = std::getenv("RENDER_METRONOME");
	if (at == nullptr || *at == '\0') {
		return;
	}
	char* end = nullptr;
	const uint64_t block = std::strtoull(at, &end, 10);
	if (end != nullptr && *end == '\0') {
		g_metronomeAt = block;
	}
}

/// RENDER_CLIP_RESIZE (see the file comment): each resize's block, gesture and new length in ticks.
struct ClipResize {
	uint64_t block;
	deluge::edits::ResizeAudioClip::Kind kind;
	int32_t ticks;
};
std::vector<ClipResize> g_resizeAt;
size_t g_resizesDone = 0;
int32_t g_resizesApplied = 0;
int32_t g_resizesLive = 0;

void readResizes() {
	g_resizeAt.clear();
	g_resizesDone = 0;
	g_resizesApplied = 0;
	g_resizesLive = 0;
	const char* list = std::getenv("RENDER_CLIP_RESIZE");
	if (list == nullptr || *list == '\0') {
		return;
	}
	std::string spec{list};
	size_t from = 0;
	while (from <= spec.size()) {
		const size_t comma = std::min(spec.find(',', from), spec.size());
		const std::string item = spec.substr(from, comma - from);
		const size_t first = item.find(':');
		const size_t second = item.find(':', first == std::string::npos ? first : first + 1);
		if (first == std::string::npos || second == std::string::npos) {
			g_report.fail("RESIZE a RENDER_CLIP_RESIZE item is not <block>:<end|stretch>:<ticks>");
			g_resizeAt.clear();
			return;
		}
		const std::string kind = item.substr(first + 1, second - first - 1);
		using Kind = deluge::edits::ResizeAudioClip::Kind;
		if (kind != "end" && kind != "stretch") {
			g_report.fail("RESIZE a RENDER_CLIP_RESIZE gesture is neither end nor stretch");
			g_resizeAt.clear();
			return;
		}
		const std::string blockText = item.substr(0, first);
		const std::string ticksText = item.substr(second + 1);
		char* blockEnd = nullptr;
		char* ticksEnd = nullptr;
		const uint64_t block = std::strtoull(blockText.c_str(), &blockEnd, 10);
		const long ticks = std::strtol(ticksText.c_str(), &ticksEnd, 10);
		if (blockText.empty() || *blockEnd != '\0' || ticksText.empty() || *ticksEnd != '\0'
		    || (!g_resizeAt.empty() && block < g_resizeAt.back().block)) {
			g_report.fail(
			    "RESIZE a RENDER_CLIP_RESIZE block or length is not a number, or the blocks are not ascending");
			g_resizeAt.clear();
			return;
		}
		g_resizeAt.push_back({block, kind == "end" ? Kind::END : Kind::STRETCH, static_cast<int32_t>(ticks)});
		from = comma + 1;
	}
}

/// The song's first audio clip, in session order then the arrangement's.
AudioClip* firstAudioClip() {
	for (AudioClip* clip : AudioClips::everywhere(currentSong)) {
		return clip;
	}
	return nullptr;
}

/// @brief Resize the first audio clip at render block @p block, as its view's length gesture does.
void resizeClip(uint64_t block, const ClipResize& resize) {
	AudioClip* clip = firstAudioClip();
	if (clip == nullptr) {
		g_report.fail("RESIZE the song has no audio clip");
		return;
	}
	const bool voice = clip->voiceSample != nullptr;
	const bool stretching = voice && clip->voiceSample->stretching();
	deluge::edits::Context context{*currentSong, currentSong->project};
	deluge::edits::ResizeAudioClip edit{*deluge::edits::clipAddressFor(*clip), resize.kind, resize.ticks,
	                                    clip->loopLength()};
	const bool applied = deluge::edits::apply(context, edit) == Error::NONE;
	g_resizesApplied += applied ? 1 : 0;
	g_resizesLive += applied && stretching ? 1 : 0;
	printf("RS-RESIZE block=%llu kind=%s length=%d voice=%d stretching=%d\n", static_cast<unsigned long long>(block),
	       resize.kind == deluge::edits::ResizeAudioClip::Kind::END ? "end" : "stretch", resize.ticks, voice ? 1 : 0,
	       stretching ? 1 : 0);
}

/// RENDER_PLAY_FROM (see the file comment), and whether any audio clip was seen starting late.
std::optional<int32_t> g_playFrom;
bool g_lateSeen = false;

void readPlayFrom() {
	g_playFrom.reset();
	g_lateSeen = false;
	const char* at = std::getenv("RENDER_PLAY_FROM");
	if (at == nullptr || *at == '\0') {
		return;
	}
	char* end = nullptr;
	const long tick = std::strtol(at, &end, 10);
	if (end != nullptr && *end == '\0') {
		g_playFrom = static_cast<int32_t>(tick);
	}
	else {
		g_report.fail("PLAYFROM RENDER_PLAY_FROM is not a tick");
	}
}

/// RENDER_ARRANGE_RECORD: `1`; unset by default. Play begins recording the session into the arrangement, as holding
/// record and pressing the session button while stopped does: each session clip playing gets an instance from the
/// arrangement's start, and a knob turned on one (RENDER_KNOB) clones it into a take that repeats it at each loop end.
bool g_arrangeRecord = false;

/// RENDER_KNOB: `<block>:<synth|kit|audio|row>:<lpf|volume>:<value>,...`, ascending; empty by default. At each block,
/// counted from playback's start, the low-pass cutoff or the volume of that output's session clip is set to @c value
/// (signed Q31) as a knob turns it: by its SetParamValue Edit, written where a knob writes (into the take while the
/// arrangement records the clip). `row` turns the session kit clip's first row's sound (the lane RENDER_SOURCE_EDIT
/// automates): over automation while playing, the knob overrides it until a node.
struct KnobTurn {
	uint64_t block;
	OutputType type;
	bool lpf;
	int32_t value;
	bool row = false;
};
std::vector<KnobTurn> g_knobAt;

/// RENDER_LAUNCH: `<block>:<session clip index>,…`; unset by default. At each block the clip's status is toggled, as a
/// pad press in the song view toggles it: the render launches or stops it at the next quantised point, which while
/// recording into the arrangement begins or ends its take's instance on the render.
struct Launch {
	unsigned long long block;
	int32_t clip;
};
std::vector<Launch> g_launchAt;
size_t g_launchesDone = 0;

/// RENDER_UNDO_TAKE: `1`; unset by default. After the take, it is undone and redone, the instances and the song's
/// lanes printed after each (RS-TAKE-UNDONE / RS-TAKE-REDONE, RS-SONGLANE-*).
bool g_undoTake = false;
/// RENDER_UNDO_MID_TAKE: `<block>`; unset by default. At that block the take, still recording, is undone as the undo
/// button does (ActionLogger::undo), and the instances, arrangement-only clips and song lanes printed
/// (RS-TAKE-MIDUNDONE, RS-SONGLANE-MIDUNDONE), to compare with the same printed before the take (RS-TAKE-BEFORE).
std::optional<uint64_t> g_undoMidTakeAt;
bool g_undoneMidTake = false;
size_t g_knobsDone = 0;
int32_t g_knobsApplied = 0;

/// RENDER_SOURCE_EDIT: `<block>`; unset by default. At that block, counted from playback's start, the low-pass cutoff
/// of the session kit clip's first row is set over the second eighth of its loop, as automation view sets a held pad's
/// region: an edit of the clip a take repeats, which the repeats appended after it carry. Nothing else republishes that
/// row's take while it records, so only the edit's own republish restages the take's next repeat.
std::optional<uint64_t> g_sourceEditAt;
bool g_sourceEditAsked = false;
bool g_sourceEdited = false;

void readArrangeRecord() {
	const char* record = std::getenv("RENDER_ARRANGE_RECORD");
	g_arrangeRecord = record != nullptr && std::strcmp(record, "1") == 0;
	g_knobAt.clear();
	g_knobsDone = 0;
	g_knobsApplied = 0;
	g_sourceEditAt.reset();
	g_sourceEdited = false;
	if (const char* at = std::getenv("RENDER_SOURCE_EDIT"); at != nullptr && *at != '\0') {
		g_sourceEditAt = std::strtoull(at, nullptr, 10);
	}
	g_sourceEditAsked = g_sourceEditAt.has_value();
	g_launchAt.clear();
	g_launchesDone = 0;
	const char* undo = std::getenv("RENDER_UNDO_TAKE");
	g_undoTake = undo != nullptr && std::strcmp(undo, "1") == 0;
	g_undoMidTakeAt.reset();
	g_undoneMidTake = false;
	if (const char* mid = std::getenv("RENDER_UNDO_MID_TAKE"); mid != nullptr && *mid != '\0') {
		g_undoMidTakeAt = std::strtoull(mid, nullptr, 10);
	}
	for (const char* at = std::getenv("RENDER_LAUNCH"); at != nullptr && *at != '\0';) {
		const char* comma = std::strchr(at, ',');
		const std::string item(at, comma != nullptr ? static_cast<size_t>(comma - at) : std::strlen(at));
		at = comma != nullptr ? comma + 1 : nullptr;
		unsigned long long block = 0;
		int clip = 0;
		if (std::sscanf(item.c_str(), "%llu:%d", &block, &clip) != 2) {
			g_report.fail("LAUNCH a launch is not <block>:<session clip index>");
			continue;
		}
		g_launchAt.push_back({block, clip});
	}
	const char* list = std::getenv("RENDER_KNOB");
	for (const char* at = list; at != nullptr && *at != '\0';) {
		const char* comma = std::strchr(at, ',');
		const std::string item(at, comma != nullptr ? static_cast<size_t>(comma - at) : std::strlen(at));
		at = comma != nullptr ? comma + 1 : nullptr;
		char type[8] = {};
		char param[8] = {};
		unsigned long long block = 0;
		long long value = 0;
		if (std::sscanf(item.c_str(), "%llu:%7[a-z]:%7[a-z]:%lld", &block, type, param, &value) != 4) {
			g_report.fail("KNOB a knob turn is not <block>:<synth|kit|audio|row>:<lpf|volume>:<value>");
			continue;
		}
		const std::string kind = type;
		g_knobAt.push_back({block,
		                    kind == "synth"                    ? OutputType::SYNTH
		                    : (kind == "kit" || kind == "row") ? OutputType::KIT
		                                                       : OutputType::AUDIO,
		                    std::strcmp(param, "lpf") == 0, static_cast<int32_t>(value), kind == "row"});
	}
}

/// RENDER_OVERDUB: `<arm>:<undo>:<redo>`, blocks counted from playback's start; unset by default. The synth's session
/// clip is made current and armed for recording, and at `<arm>` the MIDI loop command for continuous layering arms a
/// pending overdub below it: the render begins recording into it at the clip's loop end and makes the next overdub.
/// From `<arm>` a MIDI keyboard plays a note every 50 blocks (20 blocks long), recorded into whatever records. At
/// `<undo>` and `<redo>` the undo and redo buttons are pressed. The session list is printed when the overdub is armed,
/// when its recording began, after each of the undo and the redo, and at the end (RS-OVERDUB).
struct OverdubLeg {
	uint64_t arm = 0;
	uint64_t undo = 0;
	uint64_t redo = 0;
};
std::optional<OverdubLeg> g_overdub;
Clip* g_overdubSource = nullptr;
bool g_overdubArmed = false;
bool g_overdubBegan = false;
bool g_overdubUndone = false;
bool g_overdubRedone = false;
uint64_t g_overdubNotesPlayed = 0;
int32_t g_overdubNoteOn = -1; ///< the note sounding, or -1

void readOverdub() {
	g_overdub.reset();
	g_overdubSource = nullptr;
	g_overdubArmed = g_overdubBegan = g_overdubUndone = g_overdubRedone = false;
	g_overdubNotesPlayed = 0;
	g_overdubNoteOn = -1;
	const char* at = std::getenv("RENDER_OVERDUB");
	if (at == nullptr || *at == '\0') {
		return;
	}
	unsigned long long arm = 0;
	unsigned long long undo = 0;
	unsigned long long redo = 0;
	if (std::sscanf(at, "%llu:%llu:%llu", &arm, &undo, &redo) != 3 || !(arm < undo && undo < redo)) {
		g_report.fail("OVERDUB RENDER_OVERDUB is not <arm>:<undo>:<redo>, ascending");
		return;
	}
	g_overdub = OverdubLeg{.arm = arm, .undo = undo, .redo = redo};
}

/// The session list as the overdub leg prints it: no ids (they are minted), each clip's place and state.
void printOverdub(const char* when) {
	const ClipArray& clips = currentSong->live.clips.session_clips;
	printf("RS-OVERDUB %s n=%d\n", when, static_cast<int>(std::ssize(clips)));
	for (int32_t c = 0; c < std::ssize(clips); c++) {
		Clip* clip = clips[c];
		int32_t notes = 0;
		if (clip->type == ClipType::INSTRUMENT) {
			for (const NoteRow& row : static_cast<InstrumentClip*>(clip)->noteRows) {
				notes += static_cast<int32_t>(row.notes().size());
			}
		}
		printf("RS-OVERDUB %s clip=%d type=%d pending=%d recording=%d active=%d len=%d notes=%d\n", when, c,
		       static_cast<int>(clip->type), clip->isPendingOverdub ? 1 : 0,
		       clip->getCurrentlyRecordingLinearly() ? 1 : 0, currentSong->isClipActive(clip) ? 1 : 0,
		       clip->loopLength(), notes);
	}
}

/// A MIDI keyboard's note on or off on the overdub's synth, recorded where the synth records, as MIDI input does.
void overdubNote(bool on, int32_t note) {
	auto* synth = static_cast<MelodicInstrument*>(g_overdubSource->output);
	Clip* active = synth->getActiveClip();
	if (active == nullptr) {
		return;
	}
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
	ModelStackWithTimelineCounter* stack = setupModelStackWithTimelineCounter(memory, currentSong, active);
	if (on) {
		(void)deluge::model::live_note::melodic_on(*stack, *synth, note,
		                                           deluge::model::live_note::NoteOn{.velocity = 100}, true);
	}
	else {
		deluge::model::live_note::melodic_off(*stack, *synth, note, 64, true);
	}
}

/// The overdub leg's work at block @p block of playback.
void stepOverdub(uint64_t block) {
	if (!g_overdub || g_overdubSource == nullptr) {
		return;
	}
	const OverdubLeg& leg = *g_overdub;
	if (!g_overdubArmed && block >= leg.arm) {
		g_overdubArmed = true;
		currentSong->setCurrentClip(g_overdubSource);
		playbackHandler.loopCommand(OverDubType::ContinuousLayering);
		printOverdub("armed");
	}
	if (g_overdubArmed && !g_overdubBegan) {
		for (Clip* clip : currentSong->live.clips.session_clips) {
			if (clip != g_overdubSource && clip->getCurrentlyRecordingLinearly()) {
				g_overdubBegan = true;
				printOverdub("began");
				break;
			}
		}
	}
	if (g_overdubArmed && block < leg.undo) {
		const uint64_t since = block - leg.arm;
		if (g_overdubNoteOn < 0 && since >= 50 * (g_overdubNotesPlayed + 1)) {
			g_overdubNoteOn = 60 + static_cast<int32_t>(g_overdubNotesPlayed % 12);
			overdubNote(true, g_overdubNoteOn);
			g_overdubNotesPlayed++;
		}
		else if (g_overdubNoteOn >= 0 && since >= 50 * g_overdubNotesPlayed + 20) {
			overdubNote(false, g_overdubNoteOn);
			g_overdubNoteOn = -1;
		}
	}
	if (g_overdubNoteOn >= 0 && block >= leg.undo) {
		overdubNote(false, g_overdubNoteOn);
		g_overdubNoteOn = -1;
	}
	if (!g_overdubUndone && block >= leg.undo) {
		g_overdubUndone = true;
		actionLogger.undo();
		printOverdub("undone");
	}
	if (!g_overdubRedone && block >= leg.redo) {
		g_overdubRedone = true;
		actionLogger.redo();
		printOverdub("redone");
	}
}

/// @brief Begin playback recording the session into the arrangement, as SessionView does for record held and the
/// session button pressed while stopped.
void beginArrangementRecording() {
	Action* action = actionLogger.getNewAction(ActionType::ARRANGEMENT_RECORD, ActionAddition::NOT_ALLOWED);
	deluge::ui::scenes::services::Follow& follow = deluge::gui::shared_arrangement_follow();
	follow.playback_started(currentSong->persistentView.xScroll[NAVIGATION_ARRANGEMENT]);
	currentSong->clearArrangementBeyondPos(follow.start_scroll(), action);
	if (currentSong->placeFirstInstancesOfActiveClips(follow.start_scroll()) != Error::NONE) {
		g_report.fail("ARRANGE the session clips' first instances could not be placed");
		return;
	}
	playbackHandler.recording = RecordingMode::ARRANGEMENT;
	playbackHandler.setupPlaybackUsingInternalClock();
	arrangement.playbackStartedAtPos = follow.start_scroll();
}

/// The first session clip of an output of @p type.
Clip* sessionClipOf(OutputType type) {
	for (int32_t c = 0; c < std::ssize(currentSong->live.clips.session_clips); c++) {
		Clip* clip = currentSong->live.clips.session_clips[c];
		if (clip->output != nullptr && clip->output->type == type) {
			return clip;
		}
	}
	return nullptr;
}

/// @brief Turn the session kit clip's first row's knob (@p turn names its param) at render block @p block.
void turnRowKnob(uint64_t block, const KnobTurn& turn) {
	auto* clip = static_cast<InstrumentClip*>(sessionClipOf(OutputType::KIT));
	NoteRow* row = clip != nullptr && !clip->noteRows.empty() ? &clip->noteRows[0] : nullptr;
	if (row == nullptr || row->drum == nullptr) {
		g_report.fail("KNOB the song has no session kit clip with a drum row");
		return;
	}
	namespace params = deluge::modulation::params;
	const int32_t id = turn.lpf ? params::LOCAL_LPF_FREQ : params::LOCAL_VOLUME;
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
	ModelStackWithAutoParam* lane =
	    setupModelStackWithThreeMainThingsIncludingNoteRow(memory, currentSong, clip, clip->getNoteRowId(row, 0), row,
		                                                   deluge::model::owner_of(*row->drum), &row->params())
	        ->getPatchedAutoParamFromId(id);
	deluge::edits::Context context{*currentSong, currentSong->project};
	deluge::edits::SetParamValue edit{
	    *deluge::edits::addressFor(*lane),           turn.value, deluge::project::WhileRecording::Record, 0, 0,
	    deluge::edits::SetParamValue::Resolve::WRITE};
	const bool applied = deluge::edits::apply(context, edit) == Error::NONE;
	g_knobsApplied += applied ? 1 : 0;
	// The turn reaches the row's player at once: what it plays now
	const std::optional<int32_t> played = deluge::players::playingValue(*row->params().getPatchedParamSet(), id);
	printf("RS-KNOB block=%llu param=%d value=%d row=1 applied=%d played=%d\n", static_cast<unsigned long long>(block),
	       id, turn.value, applied ? 1 : 0, played.value_or(-1));
}

/// @brief Turn @p turn's knob at render block @p block.
void turnKnob(uint64_t block, const KnobTurn& turn) {
	if (turn.row) {
		turnRowKnob(block, turn);
		return;
	}
	Clip* clip = sessionClipOf(turn.type);
	if (clip == nullptr) {
		g_report.fail("KNOB the song has no session clip of the output a knob turn names");
		return;
	}
	namespace params = deluge::modulation::params;
	const bool patched = turn.type == OutputType::SYNTH;
	ParamCollectionSummary* summary =
	    patched ? clip->paramManager.getPatchedParamSetSummary() : clip->paramManager.getUnpatchedParamSetSummary();
	const int32_t id = patched ? static_cast<int32_t>(turn.lpf ? params::LOCAL_LPF_FREQ : params::LOCAL_VOLUME)
	                           : static_cast<int32_t>(turn.lpf ? params::UNPATCHED_LPF_FREQ : params::UNPATCHED_VOLUME);
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
	ModelStackWithThreeMainThings* three = setupModelStackWithThreeMainThingsButNoNoteRow(
	    memory, currentSong, deluge::model::owner_of(*clip->output), clip, &clip->paramManager);
	ModelStackWithParamId* withId = three->addParamCollectionAndId(summary->paramCollection, summary, id);
	ModelStackWithAutoParam* withParam = withId->paramCollection->getAutoParamFromId(withId, true);
	deluge::edits::Context context{*currentSong, currentSong->project};
	deluge::edits::SetParamValue edit{
	    *deluge::edits::addressFor(*withParam),      turn.value, deluge::project::WhileRecording::Record, 0, 0,
	    deluge::edits::SetParamValue::Resolve::WRITE};
	(void)deluge::edits::apply(context, edit);
	Clip* active = clip->output->getActiveClip();
	const bool intoTake = active != nullptr && active->beingRecordedFromClip == clip;
	g_knobsApplied += intoTake ? 1 : 0;
	printf("RS-KNOB block=%llu param=%d value=%d take=%d\n", static_cast<unsigned long long>(block), id, turn.value,
	       intoTake ? 1 : 0);
}

/// @brief Edit the session kit clip's first row's low-pass cutoff lane at render block @p block (RENDER_SOURCE_EDIT).
void editSource(uint64_t block) {
	auto* clip = static_cast<InstrumentClip*>(sessionClipOf(OutputType::KIT));
	NoteRow* row = clip != nullptr && !clip->noteRows.empty() ? &clip->noteRows[0] : nullptr;
	if (row == nullptr || row->drum == nullptr) {
		g_report.fail("SOURCE-EDIT the song has no session kit clip with a drum row");
		return;
	}
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
	ModelStackWithAutoParam* lane =
	    setupModelStackWithThreeMainThingsIncludingNoteRow(memory, currentSong, clip, clip->getNoteRowId(row, 0), row,
		                                                   deluge::model::owner_of(*row->drum), &row->params())
	        ->getPatchedAutoParamFromId(deluge::modulation::params::LOCAL_LPF_FREQ);
	const int32_t eighth = clip->loopLength() / 8;
	deluge::edits::Context context{*currentSong, currentSong->project};
	deluge::edits::SetParamValue edit{
	    *deluge::edits::addressFor(*lane),           1 << 30, deluge::project::WhileRecording::Record, eighth, eighth,
	    deluge::edits::SetParamValue::Resolve::EXACT};
	g_sourceEdited = deluge::edits::apply(context, edit) == Error::NONE;
	printf("RS-SOURCE-EDIT block=%llu applied=%d\n", static_cast<unsigned long long>(block), g_sourceEdited ? 1 : 0);
}

/// @brief Call @p visit with each param collection of @p clip, and the note row it belongs to (-1: the clip's own).
template <typename Visit>
void forEachCollection(Clip& clip, Visit visit) {
	const auto visitManager = [&](ParamManager& manager, int32_t row) {
		for (ParamCollectionSummary& summary : manager.summaries) {
			if (summary.paramCollection != nullptr) {
				visit(*summary.paramCollection, row);
			}
		}
	};
	visitManager(clip.paramManager, -1);
	if (clip.type == ClipType::INSTRUMENT) {
		auto& instrumentClip = static_cast<InstrumentClip&>(clip);
		int32_t r = 0;
		for (NoteRow& row : instrumentClip.noteRows) {
			visitManager(row.params(), r++);
		}
	}
}

/// [render] The nodes of the takes' repeats compared with what the render plays, and those that differed.
int32_t g_playedChecked = 0;
int32_t g_playedMismatched = 0;

/// @brief How RS-TAKE lines number lane @p index of a collection of @p kind: a patched lane by its param id, which
/// the order of the runtime's patched set does not move; any other lane by its index.
int32_t laneNumber(deluge::modulation::params::Kind kind, int32_t index) {
	if (kind != deluge::modulation::params::Kind::Patched) {
		return index;
	}
	return static_cast<int32_t>(deluge::bridge::paramIdOf(kind, index).value);
}

/// What the render plays of lane @p paramId of @p collection: its working copy while it has one, else the lane's
/// published snapshot; none before the collection's first publish.
std::optional<deluge::project::LaneView> playedLane(ParamCollection& collection, int32_t paramId) {
	if (const deluge::project::DocAutoParam* copy = deluge::modulation::workingCopy(collection, paramId)) {
		return deluge::project::LaneView::of(*copy, 0, deluge::project::kFullRange);
	}
	const deluge::modulation::LaneSnapshot* snapshot = collection.played();
	if (snapshot == nullptr) {
		return std::nullopt;
	}
	const deluge::modulation::PublishedLane* published = snapshot->find(paramId);
	return published != nullptr ? published->view(deluge::project::LaneFrame{}) : deluge::project::LaneView{};
}

/// @brief Call @p visit with each param manager of @p take and its source's (@p source) paired one, and the note row
/// (-1: the clip's own): a kit's rows by index, another instrument's by note, as a take's repeats pair them.
template <typename Visit>
void forEachPairedManager(InstrumentClip& take, InstrumentClip& source, Visit visit) {
	visit(take.paramManager, source.paramManager, -1);
	const bool kit = take.output->type == OutputType::KIT;
	for (int32_t r = 0; r < std::ssize(source.noteRows); r++) {
		NoteRow& sourceRow = source.noteRows[r];
		if (sourceRow.heard_loop_length() != 0) {
			continue;
		}
		for (int32_t t = 0; t < std::ssize(take.noteRows); t++) {
			NoteRow& takeRow = take.noteRows[t];
			if (kit ? t == r : takeRow.heard_y() == sourceRow.heard_y()) {
				visit(takeRow.params(), sourceRow.params(), r);
				break;
			}
		}
	}
}

/// [render] Compare what the render plays of @p mine's lanes across a repeat from @p oldLength to @p newLength with
/// what it repeats, @p theirs's lanes: at each of their nodes, the take's lane plays the node's value at the node's
/// position in the repeat. The sources play forward, so a repeat is their lanes shifted.
void checkRepeatPlayed(ParamManager& mine, ParamManager& theirs, int32_t oldLength, int32_t newLength, int32_t clip,
                       int32_t repeat, int32_t row) {
	for (size_t i = 0; i < std::size(theirs.summaries); i++) {
		ParamCollection* sourceCollection = theirs.summaries[i].paramCollection;
		ParamCollection* collection = mine.summaries[i].paramCollection;
		if (sourceCollection == nullptr || collection == nullptr) {
			break;
		}
		// What the source plays, as the render reads it: its published lanes
		const deluge::modulation::LaneSnapshot* sources = sourceCollection->played();
		if (sources == nullptr) {
			continue; // not published yet, which RS-SNAPSHOT counts
		}
		for (const deluge::modulation::LaneSnapshot::Entry& entry : sources->entries()) {
			const int32_t paramId = entry.key;
			const std::optional<deluge::project::LaneView> played = playedLane(*collection, paramId);
			if (!played) {
				continue; // not published yet: the render plays nothing there, which RS-SNAPSHOT counts
			}
			const deluge::project::LaneView source = entry.lane->view(deluge::project::LaneFrame{});
			int32_t checked = 0;
			int32_t mismatched = 0;
			for (int32_t n = 0; n < source.size(); n++) {
				const uint32_t pos = static_cast<uint32_t>(oldLength + source[n].pos);
				const int32_t got =
				    played->empty() ? played->base : deluge::project::getValueAtPos(*played, pos, newLength);
				checked++;
				mismatched += got != source.value(n) ? 1 : 0;
			}
			g_playedChecked += checked;
			g_playedMismatched += mismatched;
			printf("RS-TAKE-PLAYED clip=%d repeat=%d row=%d kind=%d lane=%d checked=%d mismatched=%d\n", clip, repeat,
			       row, static_cast<int>(collection->getParamKind()), laneNumber(collection->getParamKind(), paramId),
			       checked, mismatched);
		}
	}
}

/// @brief [render] At @p take's loop end (@p row null), or at the own end of @p row of it, once its repeat is appended
/// and swapped in: what the render plays across the repeat is what it repeats (checkRepeatPlayed()).
void checkTakePlayed(InstrumentClip& take, NoteRow* row) {
	auto* source = static_cast<InstrumentClip*>(take.beingRecordedFromClip);
	if (source == nullptr) {
		return;
	}
	const auto& takes = currentSong->live.clips.arrangement_only_clips;
	const int32_t t = static_cast<int32_t>(std::ranges::find(takes, &take) - takes.begin());
	if (row == nullptr) {
		const int32_t newLength = take.loopLength();
		const int32_t oldLength = newLength - source->loopLength();
		const int32_t repeat = newLength / source->loopLength() - 1;
		forEachPairedManager(take, *source, [&](ParamManager& mine, ParamManager& theirs, int32_t r) {
			checkRepeatPlayed(mine, theirs, oldLength, newLength, t, repeat, r);
		});
		return;
	}
	const int32_t r = static_cast<int32_t>(row - &take.noteRows[0]);
	NoteRow& sourceRow = source->noteRows[r]; // a kit's: the take's rows are its source's, by index
	const int32_t newLength = row->heard_loop_length();
	const int32_t sourceLength = sourceRow.heard_loop_length();
	checkRepeatPlayed(row->params(), sourceRow.params(), newLength - sourceLength, newLength, t,
	                  newLength / sourceLength - 1, r);
}

/// @brief Print every output's arrangement instances from the store, in the output list's order: where each starts,
/// how long it plays, and its clip (`s<i>` a session clip, `a<i>` an arrangement-only one, `-` none).
void dumpTakeInstances(const char* tag = "RS-TAKE-INSTANCE") {
	const auto& session_clips = currentSong->live.clips.session_clips;
	const auto& arranged = currentSong->live.clips.arrangement_only_clips;
	int32_t total = 0;
	for (const Output* output = currentSong->live.media.first_output; output != nullptr; output = output->next) {
		total += deluge::model::instances_of(*currentSong, *output).size();
	}
	printf("%s n=%d\n", tag, static_cast<int>(total));
	int32_t o = 0;
	for (const Output* output = currentSong->live.media.first_output; output != nullptr; output = output->next, o++) {
		for (const deluge::model::InstanceView instance : deluge::model::instances_of(*currentSong, *output)) {
			std::string clip = "-";
			if (instance.clip != nullptr) {
				const auto s = std::ranges::find(session_clips, instance.clip);
				const auto a = std::ranges::find(arranged, instance.clip);
				clip = s != session_clips.end() ? "s" + std::to_string(s - session_clips.begin())
				       : a != arranged.end()    ? "a" + std::to_string(a - arranged.begin())
				                                : "?";
			}
			printf("%s output=%d pos=%d length=%d clip=%s\n", tag, static_cast<int>(o), static_cast<int>(instance.pos),
			       static_cast<int>(instance.length), clip.c_str());
		}
	}
}

/// @brief Print the song's own lanes from the model (the master's params): each lane's base and nodes.
void dumpSongLanes(const char* tag) {
	ParamCollection* set = currentSong->paramManager.getUnpatchedParamSet();
	int32_t lanes = 0;
	if (set != nullptr) {
		set->forEachLane([&](int32_t, const deluge::project::DocAutoParam&) { lanes++; });
	}
	printf("%s n=%d\n", tag, static_cast<int>(lanes));
	if (set == nullptr) {
		return;
	}
	set->forEachLane([&](int32_t index, const deluge::project::DocAutoParam& lane) {
		const int32_t baseline = set->baselineOf(index);
		std::string text;
		for (const deluge::project::ParamNode& node : deluge::test::resolved_nodes(lane, baseline)) {
			text += std::to_string(node.pos) + "," + std::to_string(node.value) + (node.interpolated ? ",i " : ",s ");
		}
		printf("%s lane=%d base=%d nodes=%s\n", tag, static_cast<int>(index),
		       static_cast<int>(base_value(baseline, lane, set->paramRange())), text.c_str());
	});
}

/// @brief Print every arrangement take's lanes from the model: its length, then each lane's base and nodes (position,
/// value, `i` interpolated or `s` stepped), lanes by row then kind then id.
void dumpTakes() {
	const auto& takes = currentSong->live.clips.arrangement_only_clips;
	printf("RS-TAKE clips=%zu\n", static_cast<size_t>(std::ssize(takes)));
	for (int32_t t = 0; t < std::ssize(takes); t++) {
		Clip* clip = takes[t];
		printf("RS-TAKE clip=%d type=%d len=%d\n", t, static_cast<int>(clip->type), clip->loopLength());
		struct Line {
			int32_t row;
			int32_t kind;
			int32_t paramId;
			std::string text;
		};
		std::vector<Line> lines;
		forEachCollection(*clip, [&](ParamCollection& collection, int32_t row) {
			const int32_t kind = static_cast<int32_t>(collection.getParamKind());
			collection.forEachLane([&](int32_t index, const deluge::project::DocAutoParam& lane) {
				const int32_t paramId = laneNumber(collection.getParamKind(), index);
				const int32_t baseline = collection.baselineOf(index);
				std::string text =
				    "base=" + std::to_string(base_value(baseline, lane, collection.paramRange())) + " nodes=";
				for (const deluge::project::ParamNode& node : deluge::test::resolved_nodes(lane, baseline)) {
					text += std::to_string(node.pos) + "," + std::to_string(node.value)
					        + (node.interpolated ? ",i " : ",s ");
				}
				lines.push_back({row, kind, paramId, std::move(text)});
			});
		});
		std::ranges::sort(lines, {}, [](const Line& l) { return std::tuple{l.row, l.kind, l.paramId}; });
		for (const Line& line : lines) {
			printf("RS-TAKE clip=%d row=%d kind=%d lane=%d %s\n", t, line.row, line.kind, line.paramId,
			       line.text.c_str());
		}
	}
}

/// RENDER_MODFX_CLEAR: `<block>[:<owner>],...`, ascending; empty by default. At each block, counted from playback's
/// start, the mod FX memory of every audio track (or of the owner named, see forEachModFxOwner) is cleared by
/// model::clearModFXMemory, which a sound's cut tail calls: for a comb type the mod FX component's
/// clearMemory, which zeroes the ring when one is held and the phaser's memories otherwise; for the grain the granular
/// component's clear, which stops its grains and starts its ring over. An owner whose type is none is not cleared, nor
/// is a grain with no State (one whose allocation failed).
struct ModFxClear {
	uint64_t block;
	std::string owner;
};
std::vector<ModFxClear> g_modFxClearAt;
std::size_t g_modFxClearsDone = 0;
int32_t g_tracksModFxCleared = 0;
/// Comb track clears that zeroed a ring, and those of a track holding none, which zero the phaser's memories.
int32_t g_modFxClearedRing = 0;
int32_t g_modFxClearedNoRing = 0;
/// Grain clears.
int32_t g_modFxClearedGrain = 0;

void readModFxClears() {
	g_modFxClearAt.clear();
	const char* list = std::getenv("RENDER_MODFX_CLEAR");
	for (const char* at = list; at != nullptr && *at != '\0';) {
		const char* comma = std::strchr(at, ',');
		const std::string item = comma != nullptr ? std::string(at, comma) : std::string(at);
		const std::size_t colon = item.find(':');
		g_modFxClearAt.push_back({std::strtoull(item.c_str(), nullptr, 10),
		                          colon == std::string::npos ? std::string() : item.substr(colon + 1)});
		at = comma != nullptr ? comma + 1 : nullptr;
	}
}

/// Clear the mod FX memory of the owners @p cleared names at render block @p block.
void clearModFx(uint64_t block, const ModFxClear& cleared) {
	forEachModFxOwner(cleared.owner, [&](deluge::model::LaneOwner owner, const std::string& name) {
		const ModFxType type = deluge::model::effects_owner_of(owner)->effects().mod_fx.type;
		if (type == ModFxType::None
		    || (type == ModFxType::Grain
		        && deluge::model::effects_owner_of(owner)->core->granular().state() == nullptr)) {
			return;
		}
		const bool ring = deluge::model::effects_owner_of(owner)->core->mod_fx().holds_ring();
		deluge::model::clearModFXMemory(*deluge::model::effects_owner_of(owner));
		g_tracksModFxCleared++;
		const std::string word(deluge::effects::to_string(type));
		if (type == ModFxType::Grain) {
			g_modFxClearedGrain++;
			printf("RS-MODFX-CLEAR block=%llu type=%s grain=1 owner=%s\n", static_cast<unsigned long long>(block),
			       word.c_str(), name.c_str());
			return;
		}
		(ring ? g_modFxClearedRing : g_modFxClearedNoRing)++;
		printf("RS-MODFX-CLEAR block=%llu type=%s ring=%d owner=%s\n", static_cast<unsigned long long>(block),
		       word.c_str(), ring ? 1 : 0, name.c_str());
	});
}

uint64_t g_renderBase = 0;
uint64_t g_voiceBase[3] = {};
uint64_t g_waitBase = 0;
uint64_t g_unassignBase = 0;
uint32_t g_audioSyncBase = 0;
uint64_t g_readsBase = 0;
uint64_t g_reads = 0;

uint64_t g_blocksRendered = 0;
int32_t g_stops = 0;
int64_t g_firstStop = -1;
bool g_wasPlaying = false;
int32_t g_direnessMax = 0;
int32_t g_voicesMax = 0;
/// Playing ticks whose output was not in the channel count the run asked for.
int32_t g_wrongWidthTicks = 0;
uint64_t g_captured = 0;
// Audio-tier allocations at the capture's start, and those made while it ran (RS-ALLOC).
uint32_t g_allocationBase = 0;
uint32_t g_allocations = 0;

/// The song's name as the load gives it: the file name without its folder or extension.
std::string expectedName(const std::string& path) {
	std::string name = path.substr(path.find_last_of('/') + 1);
	if (const auto dot = name.find_last_of('.'); dot != std::string::npos) {
		name.resize(dot);
	}
	return name;
}

void stepOpen() {
	// Also renames the current song to the file name WITH its extension, while a completed load names the new song
	// without it: so a load that gives up cannot leave behind a song whose name matches.
	if (g_openTicks == 0) {
		currentSong->setSongFullPath(g_songPath.c_str());
	}
	if (g_openTicks++ < kPreRollTicks) {
		return;
	}
	songLoader.beginLoad(g_songPath);
	g_wait = Wait{g_report, "LOADED the load", kMaxWaitTicks};
	g_stage = Stage::Loading;
}

void stepLoading() {
	switch (g_wait.poll(!songLoader.loadInFlight())) {
	case WaitState::Pending:
		return;
	case WaitState::Expired:
		g_stage = Stage::Report;
		return;
	case WaitState::Met:
		break;
	}
	const std::string want = expectedName(g_songPath);
	const std::string got = currentSong->project.metadata.name.c_str();
	const char* view = deluge::ui::scenes::spec::app_root_is(deluge::ui::scenes::root_kind::kSession)    ? "session"
	                   : deluge::ui::scenes::spec::app_root_is(deluge::ui::scenes::root_kind::kArranger) ? "arranger"
	                                                                                                     : "other";
	// The session clips set to play, and the notes they hold: a song whose clips hold nothing plays silence.
	int32_t playingClips = 0;
	int32_t notes = 0;
	for (int32_t c = 0; c < std::ssize(currentSong->live.clips.session_clips); c++) {
		Clip* clip = currentSong->live.clips.session_clips[c];
		if (!clip->activeIfNoSolo) {
			continue;
		}
		playingClips++;
		if (clip->type == ClipType::INSTRUMENT) {
			for (const NoteRow& row : static_cast<InstrumentClip*>(clip)->noteRows) {
				notes += static_cast<int32_t>(std::ssize(row.notes()));
			}
		}
	}
	printf("RS-LOADED name=%s outputs=%d view=%s playing_clips=%d notes=%d\n", got.c_str(),
	       static_cast<int>(currentSong->getNumOutputs()), view, playingClips, notes);
	// Which of the song's own params play automation: the master's, which play in the arranger.
	printf("RS-SONGPARAMS automated=%d\n",
	       currentSong->paramManager.getUnpatchedParamSetSummary()->containsAutomation() ? 1 : 0);
	if (got != want) {
		const std::optional<Error> stageError = songLoader.takeStageFailure();
		printf("RS-LOADED stage_error=%d\n", stageError.has_value() ? static_cast<int>(*stageError) : 0);
		// The load gave up: the name still carries the extension stepOpen gave it.
		g_report.fail("LOADED the song asked for is not the song loaded");
		g_stage = Stage::Report;
		return;
	}
	if (const char* rebuild = std::getenv("RENDER_REBUILD_DRUMS"); rebuild != nullptr && *rebuild == '1') {
		const deluge::harness::DrumRebuildCounts counts = deluge::harness::rebuild_every_drum(*currentSong);
		printf("RS-REBUILT drums=%d failed=%d\n", static_cast<int>(counts.rebuilt), static_cast<int>(counts.failed));
		if (counts.failed != 0) {
			g_report.fail("REBUILT a drum could not be built from its record");
		}
	}
	g_stage = Stage::Play;
}

void stepPlay() {
	g_renderBase = deluge_host_render_count();
	for (uint8_t tier = 0; tier < 3; tier++) {
		g_voiceBase[tier] = deluge_sim_voice_render_count(tier);
	}
	g_waitBase = deluge_sim_underrun_wait_count();
	g_unassignBase = deluge_sim_underrun_unassign_count();
	g_audioSyncBase = deluge_tier_sync_audio_total();
	g_readsBase = deluge_sim_card_reads();
	deluge_streaming_set_fill_latency_ms(g_model.delayMs);
	deluge_streaming_set_fill_read_latency_us(g_model.readUs);
	g_inBurst = false;
	if (g_stereo) {
		// The app reads its sockets in its input routine, on a UI timer the harness does not tick; read them now, so
		// the headphones plugged in at the start count from the first captured block.
		inputRoutine();
	}
	g_allocationBase = deluge::memory::audioTierAllocations();
	deluge::output_trace::midi.reset(); // what the render sends while the output is captured (RS-MIDI-OUT, RS-CV)
	deluge::output_trace::cv.reset();
	deluge_host_capture_start();
	if (g_arrangeRecord) {
		if (g_undoTake || g_undoMidTakeAt) {
			dumpSongLanes("RS-SONGLANE-BEFORE");
		}
		if (g_undoMidTakeAt) {
			dumpTakeInstances("RS-TAKE-BEFORE");
			printf("RS-TAKE-ARRANGED-BEFORE n=%d\n",
			       static_cast<int>(std::ssize(currentSong->live.clips.arrangement_only_clips)));
		}
		beginArrangementRecording();
	}
	else {
		if (g_overdub) {
			// The clip the loop command overdubs: the current one, armed for recording, as a user would leave it
			g_overdubSource = sessionClipOf(OutputType::SYNTH);
			if (g_overdubSource == nullptr) {
				g_report.fail("OVERDUB the song has no synth session clip");
			}
			else {
				g_overdubSource->armedForRecording = true;
				currentSong->setCurrentClip(g_overdubSource);
			}
		}
		if (g_playFrom) {
			// <> + play from the arranger's screen: the press starts from its scroll in cross-screen mode.
			currentSong->persistentView.xScroll[NAVIGATION_ARRANGEMENT] = *g_playFrom;
			currentSong->persistentView.arrangerAutoScrollModeActive = true;
		}
		playbackHandler.playButtonPressed(kInternalButtonPressLatency);
	}
	g_wasPlaying = false;
	g_ticks = 0;
	g_stage = Stage::Playing;
}

void stepPlaying() {
	const bool playing = playbackHandler.isEitherClockActive();
	if (g_wasPlaying && !playing) {
		if (g_stops++ == 0) {
			g_firstStop = static_cast<int64_t>(deluge_host_render_count() - g_renderBase);
		}
	}
	g_wasPlaying = playing;
	g_direnessMax = std::max(g_direnessMax, static_cast<int32_t>(AudioEngine::cpuDireness));
	g_voicesMax = std::max(g_voicesMax, static_cast<int32_t>(AudioEngine::getNumVoices()));
	if (AudioEngine::renderInStereo != g_stereo) {
		g_wrongWidthTicks++;
	}
	g_blocksRendered = deluge_host_render_count() - g_renderBase;
	if (!g_stutterAt.empty()) {
		runStutters(g_blocksRendered);
	}
	if (g_tempoAsked && !g_tempoDone && g_blocksRendered >= g_tempoAt) {
		currentSong->setBPM(g_tempoBpm);
		g_tempoDone = true;
		printf("RS-TEMPO block=%llu bpm=%.1f\n", static_cast<unsigned long long>(g_blocksRendered),
		       static_cast<double>(g_tempoBpm));
	}
	if (g_playFrom && !g_lateSeen) {
		for (AudioClip* clip : AudioClips::everywhere(currentSong)) {
			g_lateSeen = g_lateSeen || clip->doingLateStart;
		}
	}
	while (g_resizesDone < g_resizeAt.size() && g_blocksRendered >= g_resizeAt[g_resizesDone].block) {
		resizeClip(g_blocksRendered, g_resizeAt[g_resizesDone]);
		g_resizesDone++;
	}
	while (g_switchesDone < g_switchAt.size() && g_blocksRendered >= g_switchAt[g_switchesDone]) {
		switchDelays(g_blocksRendered);
		g_switchesDone++;
	}
	while (g_modFxSwitchesDone < g_modFxSwitchAt.size()
	       && g_blocksRendered >= g_modFxSwitchAt[g_modFxSwitchesDone].block) {
		switchModFx(g_blocksRendered, g_modFxSwitchAt[g_modFxSwitchesDone]);
		g_modFxSwitchesDone++;
	}
	while (g_modFxClearsDone < g_modFxClearAt.size() && g_blocksRendered >= g_modFxClearAt[g_modFxClearsDone].block) {
		clearModFx(g_blocksRendered, g_modFxClearAt[g_modFxClearsDone]);
		g_modFxClearsDone++;
	}
	while (g_reverbSwitchesDone < g_reverbSwitchAt.size()
	       && g_blocksRendered >= g_reverbSwitchAt[g_reverbSwitchesDone].block) {
		switchReverb(g_blocksRendered, g_reverbSwitchAt[g_reverbSwitchesDone]);
		g_reverbSwitchesDone++;
	}
	if (g_metronomeAt && !g_metronomeDone && g_blocksRendered >= *g_metronomeAt) {
		playbackHandler.toggleMetronomeStatus();
		g_metronomeDone = true;
		printf("RS-METRONOME block=%llu on=%d\n", static_cast<unsigned long long>(g_blocksRendered),
		       playbackHandler.metronomeOn ? 1 : 0);
	}
	while (g_launchesDone < g_launchAt.size() && g_blocksRendered >= g_launchAt[g_launchesDone].block) {
		const Launch& launch = g_launchAt[g_launchesDone++];
		const auto& clips = currentSong->live.clips.session_clips;
		if (launch.clip < 0 || launch.clip >= std::ssize(clips)) {
			g_report.fail("LAUNCH the song has no session clip %d", launch.clip);
			continue;
		}
		session.apply({.kind = deluge::playback::LaunchCommand::Kind::TOGGLE,
		               .clip = deluge::project::ClipId{clips[launch.clip]->id()},
		               .button_latency = kInternalButtonPressLatency});
		printf("RS-LAUNCH block=%llu clip=%d\n", static_cast<unsigned long long>(g_blocksRendered), launch.clip);
	}
	if (g_undoMidTakeAt && !g_undoneMidTake && g_blocksRendered >= *g_undoMidTakeAt) {
		g_undoneMidTake = true;
		const bool recording = playbackHandler.recording == RecordingMode::ARRANGEMENT;
		actionLogger.undo();
		printf("RS-TAKE-MIDUNDO block=%llu was_recording=%d recording=%d\n",
		       static_cast<unsigned long long>(g_blocksRendered), recording ? 1 : 0,
		       playbackHandler.recording != RecordingMode::OFF ? 1 : 0);
		dumpTakeInstances("RS-TAKE-MIDUNDONE");
		printf("RS-TAKE-ARRANGED-MIDUNDONE n=%d\n",
		       static_cast<int>(std::ssize(currentSong->live.clips.arrangement_only_clips)));
		dumpSongLanes("RS-SONGLANE-MIDUNDONE");
	}
	stepOverdub(g_blocksRendered);
	while (g_knobsDone < g_knobAt.size() && g_blocksRendered >= g_knobAt[g_knobsDone].block) {
		turnKnob(g_blocksRendered, g_knobAt[g_knobsDone]);
		g_knobsDone++;
	}
	if (g_sourceEditAt && !g_sourceEdited && g_blocksRendered >= *g_sourceEditAt) {
		editSource(g_blocksRendered);
		g_sourceEditAt.reset();
	}
	const bool burst = g_model.burstBlocks != 0 && g_blocksRendered >= g_model.burstStart
	                   && g_blocksRendered < g_model.burstStart + g_model.burstBlocks;
	if (burst != g_inBurst) {
		deluge_streaming_set_fill_latency_ms(burst ? g_model.burstMs : g_model.delayMs);
		g_inBurst = burst;
	}
	if (g_blocksRendered >= g_blocksWanted) {
		g_reads = deluge_sim_card_reads() - g_readsBase;
		g_captured = deluge_host_capture_stop();
		g_allocations = deluge::memory::audioTierAllocations() - g_allocationBase;
		if (playing) {
			playbackHandler.playButtonPressed(kInternalButtonPressLatency);
		}
		g_stage = Stage::Report;
		return;
	}
	// A block takes about 2.9 virtual milliseconds and a tick about two, so twice the blocks in ticks is ample.
	if (++g_ticks > static_cast<int64_t>(g_blocksWanted) * 2 + 1000) {
		g_report.fail("RENDER the render stopped short of the blocks asked for");
		g_captured = deluge_host_capture_stop();
		g_allocations = deluge::memory::audioTierAllocations() - g_allocationBase;
		g_stage = Stage::Report;
	}
}

void report() {
	deluge::modulation::setTakeLoopEndHook(nullptr);
	deluge_streaming_set_fill_latency_ms(0);
	deluge_streaming_set_fill_read_latency_us(0);
	printf("RS-MODEL fill_delay_ms=%u fill_read_us=%u burst=%llu:%llu:%u\n", g_model.delayMs, g_model.readUs,
	       static_cast<unsigned long long>(g_model.burstStart), static_cast<unsigned long long>(g_model.burstBlocks),
	       g_model.burstMs);
	printf("RS-RENDER blocks=%llu stops=%d first_stop=%lld voices_max=%d direness_max=%d\n",
	       static_cast<unsigned long long>(g_blocksRendered), g_stops, static_cast<long long>(g_firstStop), g_voicesMax,
	       g_direnessMax);
	if (g_stops != 0) {
		g_report.fail("RENDER playback stopped before the blocks asked for were rendered");
	}
	if (g_arrangeRecord) {
		// The render lists no clip: each take's clip reaches the model by id at a commit
		const deluge::channel::MadeClipCounts takes = deluge::channel::made_clip_counts();
		if (takes.handed_in == 0) {
			g_report.fail("TAKE-CLIPS no take clip was handed in at a commit");
		}
		if (takes.listed_early != 0) {
			g_report.fail("TAKE-CLIPS the render listed %u take clip(s) before their commit", takes.listed_early);
		}
	}
	// The app's own job ends refreshed the records: launches, arrangement recording and its end included
	const std::string topology = currentSong != nullptr ? deluge::harness::topology_incoherence(*currentSong) : "";
	printf("RS-TOPOLOGY coherent=%d %s\n", topology.empty() ? 1 : 0, topology.c_str());
	if (!topology.empty()) {
		g_report.fail("TOPOLOGY the records differ from the song's lists");
	}
	if (const std::string shadow = deluge::harness::topology_shadow_failure("RS"); !shadow.empty()) {
		g_report.fail("TOPOLOGY-SHADOW %s", shadow.c_str());
	}
	if (const std::string walk = deluge::harness::render_walk_failure("RS"); !walk.empty()) {
		g_report.fail("TOPOLOGY-WALK %s", walk.c_str());
	}
	// RENDER_EXPECT_SNAPSHOT_INSTANCES=1: the song plays arrangement instances, so the render tier must have read them
	// from the published snapshot at least once (a reader that never takes it would still render the lists' instances)
	if (const char* expect = std::getenv("RENDER_EXPECT_SNAPSHOT_INSTANCES");
	    expect != nullptr && std::strcmp(expect, "1") == 0
	    && deluge::model::instance_read_counts().render_snapshot == 0) {
		g_report.fail("TOPOLOGY-INSTANCES the song plays its arrangement, but no render-tier read took the snapshot");
	}
	if (const std::string writes = deluge::harness::instance_writes_failure("RS"); !writes.empty()) {
		g_report.fail("INSTANCE-WRITES %s", writes.c_str());
	}
	// Each arrangement take's loop end found its next repeat written ahead by the drain (model/channel/take_repeats.h)
	const uint32_t repeatsLate = deluge::channel::take_repeats_late();
	printf("RS-TAKE-REPEAT-LATE n=%u\n", static_cast<unsigned>(repeatsLate));
	if (repeatsLate != 0) {
		g_report.fail("TAKE-REPEAT-LATE %u loop ends found no repeat ahead", static_cast<unsigned>(repeatsLate));
	}
	uint64_t voices[3];
	for (uint8_t tier = 0; tier < 3; tier++) {
		voices[tier] = deluge_sim_voice_render_count(tier) - g_voiceBase[tier];
	}
	printf("RS-VOICES audio=%llu storage=%llu interaction=%llu\n",
	       static_cast<unsigned long long>(voices[DELUGE_TIER_AUDIO]),
	       static_cast<unsigned long long>(voices[DELUGE_TIER_STORAGE]),
	       static_cast<unsigned long long>(voices[DELUGE_TIER_INTERACTION]));
	const uint32_t audioSync = deluge_tier_sync_audio_total() - g_audioSyncBase;
	printf("RS-TIER-SYNC-AUDIO total=%u\n", audioSync);
	if (audioSync != 0) {
		g_report.fail("TIER-SYNC-AUDIO the render made a synchronous card call");
	}
	// Card reads while playing: sample data streamed from the card, rather than found resident.
	printf("RS-STREAM reads=%llu\n", static_cast<unsigned long long>(g_reads));
	printf("RS-UNDERRUN wait=%llu unassign=%llu\n",
	       static_cast<unsigned long long>(deluge_sim_underrun_wait_count() - g_waitBase),
	       static_cast<unsigned long long>(deluge_sim_underrun_unassign_count() - g_unassignBase));
	if (g_tempoAsked && !g_tempoDone) {
		g_report.fail("TEMPO the tempo change asked for never happened");
	}
	if (!g_stutterAt.empty()) {
		printf("RS-STUTTER applied=%d asked=%zu stuttered=%llu\n", g_stutterApplied, g_stutterAt.size() * 2,
		       static_cast<unsigned long long>(g_stutteredTicks));
		if (g_stutterApplied != static_cast<int32_t>(g_stutterAt.size() * 2) || g_stutteredTicks == 0
		    || (g_stutterRateAsked && !g_stutterRateDone)) {
			g_report.fail(
			    "STUTTER a stutter asked for did not begin and end, never stuttered, or missed its rate change");
		}
	}
	if (!g_switchAt.empty()) {
		printf("RS-DELAY-SWITCH switches=%zu asked=%zu tracks=%d\n", g_switchesDone, g_switchAt.size(),
		       g_tracksSwitched);
		if (g_switchesDone != g_switchAt.size() || g_tracksSwitched != static_cast<int32_t>(g_switchAt.size())) {
			g_report.fail("DELAY-SWITCH a switch asked for did not switch exactly one audio track's delay");
		}
	}
	if (!g_modFxSwitchAt.empty()) {
		printf("RS-MODFX-SWITCH applied=%d asked=%zu types=%s ring=%d noring=%d grain=%d\n", g_tracksModFxSwitched,
		       g_modFxSwitchAt.size(), g_modFxSwitchedTypes.empty() ? "-" : g_modFxSwitchedTypes.c_str(),
		       g_modFxSwitchedRing, g_modFxSwitchedNoRing, g_modFxSwitchedGrain);
		if (g_modFxSwitchesDone != g_modFxSwitchAt.size()
		    || g_tracksModFxSwitched != static_cast<int32_t>(g_modFxSwitchAt.size())) {
			g_report.fail("MODFX-SWITCH a switch asked for did not switch exactly one audio track's mod FX");
		}
	}
	if (!g_modFxClearAt.empty()) {
		printf("RS-MODFX-CLEAR applied=%d asked=%zu ring=%d noring=%d grain=%d\n", g_tracksModFxCleared,
		       g_modFxClearAt.size(), g_modFxClearedRing, g_modFxClearedNoRing, g_modFxClearedGrain);
		if (g_modFxClearsDone != g_modFxClearAt.size()
		    || g_tracksModFxCleared != static_cast<int32_t>(g_modFxClearAt.size())) {
			g_report.fail("MODFX-CLEAR a clear asked for did not clear exactly one audio track's mod FX");
		}
	}
	if (!g_reverbSwitchAt.empty()) {
		printf("RS-REVERB-SWITCH applied=%d asked=%zu models=%s\n", g_reverbSwitched, g_reverbSwitchAt.size(),
		       g_reverbSwitchedModels.empty() ? "-" : g_reverbSwitchedModels.c_str());
		if (g_reverbSwitchesDone != g_reverbSwitchAt.size()
		    || g_reverbSwitched != static_cast<int32_t>(g_reverbSwitchAt.size())) {
			g_report.fail("REVERB-SWITCH a reverb switch asked for was not applied");
		}
	}
	if (!g_resizeAt.empty()) {
		printf("RS-RESIZE applied=%d asked=%zu live=%d\n", g_resizesApplied, g_resizeAt.size(), g_resizesLive);
		if (g_resizesApplied != static_cast<int32_t>(g_resizeAt.size())) {
			g_report.fail("RESIZE a clip resize asked for was not applied");
		}
	}
	if (g_playFrom) {
		printf("RS-PLAYFROM asked=%d started=%d late=%d\n", *g_playFrom,
		       static_cast<int>(arrangement.playbackStartedAtPos), g_lateSeen ? 1 : 0);
	}
	if (g_metronomeAt) {
		printf("RS-METRONOME applied=%d on=%d\n", g_metronomeDone ? 1 : 0, playbackHandler.metronomeOn ? 1 : 0);
		if (!g_metronomeDone || !playbackHandler.metronomeOn) {
			g_report.fail("METRONOME the metronome was not switched on");
		}
	}
	if (g_arrangeRecord) {
		// The last job's batch taken, as the render's next block would: what the take's end dropped reaches it
		deluge::modulation::publishDirtyLanes(true);
		currentSong->live.rows.settle(*currentSong);
		// Every collection's published snapshot holds its model's lanes once the take is over: a take whose repeats
		// were appended where nothing republished them plays lanes the model no longer holds
		const int32_t stale = deluge::modulation::checkPublished(*currentSong);
		printf("RS-TAKE-STALE collections=%d\n", static_cast<int>(stale));
		if (stale != 0) {
			g_report.fail("TAKE-STALE a collection's published lanes are not its model's after the take");
		}
		dumpTakes();
		dumpTakeInstances();
		if (g_undoTake) {
			dumpSongLanes("RS-SONGLANE-TAKEN");
			const bool undone = actionLogger.revert(BEFORE, false, false);
			printf("RS-TAKE-UNDO undone=%d\n", undone ? 1 : 0);
			dumpTakeInstances("RS-TAKE-UNDONE");
			dumpSongLanes("RS-SONGLANE-UNDONE");
			const bool redone = actionLogger.revert(AFTER, false, false);
			printf("RS-TAKE-REDO redone=%d\n", redone ? 1 : 0);
			dumpTakeInstances("RS-TAKE-REDONE");
			dumpSongLanes("RS-SONGLANE-REDONE");
		}
		printf("RS-TAKE-PLAYED checked=%d mismatched=%d\n", g_playedChecked, g_playedMismatched);
#if ALPHA_OR_BETA_VERSION
		uint32_t repeats = 0;
		for (Clip* clip : currentSong->live.clips.arrangement_only_clips) {
			if (clip->type == ClipType::INSTRUMENT) {
				auto* take = static_cast<InstrumentClip*>(clip);
				repeats += take->repeats.appended.load();
				for (NoteRow& row : take->noteRows) {
					repeats += row.repeats.appended.load();
				}
			}
		}
		printf("RS-TAKE-REPEATS repeats=%u swaps=%u misses=%u latch_without_copy=%u copies_ended=%u "
		       "render_take_ends=%u spare_misses=%u render_made_collections=%u\n",
		       repeats, deluge::modulation::stagedRepeatSwaps, deluge::modulation::stagedRepeatMisses,
		       deluge::modulation::latchWritesWithoutCopy, deluge::modulation::copiesEndedAtLoopEnd(),
		       deluge::modulation::renderTakeEnds, deluge::modulation::audioSpareMisses,
		       deluge::modulation::renderMadeCollections);
		if (deluge::modulation::audioSpareMisses != 0 || deluge::modulation::renderMadeCollections != 0) {
			g_report.fail("TAKE-REPEATS an audio take's loop end made its next take on the render, or found no spare");
		}
		if (deluge::modulation::latchWritesWithoutCopy != 0 || deluge::modulation::copiesEndedAtLoopEnd() != 0
		    || deluge::modulation::renderTakeEnds != 0) {
			g_report.fail(
			    "TAKE-REPEATS a take's recording stopped at a loop end: a copy ended there, or a latch write was "
			    "skipped for want of one");
		}
		int32_t spares = 0;
		for (Clip* clip : currentSong->live.clips.arrangement_only_clips) {
			spares += clip->type == ClipType::AUDIO && static_cast<AudioClip*>(clip)->spare.load() != nullptr ? 1 : 0;
		}
		const int32_t staged = deluge::modulation::stagedSnapshotsLeft(*currentSong);
		printf("RS-TAKE-LEFT spares=%d staged=%d\n", spares, static_cast<int>(staged));
		if (spares != 0 || staged != 0) {
			g_report.fail("TAKE-LEFT a spare or a staged snapshot was left after recording ended");
		}
		// A take undone while it recorded took its clips, and their repeat counts, with it: only the misses still count
		const bool repeats_counted = !g_undoneMidTake;
		if (deluge::modulation::stagedRepeatMisses != 0
		    || (repeats_counted && deluge::modulation::stagedRepeatSwaps != repeats)) {
			g_report.fail("TAKE-REPEATS a take's repeat was not staged and swapped in at its loop end");
		}
#endif
		printf("RS-KNOB applied=%d asked=%zu\n", g_knobsApplied, g_knobAt.size());
		if (g_knobsApplied != static_cast<int32_t>(g_knobAt.size())) {
			g_report.fail("KNOB a knob turn asked for did not land in its clip's take");
		}
		if (g_sourceEditAsked && !g_sourceEdited) {
			g_report.fail("SOURCE-EDIT the source edit asked for was not applied");
		}
		if (g_playedChecked == 0) {
			g_report.fail("TAKE-PLAYED no take grew by a repeat with automation in it");
		}
	}
	printf("RS-DELAY-OFF silenced=%u\n", deluge::effects::off_silenced_blocks());
	const deluge::host::HostMemory::Stats memory = deluge::memory::hostMemory().stats();
	printf("RS-DELAY-ARENA shortfalls=%u regions=%u jobs=%u\n", memory.shortfalls, memory.regions, memory.runs);
	printf("RS-CAPTURE frames=%llu stereo=%d\n", static_cast<unsigned long long>(g_captured), g_stereo ? 1 : 0);
	if (g_wrongWidthTicks != 0) {
		g_report.fail("CAPTURE %s", g_stereo ? "the app rendered in mono with headphones plugged in"
		                                     : "the app rendered in stereo with nothing plugged in");
	}
#if ALPHA_OR_BETA_VERSION
	const uint32_t storeEdits = deluge::renderStructuralEdits(deluge::StructuralContainer::PARAM_STORE);
	printf("RS-STORE render_edits=%u\n", storeEdits);
	printf("RS-SNAPSHOT model_reads=%u render_writes=%u requests_dropped=%u\n",
	       deluge::modulation::renderUnpublishedReads, deluge::modulation::renderModelWrites,
	       deluge::modulation::laneRequestOverflows);
	if (deluge::modulation::renderUnpublishedReads != 0 || deluge::modulation::renderModelWrites != 0) {
		g_report.fail("SNAPSHOT the render read or wrote a lane in the model");
	}
	if (deluge::modulation::laneRequestOverflows != 0) {
		g_report.fail("SNAPSHOT a lane request the render made found the queue full");
	}
	{
		using deluge::players::ManagerReadSite;
		const auto& by = deluge::players::playerManagerReadsBy;
		const auto at = [&](ManagerReadSite site) { return by[std::to_underlying(site)]; };
		printf("RS-PLAYER-READS manager_reads=%u sound=%u track=%u song=%u tick_automation=%u tick_step=%u arp=%u "
		       "preview=%u late_binds=%u\n",
		       deluge::players::playerManagerReads, at(ManagerReadSite::SoundFallback),
		       at(ManagerReadSite::TrackFallback), at(ManagerReadSite::SongFallback),
		       at(ManagerReadSite::TickAutomation), at(ManagerReadSite::TickStep), at(ManagerReadSite::ArpFallback),
		       at(ManagerReadSite::Preview), deluge::players::playerLateBinds);
		for (const ManagerReadSite site : kMustBeZero) {
			if (at(site) != 0) {
				g_report.fail("PLAYER-READS the render read a manager at a site that must read players only");
			}
		}
	}
	printf("RS-PLAYER-TAKELOOP loops=%u kept=%u\n", deluge::players::playerTakeLoops,
	       deluge::players::playerTakeLoopChanges);
	{
		const deluge::players::ReactionCounts& r = deluge::players::reactionCounts();
		printf("RS-REACTIONS lpf=%u patching=%u arp_rate=%u reverb_flag=%u expression=%u cc_send=%u\n", r.lpf,
		       r.patching, r.arp_rate, r.reverb_flag, r.expression, r.cc_send);
	}
	printf("RS-PLAYER-BINDINGS stale=%u owners=%u\n", deluge::players::playerStaleBindings,
	       deluge::players::playerOwnerMismatches);
	printf("RS-PLAYER-ROOM misses=%u\n", deluge::players::playerRoomMisses);
	printf("RS-ADDRESS-INDEX render_lookups=%u splits=%u\n", deluge::players::addressIndexRenderLookups,
	       deluge::players::addressIndexSplits);
	if (deluge::players::addressIndexRenderLookups != 0 || deluge::players::addressIndexSplits != 0) {
		g_report.fail("ADDRESS-INDEX the render looked up an address, or a lane's address named another collection");
	}
	if (deluge::players::playerRoomMisses != 0) {
		g_report.fail("PLAYER-ROOM a clip player's bind found no room for a row's set");
	}
	if (deluge::players::playerStaleBindings != 0) {
		g_report.fail("PLAYER-BINDINGS an edit changed what a player should play without announcing it");
	}
	if (deluge::players::playerOwnerMismatches != 0) {
		g_report.fail("PLAYER-BINDINGS a bound player's owner is not its owner's now (an id given after the bind)");
	}
	printf("RS-LANES splits=%u\n", deluge::modulation::laneSplits);
	if (deluge::modulation::laneSplits != 0) {
		g_report.fail("LANES the interaction tier resolved a lane the render does not read");
	}
	if (storeEdits != 0) {
		g_report.fail("STORE the render changed a lane store");
	}
	printf("RS-POSITIONS stray=%u\n", deluge::playback::strayPositionWrites);
	if (deluge::playback::strayPositionWrites != 0) {
		g_report.fail(
		    "POSITIONS the interaction tier moved the playhead while the render could tick, not excluding it");
	}
#endif
	if (g_overdub) {
		printOverdub("end");
		if (!g_overdubBegan) {
			g_report.fail("OVERDUB the overdub never began recording, so nothing was tested");
		}
		// The render's next overdub reaches the model through the channel, never a list the render writes
		const deluge::channel::MadeClipCounts made = deluge::channel::made_clip_counts();
		printf("RS-OVERDUB-CHANNEL render_overdubs=%u listed_early=%u\n", made.render_overdubs, made.listed_early);
#if ALPHA_OR_BETA_VERSION
		printf("RS-OVERDUB-SPARE missed=%u\n", deluge::modulation::overdubSpareMisses);
		if (deluge::modulation::overdubSpareMisses != 0) {
			g_report.fail("OVERDUB-SPARE a continuous-layering overdub began recording with no next overdub staged");
		}
#endif
		if (made.render_overdubs == 0 || made.listed_early != 0) {
			g_report.fail("OVERDUB-CHANNEL the render's overdub did not come through the channel");
		}
#if ALPHA_OR_BETA_VERSION
		// Undo steps opened and records made on the render (said, not compared with the baseline)
		printf("RS-UNDO-RENDER calls=%u closes=%u\n", deluge::modulation::renderUndoCalls,
		       deluge::modulation::renderUndoCloses);
#endif
	}
	printf("RS-ALLOC render_allocations=%u\n", g_allocations);
	printf("RS-MIDI-OUT messages=%u hash=%016llx\n", deluge::output_trace::midi.count,
	       static_cast<unsigned long long>(deluge::output_trace::midi.hash));
	printf("RS-CV writes=%u hash=%016llx\n", deluge::output_trace::cv.count,
	       static_cast<unsigned long long>(deluge::output_trace::cv.hash));
	g_report.printResult();
	g_stage = Stage::Done;
}

} // namespace

extern "C" {

void deluge_scenario_render_song_begin(void) {
	setvbuf(stdout, nullptr, _IOLBF, 0);
	g_stage = Stage::Open;
	g_report.reset();
	g_ticks = 0;
	g_openTicks = 0;
	g_stops = 0;
	g_firstStop = -1;
	g_direnessMax = 0;
	g_voicesMax = 0;
	g_wrongWidthTicks = 0;
	g_captured = 0;
	g_allocations = 0;
	// Headphones plugged in from boot make the app render in stereo, as the device does through them; otherwise it
	// renders in mono, as through the speaker.
	const char* stereo = std::getenv("RENDER_STEREO");
	g_stereo = stereo != nullptr && std::strcmp(stereo, "1") == 0;
	deluge_host_headphones(g_stereo);
	const char* song = std::getenv("RENDER_SONG");
	g_songPath = song != nullptr ? song : "";
	g_model = StorageModel{};
	g_model.delayMs = envU32("RENDER_FILL_DELAY_MS");
	g_model.readUs = envU32("RENDER_FILL_READ_US");
	readBurst(g_model);
	readSwitches();
	readTempo();
	readStutter();
	g_switchesDone = 0;
	g_tracksSwitched = 0;
	readModFxSwitches();
	g_modFxSwitchesDone = 0;
	g_tracksModFxSwitched = 0;
	g_modFxSwitchedTypes.clear();
	g_modFxSwitchedRing = 0;
	g_modFxSwitchedNoRing = 0;
	g_modFxSwitchedGrain = 0;
	readMetronome();
	readResizes();
	readPlayFrom();
	readArrangeRecord();
	readOverdub();
	deluge::modulation::setTakeLoopEndHook(g_arrangeRecord ? &checkTakePlayed : nullptr);
	g_playedChecked = 0;
	g_playedMismatched = 0;
	readReverbSwitches();
	g_reverbSwitchesDone = 0;
	g_reverbSwitched = 0;
	g_reverbSwitchedModels.clear();
	readModFxClears();
	g_modFxClearsDone = 0;
	g_tracksModFxCleared = 0;
	g_modFxClearedRing = 0;
	g_modFxClearedNoRing = 0;
	g_modFxClearedGrain = 0;
	if (const char* blocks = std::getenv("RENDER_BLOCKS")) {
		g_blocksWanted = std::strtoull(blocks, nullptr, 10);
	}
	if (g_songPath.empty()) {
		g_report.fail("LOADED RENDER_SONG names no song");
		g_stage = Stage::Report;
	}
}

bool deluge_scenario_render_song_complete(void) {
	return g_stage == Stage::Done;
}

void deluge_scenario_render_song_dispatch_step(void) {
	switch (g_stage) {
	case Stage::Open:
		stepOpen();
		break;
	case Stage::Loading:
		stepLoading();
		break;
	case Stage::Play:
		stepPlay();
		break;
	case Stage::Playing:
		stepPlaying();
		break;
	case Stage::Report:
		report();
		break;
	case Stage::Done:
		break;
	}
}

bool deluge_scenario_render_song_step_done(void) {
	return true;
}

int32_t deluge_scenario_render_song_failures(void) {
	return g_report.failures();
}

} // extern "C"
