#pragma once

/// @file
/// @brief The setting rows a menu shows and the named skips: what `setting_descriptors_spec.cpp` and
///        `setting_names_spec.cpp` walk.
///
/// @warning Include this BEFORE `<cppspec.hpp>` (see `card_access.h`); it does so itself, in that order.

#include "effects/settings.h"
#include "instruments/classic/settings.h"
#include "model/lane_owner.h"
#include "modulation/sync.h"
#include "plugin/types/arp.h"
#include "plugin/types/plugin_id.h"
#include "plugin/types/setting.h"
#include "ports/menu_view_of.h"

#include "model/clip/instrument_clip.h"
#include "model/drum/gate_drum.h"
#include "model/drum/midi_drum.h"
#include "model/edits/arp_setting_for.h"
#include "model/edits/setting_edit.h"
#include "model/instrument/kit.h"
#include "model/model_stack.h"
#include "model/project_bridge/setting_projection.h"
#include "model/song/song.h"
#include "modulation/arpeggiator.h"
#include "processing/engines/audio_engine.h"
#include "processing/sound/sound.h"
#include "processing/sound/sound_drum.h"
#include "project/setting_group.h"
#include "support/held_gestures.h"
#include "ui/scenes/menu/context.h"
#include "ui/scenes/services/setting_names.h"

// Before <cppspec.hpp>: it #defines `it`, which collides with locals named `it` in the project headers.
#include "support/menu_engine.h"
#include "support/song_fixture.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#include "support/current_song.h"
#include "support/menu_context.h"

#include "cppspec.hpp"

import deluge.ui.l10n;
import deluge.serialization.value;
import deluge.note_devices.arp.params;

namespace spec = deluge::ui::scenes::spec;

/// The cases and rigs, in a named namespace (and inline) so every spec that includes this header shares one copy.
namespace descriptor_cases {

using deluge::plugin::SettingContext;
using deluge::plugin::SettingInfo;
using deluge::plugin::SettingKind;
using deluge::serialization::Value;
using deluge::ui::scenes::menu::MenuContext;
using Owner = SettingContext::Owner;

// ---------------------------------------------------------------------------------------------
// The fixtures and the contexts.

/// Point the song and the clip at what @p ctx edits.
inline void install(const MenuContext& ctx, Song* song) {
	deluge::test::make_current(song);
	const spec::MenuEngine engine = spec::menu_engine(ctx, *song);
	if (engine.clip != nullptr) {
		song->setCurrentClip(engine.clip);
	}
	deluge::ui::scenes::spec::stage({});
}

/// Where a case's row is shown, and what the sound there is set up as first.
enum class Where : uint8_t {
	SYNTH,         ///< a synth track, subtractive, both oscillators square
	SYNTH_SAMPLE,  ///< a synth track, subtractive, both oscillators samples
	SYNTH_FM,      ///< a synth track in FM
	SYNTH_RINGMOD, ///< a synth track in ring mod, both oscillators square
	SYNTH_DX7,     ///< a synth track in DX7 mode, its parked oscillators square
	KIT_LANE,      ///< a kit lane's sound, subtractive
	KIT,           ///< the whole kit (affect-entire): its own effects and arp
	KIT_GATE_ROW,  ///< the whole kit, with a gate row selected: legacy reads that row's kind
	MIDI_DRUM,     ///< a kit's MIDI row (its arp's host rows are settings there)
	GATE_DRUM,     ///< a kit's gate row
	MIDI_CLIP,     ///< a MIDI clip (its arp's host rows are settings there)
	CV_CLIP,       ///< a CV clip, both CV channels in use
	AUDIO_CLIP,    ///< an audio clip
	SONG,          ///< the song's own settings
};

struct Synth {
	spec::SongFixture song;
	MenuContext ctx{};
};
inline Synth& synth() {
	static Synth s = [] {
		Synth r;
		r.song = spec::make_synth_song();
		deluge::test::make_current(r.song.song); // the app binds through the song it plays
		r.ctx = deluge::ui::scenes::spec::ctx_of(*r.song.song, deluge::gui::menuViewOf(r.song.clip), 0, false, false,
		                                         false, false);
		return r;
	}();
	return s;
}

struct KitLane {
	spec::SongFixture song;
	SoundDrum* drum = nullptr;
	MenuContext ctx{};
};
inline KitLane& kit_lane() {
	static KitLane k = [] {
		KitLane r;
		r.song = spec::make_kit_song();
		r.drum = spec::add_drum<SoundDrum>(r.song);
		static_cast<Kit*>(r.song.instrument)->select_drum(r.drum);
		deluge::test::make_current(r.song.song); // the app binds through the song it plays
		r.ctx = deluge::ui::scenes::spec::ctx_of(*r.song.song, deluge::gui::menuViewOf(r.song.clip), 0, false, false,
		                                         false, false);
		return r;
	}();
	return k;
}

/// A kit whose one row is a non-sound drum of type @p T, selected.
template <typename T>
struct NonSoundRow {
	spec::SongFixture song;
	T* drum = nullptr;
};
template <typename T>
NonSoundRow<T>& non_sound_row() {
	static NonSoundRow<T> r = [] {
		NonSoundRow<T> out;
		out.song = spec::make_kit_song();
		out.drum = spec::add_drum<T>(out.song);
		return out;
	}();
	return r;
}

struct MidiClip {
	spec::SongFixture song;
	MenuContext ctx{};
};
inline MidiClip& midi_clip() {
	static MidiClip m = [] {
		MidiClip r;
		r.song = spec::make_midi_song();
		deluge::test::make_current(r.song.song); // the app binds through the song it plays
		r.ctx = deluge::ui::scenes::spec::ctx_of(*r.song.song, deluge::gui::menuViewOf(r.song.clip), 0, false, false,
		                                         false, false);
		return r;
	}();
	return m;
}

struct CvClip {
	spec::SongFixture song;
	MenuContext ctx{};
};
inline CvClip& cv_clip() {
	static CvClip c = [] {
		CvClip r;
		r.song = spec::make_cv_song();
		deluge::test::make_current(r.song.song); // the app binds through the song it plays
		r.ctx = deluge::ui::scenes::spec::ctx_of(*r.song.song, deluge::gui::menuViewOf(r.song.clip), 0, false, false,
		                                         false, false);
		return r;
	}();
	return c;
}

struct AudioClipRig {
	spec::AudioSongFixture song;
	MenuContext ctx{};
};
inline AudioClipRig& audio_clip() {
	static AudioClipRig a = [] {
		AudioClipRig r;
		r.song = spec::make_audio_clip_song();
		deluge::test::make_current(r.song.song); // the app binds through the song it plays
		r.ctx = deluge::ui::scenes::spec::ctx_of(*r.song.song, deluge::gui::menuViewOf(r.song.clip), 0, false, false,
		                                         false, false);
		return r;
	}();
	return a;
}

/// Set @p sound's setting at @p path to the word or number @p word.
inline void sound_setting(Sound& sound, std::string_view path, std::string_view word) {
	deluge::edits::settingFor(sound, path, Value::make_text(std::string(word)));
}

/// The song @p where's rig is in.
inline Song& song_of(Where where);

/// Resolve the context @p where's rig is in now, as `SoundEditor::setup` would, install it and return it. The song
/// is its own root here (the song view's), where `enter` edits the song from the audio clip's.
inline const MenuContext& settle(Where where) {
	static MenuContext ctx;
	const auto clip_of = [](Where w) -> Clip* {
		switch (w) {
		case Where::KIT_LANE:
		case Where::KIT:
			return kit_lane().song.clip;
		case Where::MIDI_DRUM:
			return non_sound_row<MIDIDrum>().song.clip;
		case Where::GATE_DRUM:
		case Where::KIT_GATE_ROW:
			return non_sound_row<GateDrum>().song.clip;
		case Where::MIDI_CLIP:
			return midi_clip().song.clip;
		case Where::CV_CLIP:
			return cv_clip().song.clip;
		case Where::AUDIO_CLIP:
			return audio_clip().song.clip;
		case Where::SONG:
			return nullptr;
		default:
			return synth().song.clip;
		}
	};
	Song& song = song_of(where);
	const bool song_root = where == Where::SONG;
	deluge::test::make_current(&song); // the app binds through the song it plays
	ctx = deluge::ui::scenes::spec::ctx_of(song, deluge::gui::menuViewOf(clip_of(where)), 0, false, song_root,
	                                       song_root, where == Where::KIT || where == Where::KIT_GATE_ROW);
	install(ctx, &song);
	return ctx;
}

/// Set up the sound @p where names, install its context and return it.
inline const MenuContext& enter(Where where, int8_t source = 0) {
	switch (where) {
	case Where::SYNTH:
	case Where::SYNTH_SAMPLE:
	case Where::SYNTH_FM:
	case Where::SYNTH_RINGMOD:
	case Where::SYNTH_DX7: {
		Synth& s = synth();
		Sound& sound = *spec::menu_engine(s.ctx, *s.song.song).sound;
		sound_setting(sound, "mode", "subtractive");
		const std::string_view type = where == Where::SYNTH_SAMPLE ? "sample" : "square";
		sound_setting(sound, "osc1/type", type);
		sound_setting(sound, "osc2/type", type);
		if (where == Where::SYNTH_FM) {
			sound_setting(sound, "mode", "fm");
		}
		if (where == Where::SYNTH_RINGMOD) {
			sound_setting(sound, "mode", "ringmod");
		}
		if (where == Where::SYNTH_DX7) {
			sound_setting(sound, "mode", "dx7");
		}
		deluge::test::make_current(s.song.song); // the app binds through the song it plays
		s.ctx = deluge::ui::scenes::spec::ctx_of(*s.song.song, deluge::gui::menuViewOf(s.song.clip), source, false,
		                                         false, false, false);
		install(s.ctx, s.song.song);
		return s.ctx;
	}
	case Where::KIT_LANE: {
		KitLane& k = kit_lane();
		sound_setting(*k.drum, "mode", "subtractive");
		deluge::test::make_current(k.song.song); // the app binds through the song it plays
		k.ctx = deluge::ui::scenes::spec::ctx_of(*k.song.song, deluge::gui::menuViewOf(k.song.clip), source, false,
		                                         false, false, false);
		install(k.ctx, k.song.song);
		return k.ctx;
	}
	case Where::KIT:
	case Where::KIT_GATE_ROW:
	case Where::MIDI_DRUM:
	case Where::GATE_DRUM:
		return settle(where);
	case Where::MIDI_CLIP: {
		MidiClip& m = midi_clip();
		install(m.ctx, m.song.song);
		return m.ctx;
	}
	case Where::CV_CLIP: {
		CvClip& v = cv_clip();
		install(v.ctx, v.song.song);
		return v.ctx;
	}
	case Where::AUDIO_CLIP:
	case Where::SONG: {
		AudioClipRig& a = audio_clip();
		install(a.ctx, a.song.song);
		return a.ctx;
	}
	}
	return synth().ctx;
}

inline Song& song_of(Where where) {
	switch (where) {
	case Where::KIT_LANE:
	case Where::KIT:
		return *kit_lane().song.song;
	case Where::MIDI_DRUM:
		return *non_sound_row<MIDIDrum>().song.song;
	case Where::GATE_DRUM:
	case Where::KIT_GATE_ROW:
		return *non_sound_row<GateDrum>().song.song;
	case Where::MIDI_CLIP:
		return *midi_clip().song.song;
	case Where::CV_CLIP:
		return *cv_clip().song.song;
	case Where::AUDIO_CLIP:
	case Where::SONG:
		return *audio_clip().song.song;
	default:
		return *synth().song.song;
	}
}

// ---------------------------------------------------------------------------------------------
// A row's stored value, set through its Edit and read back from its record.

/// Which table a row comes from, and so how its value is set and read.
enum class Family : uint8_t {
	INSTRUMENT,
	EFFECT,
	ARP,
	ARP_HOST,
	AUDIO_CLIP,
	SONG,
	CLIP_VALUES,
	SOUND_ROUTING,
	// The groups whose rows are named but not driven by the range, read and write checks.
	NOTE_ROW,
	CLIP,
	INSTRUMENT_DEVICE,
	AUDIO_INPUT,
	TRACK, ///< a track's own: Track Link
};

/// Whether @p where is a kit row (a drum), whose scope is one kit lane.
inline bool is_kit_lane(Where where) {
	return where == Where::KIT_LANE || where == Where::MIDI_DRUM || where == Where::GATE_DRUM;
}

/// The descriptor context the host passes for @p family's rows at @p where, under SettingContext's host contract: the
/// scope of the family's group (a track's, a kit lane's, the whole kit's own effects, a clip's or the song's) and what
/// plays there. Which sources hold a loaded file is read off the sound by the caller.
/// @throws std::logic_error when the pair is not coherent.
inline SettingContext context_of(Where where, Family family) {
	using Instrument = SettingContext::Instrument;
	SettingContext shown{};
	switch (where) {
	case Where::KIT_LANE:
		shown.instrument = Instrument::SoundDrum;
		break;
	case Where::MIDI_DRUM:
		shown.instrument = Instrument::MidiDrum;
		break;
	case Where::GATE_DRUM:
		shown.instrument = Instrument::GateDrum;
		break;
	case Where::KIT:
	case Where::KIT_GATE_ROW:
		shown.instrument = Instrument::Kit;
		break;
	case Where::MIDI_CLIP:
		shown.instrument = Instrument::Midi;
		break;
	case Where::CV_CLIP:
		shown.instrument = Instrument::Cv;
		break;
	case Where::AUDIO_CLIP:
		shown.instrument = Instrument::Audio;
		break;
	case Where::SONG:
		shown.instrument = Instrument::None;
		break;
	default:
		shown.instrument = Instrument::Synth;
		break;
	}
	switch (family) {
	case Family::SONG:
		shown.owner = Owner::Song;
		break;
	case Family::EFFECT:
		// A synth's or an audio track's effects are the track's; the whole kit's own are the kit's.
		shown.owner = where == Where::SONG                                    ? Owner::Song
		              : is_kit_lane(where)                                    ? Owner::KitLane
		              : (where == Where::KIT || where == Where::KIT_GATE_ROW) ? Owner::Kit
		                                                                      : Owner::Track;
		break;
	case Family::INSTRUMENT:
	case Family::SOUND_ROUTING:
	case Family::NOTE_ROW:
	case Family::ARP:
	case Family::ARP_HOST:
		// A kit row's own sound, routing, note row and arp are the lane's; a synth's sound and routing the track's; a
		// synth's arp and the whole kit's are the clip's.
		shown.owner = is_kit_lane(where)                                                ? Owner::KitLane
		              : family == Family::INSTRUMENT || family == Family::SOUND_ROUTING ? Owner::Track
		                                                                                : Owner::Clip;
		break;
	case Family::AUDIO_CLIP:
	case Family::CLIP_VALUES:
	case Family::CLIP:
		shown.owner = Owner::Clip;
		break;
	case Family::INSTRUMENT_DEVICE:
	case Family::AUDIO_INPUT:
	case Family::TRACK:
		shown.owner = Owner::Track;
		break;
	}
	shown.audio_inputs_present = AudioEngine::micPluggedIn || AudioEngine::lineInPluggedIn;
	if (!deluge::plugin::context_is_coherent(shown)) {
		throw std::logic_error("a setting context whose owner and instrument do not pair");
	}
	return shown;
}

inline std::span<const SettingInfo> table_of(Family family) {
	switch (family) {
	case Family::INSTRUMENT:
		return deluge::instruments::classic::kSettings;
	case Family::EFFECT:
		return deluge::effects::kEffectSettings;
	case Family::ARP:
		return deluge::plugin::kArpSettingRows;
	case Family::ARP_HOST:
		return deluge::plugin::kArpHostRows;
	case Family::AUDIO_CLIP:
		return deluge::project::table_of(deluge::project::SettingGroupId::AUDIO_CLIP);
	case Family::SONG:
		return deluge::project::table_of(deluge::project::SettingGroupId::SONG);
	case Family::CLIP_VALUES:
		return deluge::project::table_of(deluge::project::SettingGroupId::CLIP_VALUES);
	case Family::NOTE_ROW:
		return deluge::project::table_of(deluge::project::SettingGroupId::NOTE_ROW);
	case Family::CLIP:
		return deluge::project::table_of(deluge::project::SettingGroupId::CLIP);
	case Family::INSTRUMENT_DEVICE:
		return deluge::project::table_of(deluge::project::SettingGroupId::INSTRUMENT_DEVICE);
	case Family::AUDIO_INPUT:
		return deluge::project::table_of(deluge::project::SettingGroupId::AUDIO_INPUT);
	case Family::TRACK:
		return deluge::project::table_of(deluge::project::SettingGroupId::TRACK);
	case Family::SOUND_ROUTING:
		return deluge::project::table_of(deluge::project::SettingGroupId::SOUND_ROUTING);
	}
	return {};
}

/// @p value as the row stores it: a CHOICE's index, else the number.
inline std::optional<int32_t> stored_form(const SettingInfo& row, const Value& value) {
	const std::string text = value.str();
	if (row.kind == SettingKind::Choice) {
		for (size_t i = 0; i < row.choices.size(); ++i) {
			if (row.choices[i] == text) {
				return static_cast<int32_t>(i);
			}
		}
		return std::nullopt;
	}
	const std::optional<int64_t> n = deluge::plugin::whole_number(text);
	return n ? std::optional<int32_t>{static_cast<int32_t>(*n)} : std::nullopt;
}

/// An arp's stored value at @p path, read from the engine's arp as the record projects it.
inline std::optional<int32_t> arp_field(const ArpeggiatorSettings& arp, std::string_view path) {
	const std::string_view name = path.substr(std::string_view{"arpeggiator/"}.size());
	const auto sync_type_choice = [](SyncType type) {
		return type == SYNC_TYPE_TRIPLET ? 1 : type == SYNC_TYPE_DOTTED ? 2 : 0;
	};
	const std::pair<std::string_view, int64_t> fields[] = {
	    {"arpMode", std::to_underlying(arp.mode)},
	    {"octaveMode", std::to_underlying(arp.octaveMode)},
	    {"noteMode", std::to_underlying(arp.noteMode)},
	    {"mpeVelocity", std::to_underlying(arp.mpeVelocity)},
	    {"numOctaves", arp.numOctaves},
	    {"stepRepeat", arp.numStepRepeats},
	    {"chordType", arp.chordTypeIndex},
	    {"syncLevel", std::to_underlying(arp.syncLevel)},
	    {"syncType", sync_type_choice(arp.syncType)},
	    {"randomizerLock", arp.randomizerLock ? 1 : 0},
	    {"kitArp", arp.includeInKitArp ? 1 : 0},
	    {"preset", std::to_underlying(arp.preset)},
	    {"gate", arp.host_values[deluge::note_devices::arp::params::kGate]},
	    {"rate", arp.host_values[deluge::note_devices::arp::params::kRate]},
	    {"rhythm", static_cast<int32_t>(arp.host_values.unsigned_word(deluge::note_devices::arp::params::kRhythm))},
	    {"sequenceLength",
		 static_cast<int32_t>(arp.host_values.unsigned_word(deluge::note_devices::arp::params::kSequenceLength))},
	    {"chordPolyphony",
		 static_cast<int32_t>(arp.host_values.unsigned_word(deluge::note_devices::arp::params::kChordPolyphony))},
	    {"ratchetAmount",
		 static_cast<int32_t>(arp.host_values.unsigned_word(deluge::note_devices::arp::params::kRatchetAmount))},
	    {"noteProbability",
		 static_cast<int32_t>(arp.host_values.unsigned_word(deluge::note_devices::arp::params::kNoteProbability))},
	    {"bassProbability",
		 static_cast<int32_t>(arp.host_values.unsigned_word(deluge::note_devices::arp::params::kBassProbability))},
	    {"swapProbability",
		 static_cast<int32_t>(arp.host_values.unsigned_word(deluge::note_devices::arp::params::kSwapProbability))},
	    {"glideProbability",
		 static_cast<int32_t>(arp.host_values.unsigned_word(deluge::note_devices::arp::params::kGlideProbability))},
	    {"chordProbability",
		 static_cast<int32_t>(arp.host_values.unsigned_word(deluge::note_devices::arp::params::kChordProbability))},
	    {"ratchetProbability",
		 static_cast<int32_t>(arp.host_values.unsigned_word(deluge::note_devices::arp::params::kRatchetProbability))},
	    {"spreadVelocity",
		 static_cast<int32_t>(arp.host_values.unsigned_word(deluge::note_devices::arp::params::kSpreadVelocity))},
	    {"spreadGate",
		 static_cast<int32_t>(arp.host_values.unsigned_word(deluge::note_devices::arp::params::kSpreadGate))},
	    {"spreadOctave",
		 static_cast<int32_t>(arp.host_values.unsigned_word(deluge::note_devices::arp::params::kSpreadOctave))},
	};
	for (const auto& [field, value] : fields) {
		if (field == name) {
			return static_cast<int32_t>(value);
		}
	}
	return std::nullopt;
}

/// @p row's stored value on what @p ctx edits, or nothing where the row does not apply.
inline std::optional<int32_t> get_stored(Family family, const MenuContext& ctx, Where where, const SettingInfo& row) {
	std::optional<Value> value;
	switch (family) {
	case Family::INSTRUMENT:
		value = deluge::instruments::classic::setting_value(spec::menu_engine(ctx, song_of(where)).sound->state(),
		                                                    row.path);
		break;
	case Family::EFFECT:
		value = deluge::effects::effect_setting_value(
		    deluge::model::effects_owner_of(deluge::ui::scenes::spec::menu_engine(ctx, song_of(where)).mod)->effects(),
		    row.path);
		break;
	case Family::ARP:
	case Family::ARP_HOST:
		return arp_field(*spec::menu_engine(ctx, song_of(where)).arp, row.path);
	case Family::AUDIO_CLIP: {
		AudioClipRig& a = audio_clip();
		const auto address = deluge::bridge::audioClipAddressOf(*a.song.clip, *a.song.song);
		if (!address) {
			return std::nullopt;
		}
		value = deluge::project::read_setting(a.song.song->project,
		                                      {deluge::project::SettingGroupId::AUDIO_CLIP, *address}, row.path);
		break;
	}
	case Family::SONG:
		value = deluge::project::read_setting(
		    song_of(where).project, {deluge::project::SettingGroupId::SONG, deluge::project::SongAddress{}}, row.path);
		break;
	case Family::CLIP_VALUES: {
		Song& song = song_of(where);
		const auto address = deluge::bridge::clipAddressOf(
		    *static_cast<InstrumentClip*>(spec::menu_engine(ctx, song_of(where)).clip), song);
		if (!address) {
			return std::nullopt;
		}
		value = deluge::project::read_setting(song.project, {deluge::project::SettingGroupId::CLIP_VALUES, *address},
		                                      row.path);
		break;
	}
	case Family::NOTE_ROW: {
		auto& clip = *static_cast<InstrumentClip*>(spec::menu_engine(ctx, song_of(where)).clip);
		NoteRow* note_row = clip.getNoteRowForDrum(kit_lane().drum);
		const auto address = deluge::bridge::noteRowAddressOf(*note_row, clip, song_of(where));
		if (!address) {
			return std::nullopt;
		}
		value = deluge::project::read_setting(song_of(where).project,
		                                      {deluge::project::SettingGroupId::NOTE_ROW, *address}, row.path);
		break;
	}
	case Family::CLIP: {
		const auto address =
		    deluge::bridge::clipAddressOf(*spec::menu_engine(ctx, song_of(where)).clip, song_of(where));
		if (!address) {
			return std::nullopt;
		}
		value = deluge::project::read_setting(song_of(where).project, {deluge::project::SettingGroupId::CLIP, *address},
		                                      row.path);
		break;
	}
	case Family::INSTRUMENT_DEVICE:
	case Family::AUDIO_INPUT:
	case Family::TRACK: {
		const auto address =
		    deluge::bridge::trackAddressOf(*spec::menu_engine(ctx, song_of(where)).output, song_of(where));
		if (!address) {
			return std::nullopt;
		}
		const auto group = family == Family::TRACK         ? deluge::project::SettingGroupId::TRACK
		                   : family == Family::AUDIO_INPUT ? deluge::project::SettingGroupId::AUDIO_INPUT
		                                                   : deluge::project::SettingGroupId::INSTRUMENT_DEVICE;
		value = deluge::project::read_setting(song_of(where).project, {group, *address}, row.path);
		break;
	}
	case Family::SOUND_ROUTING:
		value =
		    deluge::project::read_routing_setting(spec::menu_engine(ctx, song_of(where)).sound->routing(), row.path);
		break;
	}
	if (!value) {
		return std::nullopt;
	}
	return stored_form(row, *value);
}

// ---------------------------------------------------------------------------------------------
// The cases.

/// One row and where it is shown.
struct Case {
	std::string_view path;
	Family family;
	Where where{Where::SYNTH};
	int8_t source{0}; ///< the oscillator the item edits
};

/// The table a @p family row's conditions read: an arp's host rows read its setting rows too.
inline std::span<const SettingInfo> condition_table_of(Family family) {
	return family == Family::ARP || family == Family::ARP_HOST ? deluge::plugin::kArpRows : table_of(family);
}

/// The owner @p ctx edits, read by path as a firmware reader reads it: the value the owner holds whether or not the
/// row applies (a sound's oscillator type in FM included), through the spec's own read path for the family. A path
/// the family's table does not hold is recorded, and `applicable` fails on it rather than reading 0.
struct SpecReader {
	const MenuContext& ctx;
	Where where;
	Family family{Family::INSTRUMENT};
	mutable std::vector<std::string> unknown{};

	[[nodiscard]] deluge::plugin::SettingReader reader() const {
		return {.read = [](const void* self, std::string_view path) -> std::optional<int32_t> {
			        const auto& owner = *static_cast<const SpecReader*>(self);
			        const SettingInfo* row = deluge::plugin::find_setting(condition_table_of(owner.family), path);
			        if (row == nullptr) {
				        owner.unknown.emplace_back(path);
				        return std::nullopt;
			        }
			        switch (owner.family) {
			        case Family::INSTRUMENT: {
				        const std::optional<int32_t> held = deluge::instruments::classic::held_setting(
				            spec::menu_engine(owner.ctx, song_of(owner.where)).sound->state(), path);
				        if (!held) {
					        owner.unknown.emplace_back(path);
				        }
				        return held;
			        }
			        case Family::ARP:
			        case Family::ARP_HOST:
				        return arp_field(*spec::menu_engine(owner.ctx, song_of(owner.where)).arp, path);
			        default:
				        return get_stored(owner.family, owner.ctx, owner.where, *row);
			        }
		        },
		        .self = this};
	}
};

/// The choices of @p row that apply in @p shown on the owner @p ctx edits, in order, through the engine's own position
/// helpers. Throws where a condition read a path the owner does not hold, or a position does not round-trip.
inline std::vector<int32_t> applicable(const SettingInfo& row, const SettingContext& shown, const MenuContext& ctx,
                                       Where where) {
	if (!deluge::plugin::context_is_coherent(shown)) {
		throw std::logic_error(std::string{row.path} + ": a setting context whose owner and instrument do not pair");
	}
	const SpecReader owner{ctx, where};
	const deluge::plugin::SettingReader reader = owner.reader();
	std::vector<int32_t> out;
	const int32_t count = deluge::plugin::applicable_choice_count(row, shown, reader);
	for (int32_t position = 0; position < count; ++position) {
		const std::optional<int32_t> stored = deluge::plugin::choice_at_position(row, shown, reader, position);
		if (!stored || deluge::plugin::choice_position(row, shown, reader, *stored) != position) {
			throw std::runtime_error(std::string{row.path} + ": choice position " + std::to_string(position)
			                         + " does not round-trip");
		}
		out.push_back(*stored);
	}
	if (!owner.unknown.empty()) {
		throw std::runtime_error(std::string{row.path} + " reads " + owner.unknown.front()
		                         + ", which its owner does not hold");
	}
	return out;
}

/// The same, on the owner @p where names, set up as `enter` leaves it.
inline std::vector<int32_t> applicable(const SettingInfo& row, Where where, Family family) {
	return applicable(row, context_of(where, family), enter(where), where);
}

inline std::string list_of(const std::vector<int32_t>& choices) {
	std::string out;
	for (int32_t choice : choices) {
		out += std::to_string(choice) + ",";
	}
	return out;
}

// ---------------------------------------------------------------------------------------------
// The host's names for a row.

using deluge::project::SettingGroupId;
using deluge::ui::scenes::services::NamesOwner;
using deluge::ui::scenes::services::SettingNames;
namespace plugin = deluge::plugin;

/// @brief The owners whose table a family's rows are in.
inline std::vector<NamesOwner> owners_of(Family family) {
	switch (family) {
	case Family::INSTRUMENT:
		return {plugin::kDelugeInstrument};
	case Family::EFFECT:
		return {plugin::kDelugeInstrument, plugin::kGlobalEffectable};
	case Family::ARP:
		return {plugin::kDelugeInstrument, SettingGroupId::CLIP_ARP, SettingGroupId::LANE_ARP};
	case Family::ARP_HOST:
		return {SettingGroupId::CLIP_ARP, SettingGroupId::LANE_ARP};
	case Family::AUDIO_CLIP:
		return {SettingGroupId::AUDIO_CLIP};
	case Family::SONG:
		return {SettingGroupId::SONG};
	case Family::CLIP_VALUES:
		return {SettingGroupId::CLIP_VALUES};
	case Family::NOTE_ROW:
		return {SettingGroupId::NOTE_ROW};
	case Family::CLIP:
		return {SettingGroupId::CLIP};
	case Family::INSTRUMENT_DEVICE:
		return {SettingGroupId::INSTRUMENT_DEVICE};
	case Family::AUDIO_INPUT:
		return {SettingGroupId::AUDIO_INPUT};
	case Family::TRACK:
		return {SettingGroupId::TRACK};
	case Family::SOUND_ROUTING:
		return {SettingGroupId::SOUND_ROUTING};
	}
	return {};
}

inline std::string text_string(deluge::ui::l10n::TextId id) {
	return std::string{deluge::ui::l10n::text(id)};
}

// ---------------------------------------------------------------------------------------------
// Each family's cases.

inline const std::vector<Case>& voice_cases() {
	static const std::vector<Case> cases{
	    {.path = "polyphonic", .family = Family::INSTRUMENT},
	    {.path = "polyphonic", .family = Family::INSTRUMENT, .where = Where::KIT_LANE},
	    {.path = "voicePriority", .family = Family::INSTRUMENT},
	    {.path = "maxVoices", .family = Family::INSTRUMENT},
	    {.path = "sideChainSend", .family = Family::SOUND_ROUTING, .where = Where::KIT_LANE},
	    {.path = "mode", .family = Family::INSTRUMENT},
	    {.path = "transpose", .family = Family::INSTRUMENT},
	};
	return cases;
}

inline const std::vector<Case>& oscillator_cases() {
	static const std::vector<Case> cases{
	    {.path = "osc1/type", .family = Family::INSTRUMENT},
	    {.path = "osc2/type", .family = Family::INSTRUMENT, .source = 1},
	    {.path = "osc1/type", .family = Family::INSTRUMENT, .where = Where::SYNTH_RINGMOD},
	    {.path = "osc1/type", .family = Family::INSTRUMENT, .where = Where::KIT_LANE},
	    {.path = "osc1/transpose", .family = Family::INSTRUMENT},
	    {.path = "osc2/transpose", .family = Family::INSTRUMENT, .source = 1},
	    {.path = "osc1/retrigPhase", .family = Family::INSTRUMENT},
	    {.path = "osc2/retrigPhase", .family = Family::INSTRUMENT, .source = 1},
	    {.path = "osc1/loopMode", .family = Family::INSTRUMENT, .where = Where::SYNTH_SAMPLE},
	    {.path = "osc2/loopMode", .family = Family::INSTRUMENT, .where = Where::SYNTH_SAMPLE, .source = 1},
	    {.path = "osc1/reversed", .family = Family::INSTRUMENT, .where = Where::SYNTH_SAMPLE},
	    {.path = "osc2/reversed", .family = Family::INSTRUMENT, .where = Where::SYNTH_SAMPLE, .source = 1},
	    {.path = "osc1/timeStretchEnable", .family = Family::INSTRUMENT, .where = Where::SYNTH_SAMPLE},
	    {.path = "osc2/timeStretchEnable", .family = Family::INSTRUMENT, .where = Where::SYNTH_SAMPLE, .source = 1},
	    {.path = "osc1/timeStretchAmount", .family = Family::INSTRUMENT, .where = Where::SYNTH_SAMPLE},
	    {.path = "osc2/timeStretchAmount", .family = Family::INSTRUMENT, .where = Where::SYNTH_SAMPLE, .source = 1},
	    {.path = "osc1/linearInterpolation", .family = Family::INSTRUMENT, .where = Where::SYNTH_SAMPLE},
	    {.path = "osc2/linearInterpolation", .family = Family::INSTRUMENT, .where = Where::SYNTH_SAMPLE, .source = 1},
	    {.path = "osc2/oscillatorSync", .family = Family::INSTRUMENT},
	};
	return cases;
}

inline const std::vector<Case>& lfo_and_modulator_cases() {
	static const std::vector<Case> cases{
	    {.path = "lfo1/type", .family = Family::INSTRUMENT},
	    {.path = "lfo2/type", .family = Family::INSTRUMENT},
	    {.path = "lfo3/type", .family = Family::INSTRUMENT},
	    {.path = "lfo4/type", .family = Family::INSTRUMENT},
	    {.path = "lfo1/syncLevel", .family = Family::INSTRUMENT},
	    {.path = "lfo2/syncLevel", .family = Family::INSTRUMENT},
	    {.path = "lfo3/syncLevel", .family = Family::INSTRUMENT},
	    {.path = "lfo4/syncLevel", .family = Family::INSTRUMENT},
	    {.path = "envelope1Settings/mode", .family = Family::INSTRUMENT},
	    {.path = "envelope1Settings/curve", .family = Family::INSTRUMENT},
	    {.path = "envelope1Settings/follow", .family = Family::INSTRUMENT},
	    {.path = "envelope2Settings/mode", .family = Family::INSTRUMENT},
	    {.path = "envelope2Settings/curve", .family = Family::INSTRUMENT},
	    {.path = "envelope2Settings/follow", .family = Family::INSTRUMENT},
	    {.path = "envelope3Settings/mode", .family = Family::INSTRUMENT},
	    {.path = "envelope3Settings/curve", .family = Family::INSTRUMENT},
	    {.path = "envelope3Settings/follow", .family = Family::INSTRUMENT},
	    {.path = "envelope4Settings/mode", .family = Family::INSTRUMENT},
	    {.path = "envelope4Settings/curve", .family = Family::INSTRUMENT},
	    {.path = "envelope4Settings/follow", .family = Family::INSTRUMENT},
	    {.path = "modulator1/transpose", .family = Family::INSTRUMENT, .where = Where::SYNTH_FM},
	    {.path = "modulator2/transpose", .family = Family::INSTRUMENT, .where = Where::SYNTH_FM, .source = 1},
	    {.path = "modulator1/retrigPhase", .family = Family::INSTRUMENT, .where = Where::SYNTH_FM},
	    {.path = "modulator2/retrigPhase", .family = Family::INSTRUMENT, .where = Where::SYNTH_FM, .source = 1},
	    {.path = "modulator2/toModulator1", .family = Family::INSTRUMENT, .where = Where::SYNTH_FM},
	};
	return cases;
}

inline const std::vector<Case>& unison_and_midi_cases() {
	static const std::vector<Case> cases{
	    {.path = "unison/num", .family = Family::INSTRUMENT},
	    {.path = "unison/detune", .family = Family::INSTRUMENT},
	    {.path = "unison/spread", .family = Family::INSTRUMENT},
	    {.path = "midiOutput/channel", .family = Family::SOUND_ROUTING},
	    {.path = "midiOutput/noteForDrum", .family = Family::SOUND_ROUTING, .where = Where::KIT_LANE},
	};
	return cases;
}

inline const std::vector<Case>& effect_cases() {
	static const std::vector<Case> cases{
	    {.path = "modFXType", .family = Family::EFFECT},
	    {.path = "lpfMode", .family = Family::EFFECT},
	    {.path = "hpfMode", .family = Family::EFFECT},
	    {.path = "filterRoute", .family = Family::EFFECT},
	    {.path = "clippingAmount", .family = Family::EFFECT},
	    {.path = "delay/pingPong", .family = Family::EFFECT},
	    {.path = "delay/type", .family = Family::EFFECT},
	    {.path = "delay/syncLevel", .family = Family::EFFECT},
	    {.path = "sidechain/attack", .family = Family::EFFECT},
	    {.path = "sidechain/release", .family = Family::EFFECT},
	    {.path = "sidechain/syncLevel", .family = Family::EFFECT},
	    {.path = "audioCompressor/attack", .family = Family::EFFECT},
	    {.path = "audioCompressor/release", .family = Family::EFFECT},
	    {.path = "audioCompressor/ratio", .family = Family::EFFECT},
	    {.path = "audioCompressor/compHPF", .family = Family::EFFECT},
	    {.path = "audioCompressor/compBlend", .family = Family::EFFECT},
	    {.path = "stutter/quantized", .family = Family::EFFECT},
	};
	return cases;
}

inline const std::vector<Case>& arp_cases() {
	static const std::vector<Case> cases{
	    {.path = "arpeggiator/arpMode", .family = Family::ARP},
	    {.path = "arpeggiator/octaveMode", .family = Family::ARP},
	    {.path = "arpeggiator/noteMode", .family = Family::ARP},
	    {.path = "arpeggiator/noteMode", .family = Family::ARP, .where = Where::KIT_LANE},
	    {.path = "arpeggiator/mpeVelocity", .family = Family::ARP},
	    {.path = "arpeggiator/numOctaves", .family = Family::ARP},
	    {.path = "arpeggiator/stepRepeat", .family = Family::ARP},
	    {.path = "arpeggiator/chordType", .family = Family::ARP, .where = Where::KIT_LANE},
	    {.path = "arpeggiator/syncLevel", .family = Family::ARP},
	    {.path = "arpeggiator/randomizerLock", .family = Family::ARP},
	    {.path = "arpeggiator/kitArp", .family = Family::ARP, .where = Where::KIT_LANE},
	    {.path = "arpeggiator/preset", .family = Family::ARP},
	};
	return cases;
}

inline const std::vector<Case>& arp_host_cases() {
	static const std::vector<Case> cases = [] {
		static constexpr std::string_view paths[] = {
		    "arpeggiator/gate",
		    "arpeggiator/rate",
		    "arpeggiator/rhythm",
		    "arpeggiator/sequenceLength",
		    "arpeggiator/chordPolyphony",
		    "arpeggiator/ratchetAmount",
		    "arpeggiator/noteProbability",
		    "arpeggiator/bassProbability",
		    "arpeggiator/swapProbability",
		    "arpeggiator/glideProbability",
		    "arpeggiator/chordProbability",
		    "arpeggiator/ratchetProbability",
		    "arpeggiator/spreadVelocity",
		    "arpeggiator/spreadGate",
		    "arpeggiator/spreadOctave",
		};
		std::vector<Case> out;
		for (const std::string_view path : paths) {
			out.push_back({.path = path, .family = Family::ARP_HOST, .where = Where::MIDI_CLIP});
		}
		return out;
	}();
	return cases;
}

inline const std::vector<Case>& model_cases() {
	static const std::vector<Case> cases{
	    {.path = "cv2Source", .family = Family::INSTRUMENT_DEVICE, .where = Where::CV_CLIP},
	    {.path = "transpose", .family = Family::AUDIO_CLIP, .where = Where::AUDIO_CLIP},
	    {.path = "linearInterpolation", .family = Family::AUDIO_CLIP, .where = Where::AUDIO_CLIP},
	    {.path = "reverb/roomSize", .family = Family::SONG, .where = Where::SONG},
	    {.path = "reverb/dampening", .family = Family::SONG, .where = Where::SONG},
	    {.path = "reverb/width", .family = Family::SONG, .where = Where::SONG},
	    {.path = "reverb/hpf", .family = Family::SONG, .where = Where::SONG},
	    {.path = "reverb/lpf", .family = Family::SONG, .where = Where::SONG},
	    {.path = "reverb/pan", .family = Family::SONG, .where = Where::SONG},
	    {.path = "reverb/model", .family = Family::SONG, .where = Where::SONG},
	    {.path = "reverb/compressor/shape", .family = Family::SONG, .where = Where::SONG},
	    {.path = "swingInterval", .family = Family::SONG, .where = Where::SONG},
	    {.path = "priority", .family = Family::AUDIO_CLIP, .where = Where::AUDIO_CLIP},
	    {.path = "reversed", .family = Family::AUDIO_CLIP, .where = Where::AUDIO_CLIP},
	    {.path = "pitchSpeedIndependent", .family = Family::AUDIO_CLIP, .where = Where::AUDIO_CLIP},
	    {.path = "attack", .family = Family::AUDIO_CLIP, .where = Where::AUDIO_CLIP},
	    {.path = "midiBank", .family = Family::CLIP_VALUES, .where = Where::MIDI_CLIP},
	    {.path = "midiSub", .family = Family::CLIP_VALUES, .where = Where::MIDI_CLIP},
	    {.path = "midiPGM", .family = Family::CLIP_VALUES, .where = Where::MIDI_CLIP},
	    {.path = "bendRange", .family = Family::CLIP_VALUES},
	    {.path = "bendRangeMPE", .family = Family::CLIP_VALUES},
	    {.path = "reverb/compressor/attack", .family = Family::SONG, .where = Where::SONG},
	    {.path = "reverb/compressor/release", .family = Family::SONG, .where = Where::SONG},
	};
	return cases;
}

// ---------------------------------------------------------------------------------------------
// The named skips: rows with a menu but no single legacy item of their own, and why.

/// The owners of the skipped rows: a skip names the tables it is a row of.
inline constexpr NamesOwner kInstrumentOwner[] = {plugin::kDelugeInstrument};
inline constexpr NamesOwner kEffectOwners[] = {plugin::kDelugeInstrument, plugin::kGlobalEffectable};
inline constexpr NamesOwner kArpOwners[] = {plugin::kDelugeInstrument, SettingGroupId::CLIP_ARP,
                                            SettingGroupId::LANE_ARP};
inline constexpr NamesOwner kHostArpOwners[] = {SettingGroupId::CLIP_ARP, SettingGroupId::LANE_ARP};
inline constexpr NamesOwner kSongOwner[] = {SettingGroupId::SONG};
inline constexpr NamesOwner kAudioClipOwner[] = {SettingGroupId::AUDIO_CLIP};

struct Skip {
	std::span<const NamesOwner> owners; ///< the owners whose table holds the row
	std::string_view path;
	std::string_view reason;
};

inline constexpr Skip kSkips[] = {
    {kInstrumentOwner, "cents", "the master transpose's partner: shown only within `transpose`'s menu value"},
    {kAudioClipOwner, "cents", "the audio clip transpose's partner: shown only within `transpose`'s menu value"},
    {kInstrumentOwner, "osc1/cents", "osc 1 transpose's partner: shown only within its menu value"},
    {kInstrumentOwner, "dx7/cents", "the DX7 transpose's partner: shown only within its menu value"},
    {kInstrumentOwner, "osc2/cents", "osc 2 transpose's partner: shown only within its menu value"},
    {kInstrumentOwner, "modulator1/cents", "modulator 1 transpose's partner: shown only within its menu value"},
    {kInstrumentOwner, "modulator2/cents", "modulator 2 transpose's partner: shown only within its menu value"},
    {kInstrumentOwner, "lfo1/syncType", "LFO 1 sync's partner: shown only within its combined sync menu"},
    {kInstrumentOwner, "lfo2/syncType", "LFO 2 sync's partner: shown only within its combined sync menu"},
    {kInstrumentOwner, "lfo3/syncType", "LFO 3 sync's partner: shown only within its combined sync menu"},
    {kInstrumentOwner, "lfo4/syncType", "LFO 4 sync's partner: shown only within its combined sync menu"},
    {kEffectOwners, "delay/syncType", "the delay sync's partner: shown only within its combined sync menu"},
    {kEffectOwners, "sidechain/syncType", "the sidechain sync's partner: shown only within its combined sync menu"},
    {kArpOwners, "arpeggiator/syncType", "the arp sync's partner: shown only within its combined sync menu"},
    {kInstrumentOwner, "osc1/sampleRanges", "structured: the sample browser and range editors, no value menu"},
    {kInstrumentOwner, "osc2/sampleRanges", "structured: the sample browser and range editors, no value menu"},
    {kInstrumentOwner, "osc1/wavetableRanges", "structured: the wavetable browser, no value menu"},
    {kInstrumentOwner, "osc2/wavetableRanges", "structured: the wavetable browser, no value menu"},
    {kInstrumentOwner, "osc1/fileName", "structured: the sample browser, no value menu"},
    {kInstrumentOwner, "osc2/fileName", "structured: the sample browser, no value menu"},
    {kInstrumentOwner, "osc1/zone", "structured: the sample marker editor, no value menu"},
    {kInstrumentOwner, "osc2/zone", "structured: the sample marker editor, no value menu"},
    {kEffectOwners, "stutter/reverse",
	 "one of three rows `stutter::StutterDirection` shows as one list (with pingPong, useSongStutter)"},
    {kEffectOwners, "stutter/pingPong",
	 "one of three rows `stutter::StutterDirection` shows as one list (with reverse, useSongStutter)"},
    {kEffectOwners, "stutter/useSongStutter",
	 "one of three rows `stutter::StutterDirection` shows as one list (with reverse, pingPong); its first entry "
	 "appears only off the song"},
    {kEffectOwners, "audioCompressor/thresh",
	 "no menu item: a sound's threshold is a param; the knob gesture writes the setting"},
    {kHostArpOwners, "arpeggiator/reverseProbability",
	 "no MIDI or CV item: the reverse probability is a param-only menu"},
    {kSongOwner, "reverb/compressor/syncLevel",
	 "its menu shows one value over this level and the engine's own sync type, which no row of the song holds"},
    {kSongOwner, "reverb/compressor/volume", "a named exception: menu -1..50 truncates (stored / 21474836)"},
    {kSongOwner, "syncScalingClip", "no menu: the clip whose length scales the tempo, set by a gesture"},
    {kSongOwner, "scales/disabled/", "every preset scale's row: one active-scales menu shows them all"},
    {kAudioClipOwner, "startSamplePos", "the sample marker editor, no value menu"},
    {kAudioClipOwner, "endSamplePos", "the sample marker editor, no value menu"},
    {kAudioClipOwner, "overdubsShouldCloneAudioTrack", "no menu: a recording gesture sets it"},
};

/// Whether @p path is a named skip of @p owner's table; a skip ending in '/' names every path under it.
inline bool skipped(const NamesOwner& owner, std::string_view path) {
	for (const Skip& skip : kSkips) {
		const bool path_matches = skip.path == path || (skip.path.ends_with('/') && path.starts_with(skip.path));
		if (path_matches && std::ranges::find(skip.owners, owner) != skip.owners.end()) {
			return true;
		}
	}
	return false;
}

/// The rows of the clip, note row, MIDI device and audio input groups.
inline const std::vector<Case>& group_cases() {
	static const std::vector<Case> cases{
	    {.path = "sequenceDirection", .family = Family::CLIP},
	    {.path = "sequenceDirection", .family = Family::NOTE_ROW, .where = Where::KIT_LANE},
	    {.path = "bendRange", .family = Family::NOTE_ROW, .where = Where::KIT_LANE},
	    {.path = "outputMpeY", .family = Family::INSTRUMENT_DEVICE, .where = Where::MIDI_CLIP},
	    {.path = "collapseAftertouch", .family = Family::INSTRUMENT_DEVICE, .where = Where::MIDI_CLIP},
	    {.path = "collapseMpe", .family = Family::INSTRUMENT_DEVICE, .where = Where::MIDI_CLIP},
	    {.path = "hideUnlabeledCC", .family = Family::INSTRUMENT_DEVICE, .where = Where::MIDI_CLIP},
	    {.path = "deviceDefinitionFileName", .family = Family::INSTRUMENT_DEVICE, .where = Where::MIDI_CLIP},
	    {.path = "mode", .family = Family::AUDIO_INPUT, .where = Where::AUDIO_CLIP},
	    {.path = "inputChannel", .family = Family::AUDIO_INPUT, .where = Where::AUDIO_CLIP},
	    {.path = "outputRecordingFrom", .family = Family::AUDIO_INPUT, .where = Where::AUDIO_CLIP},
	};
	return cases;
}

/// Every case of the engine and model families.
inline std::vector<const Case*> all_cases() {
	std::vector<const Case*> out;
	for (const auto* family :
	     {&voice_cases(), &oscillator_cases(), &lfo_and_modulator_cases(), &unison_and_midi_cases(), &effect_cases(),
	      &arp_cases(), &arp_host_cases(), &model_cases()}) {
		for (const Case& c : *family) {
			out.push_back(&c);
		}
	}
	return out;
}

/// The rows `main` had no item for: the DX7's own, OSC1's columns in DX7 mode (`nodes/sound_dx7.h`), and the track
/// link.
inline const std::vector<Case>& port_cases() {
	static const std::vector<Case> cases{
	    {.path = "dx7/transpose", .family = Family::INSTRUMENT, .where = Where::SYNTH_DX7},
	    {.path = "dx7/retrigPhase", .family = Family::INSTRUMENT, .where = Where::SYNTH_DX7},
	    {.path = "trackLink", .family = Family::TRACK, .where = Where::SYNTH},
	};
	return cases;
}

/// Every case, the groups' and the port's own included.
inline std::vector<const Case*> all_name_cases() {
	std::vector<const Case*> out = all_cases();
	for (const auto* family : {&group_cases(), &port_cases()}) {
		for (const Case& c : *family) {
			out.push_back(&c);
		}
	}
	return out;
}

} // namespace descriptor_cases

using namespace descriptor_cases;
