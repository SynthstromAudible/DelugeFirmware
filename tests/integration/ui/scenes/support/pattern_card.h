#pragma once

/// @file
/// @brief The pattern and MIDI device browsers' card: the patterns and definitions the specs browse, written in the
///        current format into `tests/fixtures/card-pattern.card`'s folders, and the notes they hold.
///
/// The melodic folder lists PAT000, PAT001, ZBROKEN, ZGROOVES (PAT002 inside); a kit's and a drum's folder one pattern
/// each; the definitions folder DEV000, DEV001, ZBROKEN.

#include "app/hosts.h"
#include "base/error.h"
#include "libdeluge/file_io.h"
#include "model/note/note.h"
#include "ports/view.h"
#include "project/note.h"
#include "support/root_view_is.h"
#include "support/song_fixture.h"

#include "io/file.hpp"
#include "model/clip/instrument_clip.h"
#include "model/instrument/midi_instrument.h"
#include "model/model_stack.h"
#include "model/note/note_row.h"
#include "model/song/song.h"
#include "ports/instrument_clip_view.h"
#include "ports/note_clipboard.h"
#include "processing/sound/sound_drum.h"
#include "storage/storage_manager.h"
#include "ui/scenes/root_kinds.h"

#include <cstdint>
#include <format>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace deluge::ui::scenes::spec {

inline constexpr std::string_view kMelodic = "PATTERNS/MELODIC";
inline constexpr std::string_view kKitPatterns = "PATTERNS/RHYTHMIC/KIT";
inline constexpr std::string_view kDrumPatterns = "PATTERNS/RHYTHMIC/DRUM";
inline constexpr std::string_view kDefinitions = "MIDI_DEVICES/DEFINITION";
/// The note the browsed clip holds before any paste, distinct from every pattern's.
inline constexpr int32_t kOwnNotePos = 12;

// --- notes --------------------------------------------------------------------------------------------

/// @brief Put a note of @p length at @p pos on the clip's row for @p y_note (a melodic clip).
inline void add_note(InstrumentClip* clip, int32_t y_note, int32_t pos, int32_t length) {
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
	ModelStackWithTimelineCounter* stack = setupModelStackWithTimelineCounter(memory, currentSong, clip);
	ModelStackWithNoteRow* with_row = clip->getOrCreateNoteRowForYNote(y_note, stack);
	NoteRow* const row = with_row->getNoteRow();
	const auto i = row->write_notes().insert_sorted(pos);
	if (!i.has_value()) {
		return;
	}
	row->write_notes()[*i] = deluge::project::new_note(row->notes()[*i].pos, length, static_cast<uint8_t>(64));
}

/// @brief Put a note of @p length at @p pos on @p drum's row.
inline void add_drum_note(InstrumentClip* clip, Drum* drum, int32_t pos, int32_t length) {
	int32_t index = 0;
	NoteRow* const row = clip->getNoteRowForDrum(drum, &index);
	const auto i = row->write_notes().insert_sorted(pos);
	if (!i.has_value()) {
		return;
	}
	row->write_notes()[*i] = deluge::project::new_note(row->notes()[*i].pos, length, static_cast<uint8_t>(64));
}

/// @brief Remove every note from @p clip, as the clip's CLEAR gesture does.
inline void clear_notes(InstrumentClip* clip) {
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
	ModelStackWithTimelineCounter* stack = setupModelStackWithTimelineCounter(memory, currentSong, clip);
	clip->clear(nullptr, stack, /*clearAutomation=*/false, /*clearSequenceAndMPE=*/true);
}

/// @return Every note of @p clip, `y:pos+len@vel`, in row order.
inline std::string notes_of(InstrumentClip* clip) {
	std::string out;
	for (NoteRow& row : clip->noteRows) {
		for (Note& note : row.write_notes()) {
			out += std::format("{}{}:{}+{}@{}", out.empty() ? "" : " ", row.y(), note.pos, note.length, note.velocity);
		}
	}
	return out.empty() ? "-" : out;
}

/// @brief The clip view's shown window written to @p w as a pattern file: its selected drum's row alone with
///        @p selected_drum_only.
inline void write_shown_pattern(Serializer& w, bool selected_drum_only) {
	(void)deluge::ports::write_pattern(w, deluge::ports::shown_clip_window(), selected_drum_only);
}

// --- the card -------------------------------------------------------------------------------------------

/// @brief Write the document @p body serialises as @p path, replacing one there.
inline void write_document(const std::string& path, const std::function<void(Serializer&)>& body) {
	(void)deluge::io::unlink(path);
	if (StorageManager::createXMLFile(path.c_str(), smSerializer, /*mayOverwrite=*/true, /*displayErrors=*/false)
	    != Error::NONE) {
		return;
	}
	body(GetSerializer());
	(void)GetSerializer().closeFileAfterWriting(path.c_str(), nullptr, nullptr);
}

/// @brief Remove every file in @p folder but the fixture card's own `ZBROKEN.XML`: what an earlier case saved, and
///        what the setup writes again.
inline void empty_folder(std::string_view folder) {
	std::vector<std::string> files;
	{
		auto dir = deluge::io::Directory::open(folder);
		if (!dir.has_value()) {
			return;
		}
		for (;;) {
			const auto entry = dir->read();
			if (!entry.has_value() || !entry->has_value()) {
				break;
			}
			const DelugeDirEntry& e = **entry;
			if (!e.is_directory && std::string_view{e.name} != "ZBROKEN.XML") {
				files.push_back(std::format("{}/{}", folder, e.name));
			}
		}
	}
	for (const std::string& f : files) {
		(void)deluge::io::unlink(f);
	}
}

/// @brief Write the patterns and definitions every case browses: three melodic patterns (one in a folder), a kit's
///        and a drum's, and two device definitions. Anything else a case left in their folders is removed first.
inline void write_card() {
	for (const std::string& folder :
	     {std::string{kMelodic}, std::format("{}/ZGROOVES", kMelodic), std::string{kKitPatterns},
	      std::string{kDrumPatterns}, std::string{kDefinitions}}) {
		empty_folder(folder);
	}
	Song* const saved = currentSong;
	std::optional<deluge::ports::view::RootKind> const saved_root = deluge::ui::scenes::spec::app_root_kind();
	{
		SongFixture synth = make_synth_song();
		make_current(synth.song);
		deluge::app::seat_root(deluge::ui::scenes::root_kind::kInstrumentClip);
		const auto pattern = [&](std::string_view dir, std::string_view name, int32_t pos) {
			clear_notes(synth.clip);
			add_note(synth.clip, 60, pos, 24);
			add_note(synth.clip, 64, pos + 48, 12);
			write_document(std::format("{}/{}.XML", dir, name), [](Serializer& w) { write_shown_pattern(w, false); });
		};
		pattern(kMelodic, "PAT000", 0);
		pattern(kMelodic, "PAT001", 24);
		pattern(std::format("{}/ZGROOVES", kMelodic), "PAT002", 72);
	}
	{
		SongFixture kit = make_kit_song();
		SoundDrum* const drum = add_drum<SoundDrum>(kit);
		make_current(kit.song);
		deluge::app::seat_root(deluge::ui::scenes::root_kind::kInstrumentClip);
		add_drum_note(kit.clip, drum, 0, 6);
		add_drum_note(kit.clip, drum, 48, 6);
		kit.clip->affectEntire = true;
		write_document(std::format("{}/KPAT000.XML", kKitPatterns),
		               [](Serializer& w) { write_shown_pattern(w, false); });
		kit.clip->affectEntire = false;
		write_document(std::format("{}/DPAT000.XML", kDrumPatterns),
		               [](Serializer& w) { write_shown_pattern(w, true); });
	}
	{
		SongFixture midi = make_midi_song();
		make_current(midi.song);
		auto* const instrument = static_cast<MIDIInstrument*>(midi.instrument);
		for (std::string_view name : {"DEV000", "DEV001"}) {
			write_document(std::format("{}/{}.XML", kDefinitions, name),
			               [&](Serializer& w) { instrument->writeDeviceDefinitionFile(w, false); });
		}
	}
	make_current(saved);
	if (saved_root) {
		deluge::app::seat_root(*saved_root);
	}
}

} // namespace deluge::ui::scenes::spec
