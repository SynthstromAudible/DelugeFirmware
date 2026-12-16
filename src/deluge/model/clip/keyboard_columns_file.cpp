#include "model/clip/keyboard_columns_file.h"

#include "project/keyboard_state.h"
#include "storage/storage_manager.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <ranges>
#include <string_view>
#include <utility>

namespace deluge::model {

namespace {

using project::KeyboardColumn;

/// @brief Each column function's name in the file, in `KeyboardColumn` order.
constexpr std::array<std::string_view, 8> kColumnNames{
    "velocity", "mod", "chord", "song_chord_mem", "clip_chord_mem", "scale_mode", "dx", "session",
};

[[nodiscard]] std::string_view column_name(KeyboardColumn column) {
	const auto i = static_cast<size_t>(std::to_underlying(column));
	return i < kColumnNames.size() ? kColumnNames[i] : kColumnNames.front();
}

[[nodiscard]] KeyboardColumn column_of(std::string_view name) {
	const auto* found = std::ranges::find(kColumnNames, name);
	return found != kColumnNames.end() ? static_cast<KeyboardColumn>(found - kColumnNames.begin())
	                                   : KeyboardColumn::Velocity;
}

void write_column(Serializer& writer, const char* tag, KeyboardColumn column) {
	writer.writeOpeningTagBeginning(tag);
	writer.writeAttribute("type", column_name(column).data());
	writer.closeTag();
}

void write_chord_memory(Serializer& writer, const project::ChordMemColumnState& memory) {
	// Up to the last filled slot: empty slots before it keep their places.
	size_t slots = 0;
	for (size_t y = 0; y < memory.note_count.size(); ++y) {
		if (memory.note_count[y] > 0) {
			slots = y + 1;
		}
	}
	if (slots == 0) {
		return;
	}
	// `chordMem` is a member of the clip's `columnControls` object, so it is not boxed: a box would make it an
	// unnamed object inside an object, which is no JSON. Each slot is an item of its array, so each is boxed.
	writer.writeArrayStart("chordMem", true, false);
	for (size_t y = 0; y < slots; ++y) {
		writer.writeArrayStart("chordSlot", true, true);
		const size_t count = std::min<size_t>(memory.note_count[y], memory.notes[y].size());
		for (size_t i = 0; i < count; ++i) {
			writer.writeOpeningTagBeginning("note", true);
			writer.writeAttribute("code", memory.notes[y][i]);
			writer.closeTag(true);
		}
		writer.writeArrayEnding("chordSlot", true, true);
	}
	writer.writeArrayEnding("chordMem", true, false);
}

/// @brief One `chordSlot`'s notes into slot @p y.
void read_chord_slot(Deserializer& reader, project::ChordMemColumnState& memory, size_t y) {
	size_t count = 0;
	const char* tag = nullptr;
	reader.match('[');
	while (reader.match('{') && *(tag = reader.readNextTagOrAttributeName())) {
		if (std::strcmp(tag, "note") != 0) {
			reader.exitTag();
			continue;
		}
		reader.match('{');
		while (*(tag = reader.readNextTagOrAttributeName())) {
			if (std::strcmp(tag, "code") == 0) {
				const int32_t code = reader.readTagOrAttributeValueInt();
				if (count < memory.notes[y].size()) {
					memory.notes[y][count] = static_cast<uint8_t>(code); // a note past the slot's tenth is dropped
				}
			}
			else {
				reader.exitTag();
			}
		}
		++count;
		reader.match('}'); // the note's value
		reader.match('}'); // the note's box
	}
	memory.note_count[y] = static_cast<uint8_t>(std::min(count, memory.notes[y].size()));
	reader.match(']'); // the notes
	reader.match('}'); // the slot's box
}

void read_chord_memory(Deserializer& reader, project::ChordMemColumnState& memory) {
	size_t slot = 0;
	const char* tag = nullptr;
	reader.match('[');
	while (reader.match('{') && *(tag = reader.readNextTagOrAttributeName())) {
		if (std::strcmp(tag, "chordSlot") != 0) {
			reader.exitTag();
			continue;
		}
		const size_t y = slot++;
		if (y >= memory.note_count.size()) {
			reader.exitTag("chordSlot");
			continue;
		}
		read_chord_slot(reader, memory, y);
	}
	reader.match(']');
}

} // namespace

void write_keyboard_columns(Serializer& writer, const project::KeyboardColumnsState& columns) {
	write_column(writer, "leftCol", columns.left);
	write_column(writer, "rightCol", columns.right);
	write_chord_memory(writer, columns.chord_mem);
}

void read_keyboard_columns(Deserializer& reader, project::KeyboardColumnsState& columns) {
	const char* tag = nullptr;
	reader.match('{');
	while (*(tag = reader.readNextTagOrAttributeName())) {
		const bool left = std::strcmp(tag, "leftCol") == 0;
		if (left || std::strcmp(tag, "rightCol") == 0) {
			reader.match('{');
			while (*(tag = reader.readNextTagOrAttributeName())) {
				if (std::strcmp(tag, "type") == 0) {
					(left ? columns.left : columns.right) = column_of(reader.readTagOrAttributeValue());
					reader.exitTag("type");
				}
				else {
					reader.exitTag(tag);
				}
			}
			reader.match('}');
		}
		else if (std::strcmp(tag, "chordMem") == 0) {
			read_chord_memory(reader, columns.chord_mem);
		}
		else {
			reader.exitTag(tag); // a tag a later firmware writes
		}
	}
	reader.match('}');
}

} // namespace deluge::model
