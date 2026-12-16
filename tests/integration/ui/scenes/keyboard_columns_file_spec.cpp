/// @file
/// @brief A clip's keyboard columns in a song file: written byte for byte as the firmware has always written them, and
///        read back.

#include "model/clip/keyboard_columns_file.h"
#include "project/keyboard_state.h"
#include "serialization/parse_json.h"
#include "serialization/parse_xml.h"
#include "serialization/value.h"
#include "storage/parse_json.h"
#include "storage/parse_xml.h"
#include "storage/storage_manager.h"
#include "storage/value_tree_deserializer.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

#include "cppspec.hpp"
#include "support/spec_main.h"

namespace {

using deluge::project::KeyboardColumn;
using deluge::project::KeyboardColumnsState;

/// @brief Columns with both functions moved off their defaults and chord memory in slots 1 and 4 (slot 0 empty).
KeyboardColumnsState rich() {
	KeyboardColumnsState c;
	c.left = KeyboardColumn::ChordMem;
	c.right = KeyboardColumn::Session;
	c.chord_mem.note_count[1] = 3;
	c.chord_mem.notes[1] = {60, 64, 67};
	c.chord_mem.note_count[4] = 2;
	c.chord_mem.notes[4] = {55, 62};
	return c;
}

/// @brief What legacy's `ColumnControlState::writeToFile` wrote for `rich()` inside a song's `columnControls`, as
///        `origin/main` writes it.
constexpr std::string_view kRichXml = "<song>\n"
                                      "\t<columnControls>\n"
                                      "\t\t<leftCol\n"
                                      "\t\t\ttype=\"clip_chord_mem\" />\n"
                                      "\t\t<rightCol\n"
                                      "\t\t\ttype=\"session\" />\n"
                                      "\t\t<chordMem>\n"
                                      "\t\t\t<chordSlot>\n"
                                      "\t\t\t</chordSlot>\n"
                                      "\t\t\t<chordSlot>\n"
                                      "\t\t\t\t<note\n"
                                      "\t\t\t\t\tcode=\"60\" />\n"
                                      "\t\t\t\t<note\n"
                                      "\t\t\t\t\tcode=\"64\" />\n"
                                      "\t\t\t\t<note\n"
                                      "\t\t\t\t\tcode=\"67\" />\n"
                                      "\t\t\t</chordSlot>\n"
                                      "\t\t\t<chordSlot>\n"
                                      "\t\t\t</chordSlot>\n"
                                      "\t\t\t<chordSlot>\n"
                                      "\t\t\t</chordSlot>\n"
                                      "\t\t\t<chordSlot>\n"
                                      "\t\t\t\t<note\n"
                                      "\t\t\t\t\tcode=\"55\" />\n"
                                      "\t\t\t\t<note\n"
                                      "\t\t\t\t\tcode=\"62\" />\n"
                                      "\t\t\t</chordSlot>\n"
                                      "\t\t</chordMem>\n"
                                      "\t</columnControls>\n"
                                      "</song>\n";

/// @brief What @p write writes inside a song's `columnControls` tag, as the XML a song file holds.
template <typename Write>
std::string written(Write write) {
	static std::array<char, 8192> buffer{};
	XMLSerializer writer;
	writer.setMemoryBuffer(buffer.data(), buffer.size());
	writer.reset();
	writer.writeOpeningTagBeginning("song");
	writer.writeOpeningTagEnd();
	writer.writeOpeningTag("columnControls");
	write(static_cast<Serializer&>(writer));
	writer.writeClosingTag("columnControls");
	writer.writeClosingTag("song");
	return std::string{buffer.data(), static_cast<size_t>(writer.bytesWritten())};
}

/// @brief @p xml's `columnControls` read into fresh columns.
std::optional<KeyboardColumnsState> read_back(std::string_view xml) {
	const std::optional<deluge::serialization::Value> tree = deluge::serialization::parseXml(xml);
	const deluge::serialization::Value* song = tree ? tree->find("song") : nullptr;
	const deluge::serialization::Value* tag = song != nullptr ? song->find("columnControls") : nullptr;
	if (tag == nullptr) {
		return std::nullopt;
	}
	deluge::storage::ValueTreeDeserializer reader{*tag, deluge::storage::SourceFormat::Xml};
	KeyboardColumnsState back;
	deluge::model::read_keyboard_columns(reader, back);
	return back;
}

/// @brief Columns whose chord memory fills slot 1 (slot 0 empty before it), all ten notes of slot 3, and the last slot.
KeyboardColumnsState full() {
	KeyboardColumnsState c;
	c.left = KeyboardColumn::Mod;
	c.right = KeyboardColumn::ChordMem;
	c.chord_mem.note_count[1] = 3;
	c.chord_mem.notes[1] = {60, 64, 67};
	c.chord_mem.note_count[3] = 10;
	c.chord_mem.notes[3] = {36, 43, 48, 52, 55, 59, 62, 65, 69, 72};
	c.chord_mem.note_count[7] = 1;
	c.chord_mem.notes[7] = {127};
	return c;
}

/// @brief What @p write writes inside a song's `columnControls` member, as the JSON a song file holds.
template <typename Write>
std::string written_json(Write write) {
	static std::array<char, 8192> buffer{};
	JsonSerializer writer;
	writer.setMemoryBuffer(buffer.data(), buffer.size());
	writer.reset();
	writer.writeOpeningTagBeginning(nullptr); // the document's object
	writer.writeOpeningTag("song");
	writer.writeOpeningTag("columnControls");
	write(static_cast<Serializer&>(writer));
	writer.writeClosingTag("columnControls");
	writer.writeClosingTag("song");
	writer.writeClosingTag(nullptr);
	return std::string{buffer.data(), static_cast<size_t>(writer.bytesWritten())};
}

/// @brief @p json's `columnControls` read into fresh columns, or nothing when @p json does not parse.
std::optional<KeyboardColumnsState> read_back_json(std::string_view json) {
	const std::optional<deluge::serialization::Value> tree = deluge::serialization::parseJson(json);
	const deluge::serialization::Value* song = tree ? tree->find("song") : nullptr;
	const deluge::serialization::Value* tag = song != nullptr ? song->find("columnControls") : nullptr;
	if (tag == nullptr) {
		return std::nullopt;
	}
	deluge::storage::ValueTreeDeserializer reader{*tag, deluge::storage::SourceFormat::Json};
	KeyboardColumnsState back;
	deluge::model::read_keyboard_columns(reader, back);
	return back;
}

} // namespace

// clang-format off
describe keyboard_columns_file("model/clip keyboard columns in a song file", $ {
	it("writes the bytes legacy's ColumnControlState wrote, chord memory included", _ {
		expect(written([](Serializer& w) { deluge::model::write_keyboard_columns(w, rich()); })).to_equal(std::string{kRichXml});
	});

	it("writes no chord memory when no slot is filled", _ {
		const std::string xml =
		    written([](Serializer& w) { deluge::model::write_keyboard_columns(w, KeyboardColumnsState{}); });
		expect(xml.find("chordMem")).to_equal(std::string::npos);
		expect(xml.find("leftCol") != std::string::npos ? 1 : 0).to_equal(1);
	});

	it("reads back what it wrote", _ {
		const KeyboardColumnsState c = rich();
		const std::string xml = written([&](Serializer& w) { deluge::model::write_keyboard_columns(w, c); });
		const std::optional<KeyboardColumnsState> back = read_back(xml);
		expect(back.has_value()).to_be_true();
		if (back) {
			expect(written([&](Serializer& w) { deluge::model::write_keyboard_columns(w, *back); })).to_equal(xml);
		}
	});

	it("carries chord memory through JSON: an empty slot before a filled one, a slot of ten notes, the last slot", _ {
		const KeyboardColumnsState c = full();
		const std::string json = written_json([&](Serializer& w) { deluge::model::write_keyboard_columns(w, c); });
		const std::optional<KeyboardColumnsState> back = read_back_json(json);
		expect(back.has_value() ? std::string{"parsed"} : json).to_equal(std::string{"parsed"});
		if (back) {
			expect(static_cast<int>(std::to_underlying(back->left))).to_equal(static_cast<int>(std::to_underlying(c.left)));
			expect(static_cast<int>(std::to_underlying(back->right))).to_equal(static_cast<int>(std::to_underlying(c.right)));
			for (size_t y = 0; y < c.chord_mem.note_count.size(); ++y) {
				expect(static_cast<int>(back->chord_mem.note_count[y])).to_equal(static_cast<int>(c.chord_mem.note_count[y]));
				for (size_t i = 0; i < c.chord_mem.notes[y].size(); ++i) {
					expect(static_cast<int>(back->chord_mem.notes[y][i])).to_equal(static_cast<int>(c.chord_mem.notes[y][i]));
				}
			}
			expect(written_json([&](Serializer& w) { deluge::model::write_keyboard_columns(w, *back); })).to_equal(json);
		}
	});

	it("still reads back through XML what it wrote, chord memory of ten notes included", _ {
		const KeyboardColumnsState c = full();
		const std::string xml = written([&](Serializer& w) { deluge::model::write_keyboard_columns(w, c); });
		const std::optional<KeyboardColumnsState> back = read_back(xml);
		expect(back.has_value() ? std::string{"parsed"} : xml).to_equal(std::string{"parsed"});
		if (back) {
			for (size_t y = 0; y < c.chord_mem.note_count.size(); ++y) {
				expect(static_cast<int>(back->chord_mem.note_count[y])).to_equal(static_cast<int>(c.chord_mem.note_count[y]));
			}
			expect(written([&](Serializer& w) { deluge::model::write_keyboard_columns(w, *back); })).to_equal(xml);
		}
	});
});
// clang-format on

DELUGE_SPEC(keyboard_columns_file_spec, keyboard_columns_file)
