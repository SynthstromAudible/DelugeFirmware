/// @file
/// @brief A clip's keyboard columns in a song file: written byte for byte as the firmware has always written them, and
///        read back.

#include "model/clip/keyboard_columns_file.h"
#include "serialization/value.h"
#include "storage/parse_xml.h"
#include "storage/storage_manager.h"
#include "storage/value_tree_deserializer.h"

#include "cppspec.hpp"

#include <array>
#include <optional>
#include <string>
#include <string_view>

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
});
// clang-format on

DELUGE_SPEC(keyboard_columns_file_spec, keyboard_columns_file)
