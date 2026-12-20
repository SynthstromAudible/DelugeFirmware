#pragma once
/// @file
/// @brief The songs the session's differential rigs play on: the boot song, and eight clips of every type over three
///        sections, built the same for the session view's rig and the performance view's.

#include "arp/params.h"
#include "base/error.h"
#include "board_layout.hpp"
#include "definitions_cxx.hpp"
#include "model/clip/clip_writes.h"
#include "model/fx/chain_params.h"
#include "model/project_bridge/topology_bridge.h"
#include "project/arrangement.h"
#include "project/lane_write_scope.h"
#include "support/song_fixture.h"

#include "model/clip/audio_clip.h"
#include "model/clip/instrument_clip.h"
#include "model/instrument/kit.h"
#include "model/model_stack.h"
#include "model/output.h"
#include "model/song/song.h"
#include "playback/mode/session.h"
#include "processing/sound/sound_drum.h"
#include "storage/storage_manager.h"

#include "model/action/action.h"
#include "model/action/action_logger.h"
#include "playback/playback_handler.h"
#include <cstdint>
#include <format>
#include <string>

namespace deluge::ui::test::session {

/// @brief Which song a case plays on.
enum class SongKind : uint8_t {
	/// The boot song: one synth clip in section 0.
	Boot,
	/// Eight clips over three sections, one of each clip type: two synth clips on one synth and one on another, two
	/// kit clips on one kit of one drum, a MIDI, a CV and an audio clip.
	EightClips,
};

namespace detail {

/// @brief A new session clip at the end of the session order, on a new instrument of @p type, in @p section.
inline InstrumentClip* add_instrument_clip(Song* song, OutputType type, uint8_t section) {
	namespace spec = deluge::ui::scenes::spec;
	InstrumentClip* clip = spec::detail::place<InstrumentClip>(*song);
	clip->setLoopLength(kDefaultClipLength << song->project.transport.inside_world_tick_magnitude);
	(void)song->live.clips.session_clips.insertClipAt(clip, song->live.clips.session_clips.size());
	ParamManagerForTimeline params;
	Instrument* instrument = nullptr;
	switch (type) {
	case OutputType::SYNTH: {
		auto* synth = static_cast<SoundInstrument*>(StorageManager::createNewInstrument(OutputType::SYNTH, &params));
		synth->dirPath = "SYNTHS";
		synth->name = std::format("{}", song->getNumOutputs());
		synth->setupAsDefaultSynth(&params);
		instrument = synth;
		break;
	}
	case OutputType::KIT: {
		params.setupUnpatched();
		deluge::model::initGlobalParams(&params);
		auto* kit = static_cast<Kit*>(StorageManager::createNewInstrument(OutputType::KIT, &params));
		kit->dirPath = "KITS";
		kit->name = std::format("{}", song->getNumOutputs());
		instrument = kit;
		break;
	}
	case OutputType::MIDI_OUT:
		params.setupMIDI();
		instrument = StorageManager::createNewInstrument(OutputType::MIDI_OUT, &params);
		break;
	default:
		params.setupArpOnly(deluge::arp::Owner::CLIP); // a CV clip holds its arp's set alone
		instrument = StorageManager::createNewNonAudioInstrument(OutputType::CV, 0, 0);
		break;
	}
	spec::detail::attach(song, clip, instrument, params);
	clip->setSection(section);
	return clip;
}

/// @brief A second session clip on @p source's output, in @p section: legacy's grid clone of a track's clip.
inline Clip* add_clip_on_same_output(Song* song, Clip* source, uint8_t section) {
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
	ModelStackWithTimelineCounter* stack = setupModelStackWithSong(memory, song)->addTimelineCounter(source);
	if (source->clone(stack, false) != Error::NONE) {
		return nullptr;
	}
	auto* clip = static_cast<Clip*>(stack->getTimelineCounter());
	(void)song->live.clips.session_clips.insertClipAt(clip, song->live.clips.session_clips.size());
	clip->setSection(section);
	return clip;
}

/// @brief A new audio clip on a new audio output, in @p section.
inline AudioClip* add_audio_clip(Song* song, uint8_t section) {
	namespace spec = deluge::ui::scenes::spec;
	auto* clip = spec::detail::place<AudioClip>(*song);
	clip->setLoopLength(kDefaultClipLength << song->project.transport.inside_world_tick_magnitude);
	clip->paramManager.setupUnpatched();
	deluge::model::initGlobalParams(&clip->paramManager);
	(void)song->live.clips.session_clips.insertClipAt(clip, song->live.clips.session_clips.size());
	clip->output = song->createNewAudioOutput();
	clip->setSection(section);
	return clip;
}

} // namespace detail

/// @brief A fresh song of @p kind into @p f, made current: each output's first session clip its active clip and
///        each track its hue, as a saved song's are; the rows layout scrolled to show the boot song's one clip on the
///        top row, or all eight; the grid scrolled home.
inline void build_song(deluge::ui::scenes::spec::SongFixture& f, SongKind kind) {
	const deluge::project::LaneWriteScope seed1{
	    deluge::project::LaneWrite::Fresh}; // the spec's seed: nothing holds its records yet
	namespace spec = deluge::ui::scenes::spec;
	f = spec::make_synth_song();
	Song* song = f.song;
	if (kind == SongKind::EightClips) {
		InstrumentClip* const synth_a = f.clip;
		(void)detail::add_clip_on_same_output(song, synth_a, 1);
		(void)detail::add_instrument_clip(song, OutputType::SYNTH, 2);
		InstrumentClip* const kit = detail::add_instrument_clip(song, OutputType::KIT, 0);
		// A drum and its row, as every kit a song loads or the KIT button makes has: a kit clip with no rows is
		// a state the device does not reach, and a type change from one indexes a row that is not there.
		spec::SongFixture kit_fixture{.song = song, .clip = kit, .instrument = static_cast<Instrument*>(kit->output)};
		(void)spec::add_drum<SoundDrum>(kit_fixture);
		(void)detail::add_clip_on_same_output(song, kit, 1);
		(void)detail::add_instrument_clip(song, OutputType::MIDI_OUT, 1);
		(void)detail::add_instrument_clip(song, OutputType::CV, 2);
		(void)detail::add_audio_clip(song, 0);
	}
	spec::make_current(song);
	song->setCurrentClip(f.clip);
	// Each output's first session clip is its active clip, as a loaded song's are: the grid lays out the outputs
	// that have one.
	for (Clip* clip : song->live.clips.session_clips) {
		if (clip->output->getActiveClip() == nullptr) {
			alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
			(void)clip->output->setActiveClip(setupModelStackWithTimelineCounter(memory, song, clip),
			                                  PgmChangeSend::NEVER);
		}
	}
	// Each track its hue, as a saved song's tracks have: the grid gives a track with none the next of a sequence
	// that runs on across cases, which each side would then draw differently.
	int16_t hue = 1;
	for (Output* output = song->live.media.first_output; output != nullptr; output = output->next) {
		output->setColour(hue);
		hue = static_cast<int16_t>(hue + 23);
	}
	song->persistentView.sessionLayout = SessionLayoutType::SessionLayoutTypeRows;
	song->persistentView.songViewYScroll =
	    kind == SongKind::Boot ? 1 - kDisplayHeight : std::ssize(song->live.clips.session_clips) - kDisplayHeight;
	song->persistentView.songGridScrollX = 0;
	song->persistentView.songGridScrollY = 0;
	// The records hold the lists and tracks, as a load leaves them: the session's Edits work on them.
	deluge::model::clip_writes::adopt_all(*song);
	deluge::bridge::refresh_topology(*song);
}

/// @brief How many steps the undo log holds.
inline int32_t undo_steps() {
	int32_t n = 0;
	for (const Action* a = actionLogger.firstAction[BEFORE]; a != nullptr; a = a->nextAction) {
		n++;
	}
	return n;
}

/// @brief One letter for a clip's output type.
inline char type_letter(const Clip& clip) {
	if (clip.type == ClipType::AUDIO) {
		return 'a';
	}
	switch (clip.output->type) {
	case OutputType::SYNTH:
		return 's';
	case OutputType::KIT:
		return 'k';
	case OutputType::MIDI_OUT:
		return 'm';
	case OutputType::CV:
		return 'c';
	default:
		return '?';
	}
}

/// @brief The launch log: per session clip, in session order, whether it plays (`A`), is armed (`r` to start, `o` to
///        stop), solos (`S`), records (`R`) or is a pending overdub (`P`), its launch style and section; then the
///        session's queued launch tick, its repeats till launch and last armed section, and the transport.
inline std::string launch_log() {
	std::string out = "launch=";
	const auto& clips = currentSong->live.clips.session_clips;
	for (int32_t i = 0; i < std::ssize(clips); ++i) {
		Clip* c = clips[i];
		const char arm = c->armState == ArmState::OFF ? '-' : (c->activeIfNoSolo ? 'o' : 'r');
		out += std::format("{}{}{}{}{}{}{}/{}/{} ", i, type_letter(*c), c->activeIfNoSolo ? 'A' : '-', arm,
		                   c->soloingInSessionMode ? 'S' : '-', c->getCurrentlyRecordingLinearly() ? 'R' : '-',
		                   c->isPendingOverdub ? 'P' : '-', static_cast<int32_t>(c->launchStyle()), c->section());
	}
	out += std::format("queued={} repeats={} lastArmed={} play={} rec={}", ::session.launchEventAtSwungTickCount,
	                   ::session.numRepeatsTilLaunch, ::session.lastSectionArmed, playbackHandler.playbackState,
	                   static_cast<int32_t>(playbackHandler.recording));
	return out;
}

/// @brief Whether `song_digest` carries the undo depth. Legacy's frozen frames predate the session's clone, delete and
///        reorder becoming undo steps (P5-3b1), so the comparison against them leaves the depth out; `edit-undo-redo`
///        and `session_edits_spec` hold the steps themselves.
inline bool g_digest_undo = true;

/// @brief The song as the session view edits it: each session clip's type, output and clip names, colour and section;
///        the sections' repeats that are set; the layout and its scroll; the undo depth.
inline std::string song_digest() {
	std::string out = "clips=";
	const auto& clips = currentSong->live.clips.session_clips;
	for (int32_t i = 0; i < std::ssize(clips); ++i) {
		const Clip* c = clips[i];
		out += std::format("{}{}:{}:{}:{}:{} ", i, type_letter(*c), c->output->name, c->name, c->colourOffset(),
		                   c->section());
	}
	out += "repeats=";
	for (int32_t s = 0; s < kMaxNumSections; ++s) {
		const int16_t n = currentSong->project.arrangement.sections[s].num_repetitions;
		if (n != 0) {
			out += std::format("{}:{} ", s, n);
		}
	}
	out += "macros=";
	for (const auto& m : currentSong->project.arrangement.session_macros) {
		if (m.kind != deluge::project::SessionMacroKind::NO_MACRO || m.clip_id) {
			int32_t clip = -1;
			for (int32_t i = 0; i < std::ssize(clips); ++i) {
				if (m.clip_id && clips[i]->id() == *m.clip_id) {
					clip = i;
				}
			}
			out += std::format("{}:{}:{}:{} ", static_cast<int32_t>(m.kind), clip, m.output_id.value_or(0), m.section);
		}
		else {
			out += "- ";
		}
	}
	const auto& v = currentSong->persistentView;
	out += std::format("layout={} yScroll={} grid={},{}", static_cast<int32_t>(v.sessionLayout), v.songViewYScroll,
	                   v.songGridScrollX, v.songGridScrollY);
	if (g_digest_undo) {
		out += std::format(" undo={}", undo_steps());
	}
	return out;
}

} // namespace deluge::ui::test::session
