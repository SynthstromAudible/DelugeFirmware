/// @file
/// @brief The live-note entry (`model/instrument/live_note.h`): a note from a pad sounds and records as a note from
/// MIDI
///        input does, because both go through it.
///
/// Each example plays the same note twice on a fresh song: once as MIDI input delivers it (`receivedNote`,
/// `receivedNoteForDrum`, matched to the instrument's channel) and once into the entry directly, and requires the same
/// note log: what the instrument sounds, what the clip records, what it keeps as an early note. The recording state is
/// set on the playback handler as a running song with RECORD on would have it.

#include "definitions_cxx.hpp"
#include "model/note/note.h"
#include "support/held_gestures.h"
#include "support/midi_live_group.h"
#include "support/row_playing.h"
#include "support/song_fixture.h"

#include "io/midi/midi_device_manager.h"
#include "io/midi/midi_engine.h"
#include "model/clip/instrument_clip.h"
#include "model/drum/drum.h"
#include "model/instrument/kit.h"
#include "model/instrument/live_note.h"
#include "model/instrument/melodic_instrument.h"
#include "model/model_stack.h"
#include "model/note/note_row.h"
#include "model/song/song.h"
#include "playback/playback_handler.h"
#include "processing/sound/sound_drum.h"

#include <cstddef>
#include <cstdint>
#include <format>
#include <string>
#include <utility>

#include "cppspec.hpp"
#include "support/spec_main.h"
import deluge.ui.shell.gesture;

namespace spec = deluge::ui::scenes::spec;
namespace live = deluge::model::live_note;

namespace {

/// @brief How a note reaches the instrument.
enum class Path : uint8_t { Midi, Entry };

/// @brief The song state a case sets up before its note.
struct Setup {
	bool kit = false;
	bool record = false;    ///< the song recording (NORMAL), the clip armed and active
	bool count_in = false;  ///< in the count-in's last moment
	bool sequenced = false; ///< the note's row is playing its sequence
};

/// @brief The playback handler and UI mode as a case finds them, restored at its end.
struct PlaybackState {
	int32_t playback_state = playbackHandler.playbackState;
	RecordingMode recording = playbackHandler.recording;
	const deluge::ui::shell::Gestures ui_mode = deluge::ui::scenes::spec::staged();
	int32_t ticks_left_in_count_in = playbackHandler.ticksLeftInCountIn;
	~PlaybackState() {
		playbackHandler.ticksLeftInCountIn = ticks_left_in_count_in;
		playbackHandler.playbackState = playback_state;
		playbackHandler.recording = recording;
		deluge::ui::scenes::spec::stage(ui_mode);
	}
};

constexpr int32_t kNote = 60;
constexpr int32_t kVelocity = 90;

/// @brief The note log after one case: sounding, early notes, recorded notes (row by note code or drum index).
std::string note_log(spec::SongFixture& f) {
	std::string out = "sounding=";
	if (f.instrument->type == OutputType::KIT) {
		for (size_t i = 0; i < f.clip->noteRows.size(); ++i) {
			const Drum* drum = f.clip->noteRows[i].drum;
			if (drum != nullptr && drum->auditioned) {
				out += std::format("d{} ", i);
			}
			if (drum != nullptr && drum->earlyNoteVelocity != 0) {
				out += std::format("early-d{}:{} ", i, drum->earlyNoteVelocity);
			}
		}
	}
	else {
		auto& m = *static_cast<MelodicInstrument*>(f.instrument);
		for (const auto& [note, info] : m.notesAuditioned) {
			out += std::format("{}:{} ", note, info.velocity);
		}
		for (const auto& [note, info] : m.earlyNotes) {
			out += std::format("early{}:{} ", note, info.velocity);
		}
	}
	out += "recorded=";
	for (size_t i = 0; i < f.clip->noteRows.size(); ++i) {
		const NoteRow& row = f.clip->noteRows[i];
		for (const Note& note : row.notes()) {
			out += std::format("[{} {}+{}v{}]",
			                   f.instrument->type == OutputType::KIT ? static_cast<int32_t>(i) : row.getNoteCode(),
			                   note.pos, note.length, note.velocity);
		}
	}
	return out;
}

/// @brief A fresh song as @p s asks, its clip active on its instrument.
spec::SongFixture fresh(const Setup& s) {
	spec::SongFixture f = s.kit ? spec::make_kit_song() : spec::make_synth_song();
	if (s.kit) {
		(void)spec::add_drum<SoundDrum>(f);
	}
	spec::make_current(f.song);
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
	(void)f.instrument->setActiveClip(setupModelStackWithTimelineCounter(memory, f.song, f.clip), PgmChangeSend::NEVER);
	f.clip->armedForRecording = true;
	if (s.sequenced) {
		alignas(ModelStackWithAutoParam) char row_memory[MODEL_STACK_MAX_SIZE];
		ModelStackWithTimelineCounter* stack = setupModelStackWithTimelineCounter(row_memory, f.song, f.clip);
		NoteRow* row = s.kit ? &f.clip->noteRows[0] : f.clip->getOrCreateNoteRowForYNote(kNote, stack)->getNoteRow();
		deluge::ui::scenes::spec::row_playing::player_of(*f.clip, *row).set_sounding(true);
	}
	return f;
}

/// @brief Play the note on and off through @p path, with @p s's recording state, logging after the on and the off.
std::pair<std::string, std::string> play(const Setup& s, Path path) {
	PlaybackState saved;
	spec::SongFixture f = fresh(s);
	playbackHandler.recording = s.record ? RecordingMode::NORMAL : RecordingMode::OFF;
	// Playback's own count-in; no UI mode stands for it.
	playbackHandler.ticksLeftInCountIn = s.count_in ? 96 : 0;
	deluge::ui::scenes::spec::stage({});
	const bool record = s.record;

	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
	ModelStackWithTimelineCounter* stack = setupModelStackWithTimelineCounter(memory, f.song, f.clip);
	deluge::midi::Device& cable = MIDIDeviceManager::dinMIDIPorts;
	bool thru = false;
	if (s.kit) {
		auto& kit = *static_cast<Kit*>(f.instrument);
		Drum& drum = *f.clip->noteRows[0].drum;
		if (path == Path::Midi) {
			kit.receivedNoteForDrum(stack, deluge::test::group_of(cable), true, 0, kNote, kVelocity, record, &thru,
			                        &drum);
		}
		else {
			(void)live::drum_on(*stack, kit, drum,
			                    live::NoteOn{.velocity = kVelocity, .midi_channel = 0, .in_count_in = s.count_in},
			                    record);
		}
		std::string after_on = note_log(f);
		ModelStackWithTimelineCounter* off_stack = setupModelStackWithTimelineCounter(memory, f.song, f.clip);
		if (path == Path::Midi) {
			kit.receivedNoteForDrum(off_stack, deluge::test::group_of(cable), false, 0, kNote, kDefaultLiftValue,
			                        record, &thru, &drum);
		}
		else {
			live::drum_off(*off_stack, kit, drum, kDefaultLiftValue, record);
		}
		return {after_on, note_log(f)};
	}
	auto& m = *static_cast<MelodicInstrument*>(f.instrument);
	if (path == Path::Midi) {
		m.receivedNote(stack, deluge::test::group_of(cable), true, 0, MIDIMatchType::CHANNEL, kNote, kVelocity, record,
		               &thru);
	}
	else {
		(void)live::melodic_on(*stack, m, kNote,
		                       live::NoteOn{.velocity = kVelocity, .midi_channel = 0, .in_count_in = s.count_in},
		                       record);
	}
	std::string after_on = note_log(f);
	ModelStackWithTimelineCounter* off_stack = setupModelStackWithTimelineCounter(memory, f.song, f.clip);
	if (path == Path::Midi) {
		m.receivedNote(off_stack, deluge::test::group_of(cable), false, 0, MIDIMatchType::CHANNEL, kNote,
		               kDefaultLiftValue, record, &thru);
	}
	else {
		live::melodic_off(*off_stack, m, kNote, kDefaultLiftValue, record);
	}
	return {after_on, note_log(f)};
}

} // namespace

// clang-format off
describe live_note("model::live_note, the one entry for pads and MIDI input", $ {
	it("sounds a melodic note and ends it, as MIDI input does (LN-MELODIC)", _ {
		const Setup s{};
		const auto midi = play(s, Path::Midi);
		const auto entry = play(s, Path::Entry);
		expect(entry.first).to_equal(midi.first);
		expect(entry.second).to_equal(midi.second);
		expect(entry.first).to_equal(std::format("sounding={}:{} recorded=", kNote, kVelocity));
		expect(entry.second).to_equal(std::string{"sounding=recorded="});
	});

	it("records a melodic note while the song records, as MIDI input does", _ {
		const Setup s{.record = true};
		const auto midi = play(s, Path::Midi);
		const auto entry = play(s, Path::Entry);
		expect(entry.first).to_equal(midi.first);
		expect(entry.second).to_equal(midi.second);
		expect(entry.second.find(std::format("[{} ", kNote)) != std::string::npos).to_equal(true);
	});

	it("keeps a note in the count-in's last moment as the recording's first (LN-COUNTIN)", _ {
		const Setup s{.record = true, .count_in = true};
		const auto midi = play(s, Path::Midi);
		const auto entry = play(s, Path::Entry);
		expect(entry.first).to_equal(midi.first);
		expect(entry.first.find(std::format("early{}:{}", kNote, kVelocity)) != std::string::npos).to_equal(true);
	});

	it("does not sound a row playing its sequence (LN-SEQUENCED)", _ {
		const Setup s{.sequenced = true};
		const auto midi = play(s, Path::Midi);
		const auto entry = play(s, Path::Entry);
		expect(entry.first).to_equal(midi.first);
		expect(entry.first).to_equal(std::string{"sounding=recorded="});
	});

	it("sounds a drum and ends it, as MIDI input does (LN-DRUM)", _ {
		const Setup s{.kit = true};
		const auto midi = play(s, Path::Midi);
		const auto entry = play(s, Path::Entry);
		expect(entry.first).to_equal(midi.first);
		expect(entry.second).to_equal(midi.second);
		expect(entry.first).to_equal(std::string{"sounding=d0 recorded="});
	});

	it("records a drum while the song records, and keeps one in the count-in", _ {
		for (const Setup s : {Setup{.kit = true, .record = true}, Setup{.kit = true, .record = true, .count_in = true}}) {
			const auto midi = play(s, Path::Midi);
			const auto entry = play(s, Path::Entry);
			expect(entry.first).to_equal(midi.first);
			expect(entry.second).to_equal(midi.second);
		}
	});

	it("does not sound a drum row playing its sequence", _ {
		const Setup s{.kit = true, .sequenced = true};
		const auto entry = play(s, Path::Entry);
		expect(entry.first).to_equal(play(s, Path::Midi).first);
		expect(entry.first).to_equal(std::string{"sounding=recorded="});
	});
});
// clang-format on

DELUGE_SPEC(live_note_spec, live_note)
