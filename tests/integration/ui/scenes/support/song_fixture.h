#pragma once

/// @brief A real `Song` (and the clips/instruments a `MenuContext` is resolved from), built
///        directly on the host -- no `deluge_main()`, no UI, no SD card.
///
/// **Why direct construction and not the loadcheck shape** the legacy bring-up
/// that precedes a song, `deluge_boot()` (`src/deluge/deluge.cpp`), is almost entirely device
/// bring-up -- OLED probe, control surface, CV DAC, USB host/peripheral, PIC boot info -- and it
/// ends by calling `setupBlankSong()`, whose song is built out of `Song`'s own members
/// plus `Song::ensureAtLeastOneSessionClip()`. Only two things in that
/// path are actually load-bearing for owning a `Song`:
///
///   * the general-memory allocator, which self-initialises on first use (`GeneralMemoryAllocator::get()` ->
///     `deluge::memory::init_heaps()`, `GeneralMemoryAllocator::GeneralMemoryAllocator`
///     (`memory/general_memory_allocator.cpp`)), so nothing has to call it first; and
///   * `currentSong`, which the model's own stack helpers read.
///
/// and `Song::ensureAtLeastOneSessionClip` (`song/song.cpp`) builds its default synth with no card read, a
/// pure-model recipe for a synth clip:
/// `StorageManager::createNewInstrument` + `setupAsDefaultSynth` + `setAudioInstrument` +
/// `addOutput`. This header replays exactly that recipe, so no `startupConditionalTask` hook and
/// no change to `deluge_ui_scenes_spec`'s generated `main()` is needed.
///
/// Determinism: the `scenes_spec` ctest row runs with `DELUGE_HOST_DETERMINISTIC=1` and
/// `DELUGE_SD_ROOT=tests/fixtures/card` (`tests/integration/ui/scenes/CMakeLists.txt`); this fixture touches
/// neither the clock nor the card, so the per-spec rows are equally deterministic.
///
/// Ownership: fixtures are allocated out of the deluge heap and never freed -- a spec process is
/// short-lived and `quick_exit`s, and tearing a `Song` down drags in `AudioEngine::killAllVoices`
/// and the UI globals this header exists to avoid.

#include "definitions_cxx.hpp"
#include "io/midi/mapping_index_stale.h"
#include "memory/heaps.h"
#include "model/clip/audio_clip.h"
#include "model/clip/clip_writes.h"
#include "model/clip/instrument_clip.h"
#include "model/drum/drum.h"
#include "model/drum/gate_drum.h"
#include "model/fx/chain_params.h"
#include "model/instrument/cv_instrument.h"
#include "model/instrument/kit.h"
#include "model/instrument/midi_instrument.h"
#include "model/model_stack.h"
#include "model/note/note_row.h"
#include "model/output.h"
#include "model/project_bridge/param_held.h"
#include "model/project_bridge/row_stack.h"
#include "model/project_bridge/topology_bridge.h"
#include "model/song/song.h"
#include "modulation/params/param_manager.h"
#include "processing/sound/sound_drum.h"
#include "processing/sound/sound_instrument.h"
#include "project/arrangement.h"
#include "project/lane_write_scope.h"
#include "project/unrecorded.h"
#include "storage/storage_manager.h"
#include "support/current_song.h"

#include <cstdint>
#include <string>
#include <string_view>

import deluge.note_devices.arp.params;

namespace deluge::ui::scenes::spec {

/// @brief A song plus the one clip a spec resolves a `MenuContext` from.
struct SongFixture {
	Song* song = nullptr;
	InstrumentClip* clip = nullptr;
	Instrument* instrument = nullptr;
};

/// @brief Make @p song the current song (or none), as the app does at every assignment: markSongChanged() drops what
///        is kept for the song before it, the takeover states of its learned knobs, and marks the index stale.
/// @param song The song, or null.
inline void make_current(Song* song) {
	deluge::test::make_current(song);
	deluge::markSongChanged();
}

namespace detail {

template <typename T, typename... Args>
inline T* place(Args&&... args) {
	void* memory = deluge::memory::alloc_fast(sizeof(T));
	return memory != nullptr ? new (memory) T(static_cast<Args&&>(args)...) : nullptr;
}

/// @brief `setupBlankSong()`'s song half minus its two UI calls
///        (`deluge::app::seat_root`, `setUIForLoadedSong`) and minus `AudioEngine`'s reverb pull.
inline Song* make_bare_song() {
	Song* song = place<Song>();
	song->paramManager.setupUnpatched();
	deluge::model::initGlobalParams(&song->paramManager);
	song->setupDefault();

	// `setupBlankSong()`'s `currentSong = preLoadedSong`. The scenes layer itself never reads this global
	// (`context.cpp` takes a `Song&`), but the model does, unguarded, in places a spec's writes can reach --
	// `isParamQuantizedStutter` (`modulation/params/param.cpp`), the `getCurrent*()`
	// helpers in `model/song/song.cpp`. Leaving it null would make those a latent crash for
	// the first spec that touches one. The most recently built fixture wins, which is what a spec
	// working with one song at a time wants.
	make_current(song); // as the app does: no state kept for the song before it is this one's
	return song;
}

/// @brief Attach `instrument` to `clip` and to `song` -- `Song::ensureAtLeastOneSessionClip`'s tail
///        (`song/song.cpp`), without the playback re-sync a spec has no clock for.
///
/// A MIDI or CV clip takes its instrument as `InstrumentClip::setInstrument` gives it one, so its manager has the
/// shape a song's own clip of that type has: a MIDI clip's CCs and arp, a CV clip's arp alone.
inline void attach(Song* song, InstrumentClip* clip, Instrument* instrument, ParamManagerForTimeline& params) {
	if (instrument->type == OutputType::MIDI_OUT || instrument->type == OutputType::CV) {
		clip->setNonAudioInstrument(instrument, song, &params);
	}
	else {
		clip->setAudioInstrument(instrument, song, true, &params);
	}
	song->addOutput(instrument);
	song->setCurrentClip(clip);
	deluge::model::clip_writes::adopt_all(*song); // the records hold the lists and tracks, as a load leaves them
	deluge::bridge::refresh_topology(*song);
}

inline InstrumentClip* make_session_clip(Song* song) {
	InstrumentClip* clip = place<InstrumentClip>(*song);
	clip->setLoopLength(kDefaultClipLength << song->settings().clock_scale);
	(void)song->live.clips.session_clips.insertClipAt(clip, 0);
	return clip;
}

} // namespace detail

/// @brief A song whose one session clip drives a default `SoundInstrument` --
///        `Song::ensureAtLeastOneSessionClip`'s card-less default synth (`song/song.cpp`).
inline SongFixture make_synth_song() {
	SongFixture f;
	f.song = detail::make_bare_song();
	f.clip = detail::make_session_clip(f.song);

	ParamManagerForTimeline params;
	auto* synth = static_cast<SoundInstrument*>(StorageManager::createNewInstrument(OutputType::SYNTH, &params));
	synth->dirPath = "SYNTHS";
	synth->name = "0";
	synth->setupAsDefaultSynth(&params);

	detail::attach(f.song, f.clip, synth, params);
	f.instrument = synth;
	return f;
}

/// @brief A song whose one session clip drives a `MIDIInstrument` (no `Sound`, no param manager of
///        its own beyond the clip's) -- the `OutputType::MIDI_OUT` arm of `setup()`'s "else" branch.
inline SongFixture make_midi_song() {
	SongFixture f;
	f.song = detail::make_bare_song();
	f.clip = detail::make_session_clip(f.song);

	ParamManagerForTimeline params;
	params.setupMIDI();
	auto* midi = static_cast<MIDIInstrument*>(StorageManager::createNewInstrument(OutputType::MIDI_OUT, &params));

	detail::attach(f.song, f.clip, midi, params);
	f.instrument = midi;
	return f;
}

/// @brief A song whose one session clip drives a `CVInstrument` -- the `OutputType::CV` arm of
///        `setup()`'s "else" branch, which resolves the same way the MIDI one does (no `Sound`, the
///        clip's own param manager and arp settings).
inline SongFixture make_cv_song() {
	SongFixture f;
	f.song = detail::make_bare_song();
	f.clip = detail::make_session_clip(f.song);

	ParamManagerForTimeline params;
	params.setupArpOnly(deluge::note_devices::arp::params::Owner::Clip); // a CV clip holds its arp's set alone
	// `createNewInstrument` has no CV arm at all -- it falls through to `Kit`
	// (`storage/storage_manager.cpp`); `createNewNonAudioInstrument` is the CV/MIDI one
	// and is what `Song`'s own CV path uses.
	auto* cv = static_cast<CVInstrument*>(StorageManager::createNewNonAudioInstrument(OutputType::CV, 0, 0));
	// The dual-channel mode `cv2SourceMenu` needs (`CVInstrument::setChannel` in `model/instrument/cv_instrument.h`).
	cv->setChannel(both);

	detail::attach(f.song, f.clip, cv, params);
	f.instrument = cv;
	return f;
}

/// @brief A song whose one session clip is an `AudioClip` over a new `AudioOutput`.
///
/// The audio-clip root's fixture. `Song::createNewAudioOutput` is the
/// model's own recipe and already adds the output to the song; the clip is placed and attached the
/// way `make_session_clip` places an `InstrumentClip`, with the host chain param set (`model::initGlobalParams`)
/// the audio-clip menus read.
struct AudioSongFixture {
	Song* song = nullptr;
	AudioClip* clip = nullptr;
	AudioOutput* output = nullptr;
};

inline AudioSongFixture make_audio_clip_song() {
	AudioSongFixture f;
	f.song = detail::make_bare_song();

	f.clip = detail::place<AudioClip>(*f.song);
	f.clip->setLoopLength(kDefaultClipLength << f.song->settings().clock_scale);
	f.clip->paramManager.setupUnpatched();
	deluge::model::initGlobalParams(&f.clip->paramManager);
	(void)f.song->live.clips.session_clips.insertClipAt(f.clip, 0);

	f.output = f.song->createNewAudioOutput();
	f.clip->output = f.output;
	f.song->setCurrentClip(f.clip);
	deluge::model::clip_writes::adopt_all(*f.song);
	deluge::bridge::refresh_topology(*f.song);
	return f;
}

/// @brief A song whose one session clip drives a `Kit` with no drums yet.
inline SongFixture make_kit_song() {
	SongFixture f;
	f.song = detail::make_bare_song();
	f.clip = detail::make_session_clip(f.song);

	ParamManagerForTimeline params;
	params.setupUnpatched();
	deluge::model::initGlobalParams(&params);
	auto* kit = static_cast<Kit*>(StorageManager::createNewInstrument(OutputType::KIT, &params));
	kit->dirPath = "KITS";
	kit->name = "0";

	detail::attach(f.song, f.clip, kit, params);
	f.instrument = kit;
	return f;
}

/// @brief Give @p f's song a second synth, named @p name in `SYNTHS`, on a session clip of its own; @p f's clip stays
///        current. A slot another instrument in the song holds.
/// @return The synth.
inline SoundInstrument* add_session_synth(SongFixture& f, std::string_view name) {
	ParamManagerForTimeline params;
	InstrumentClip* const clip = detail::make_session_clip(f.song);
	auto* synth = static_cast<SoundInstrument*>(StorageManager::createNewInstrument(OutputType::SYNTH, &params));
	synth->dirPath = "SYNTHS";
	synth->name = std::string{name};
	synth->setupAsDefaultSynth(&params);
	detail::attach(f.song, clip, synth, params);
	f.song->setCurrentClip(f.clip);
	return synth;
}

/// @brief Seeds session macro @p slot of @p song as @p macro: the song as given, recorded nowhere.
inline void seed_session_macro(Song& song, std::size_t slot, const deluge::project::SessionMacro& macro) {
	const deluge::project::LaneWriteScope seed{deluge::project::LaneWrite::Fresh};
	song.project.session_macros.write(deluge::project::kUnrecorded)->slots[slot] = macro;
}

/// @brief Give a kit fixture one drum with a note row, and select it -- the model half of
///        `InstrumentClipView::createDrumForAuditionedNoteRow`
///        (`origin/main:src/deluge/gui/views/instrument_clip_view.cpp`).
///
/// `T` is `SoundDrum`, `MIDIDrum` or `GateDrum`. Returns the drum, already `kit->selected_drum()`.
template <typename T>
inline T* add_drum(SongFixture& f) {
	auto* kit = static_cast<Kit*>(f.instrument);

	T* drum = detail::place<T>();

	ParamManagerForTimeline params;
	if constexpr (std::is_same_v<T, SoundDrum>) {
		params.setupWithPatching();
		Sound::initParams(&params);
		drum->setupAsSample(&params);
		deluge::bridge::hold_params(drum, f.clip, &params, true);
	}

	kit->addDrum(drum);

	// One note row per drum, as the kit's own reader does; `setDrum` copies the backed-up param
	// manager onto the row (which is what `setup()`'s SoundDrum branch then reads).
	alignas(ModelStackWithAutoParam) char stack_memory[MODEL_STACK_MAX_SIZE];
	ModelStackWithTimelineCounter* stack = setupModelStackWithTimelineCounter(stack_memory, f.song, f.clip);
	int32_t row_index = 0;
	NoteRow* row = f.clip->createNewNoteRowForKit(stack, /*atStart=*/false, &row_index);
	ModelStackWithNoteRow* row_stack = stack->addNoteRow(row_index, row);
	row->setDrum(drum, kit, row_stack);

	kit->select_drum(drum);
	return drum;
}

/// @brief @p drum's stack in the current clip, built in @p memory through the row bridge: its row there and the row's
///        params, or the song's backup of them.
inline ModelStackWithThreeMainThings* drum_stack(void* memory, Drum& drum) {
	return deluge::bridge::drum_stack_at(memory, *currentSong, *drum.kit, getCurrentInstrumentClip(), *drum.lane());
}

/// @brief Can @p drum hold note tails, as the kit arp's inclusion asks it: `Sound::allowNoteTails` on its own stack. A
///        non-sound drum always can.
inline bool drum_allows_note_tails(Drum* drum) {
	if (drum == nullptr || drum->type != DrumType::SOUND) {
		return true;
	}
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
	return static_cast<SoundDrum*>(drum)->allowNoteTails(drum_stack(memory, *drum)->addSoundFlags(),
	                                                     /*disregardSampleLoop=*/true);
}

} // namespace deluge::ui::scenes::spec
