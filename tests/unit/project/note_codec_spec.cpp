#include "project/iterance.h"
#include "project/note.h"
#include "project/note_codec.h"
#include "project/note_probability.h"
#include "serialization/parse_json.h"
#include "serialization/parse_xml.h"
#include "support/printers/note_printer.h"

#include <cstdint>
#include <cstdlib>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "support/spec_main.h"
#include <cppspec.hpp>

import deluge.serialization.version;
import deluge.serialization.value;

using namespace deluge::project;
using deluge::serialization::Value;

namespace {

/// The note row in @p xml, as a parsed document holds it.
Value row_of(std::string_view xml) {
	return *deluge::serialization::parse_xml(xml)->find("noteRow");
}

std::vector<Note> notes_of(std::string_view xml, std::string_view firmware = "c1.3.0") {
	return decode_notes(row_of(xml), deluge::serialization::version::FirmwareVersion::parse(firmware));
}

/// A 28-char record: pos and length 8 chars, velocity, lift and probability 2, iterance 4, fill 2.
std::string record(std::string_view pos, std::string_view length, std::string_view velocity, std::string_view lift,
                   std::string_view probability, std::string_view iterance, std::string_view fill) {
	return std::string{pos} + std::string{length} + std::string{velocity} + std::string{lift} + std::string{probability}
	       + std::string{iterance} + std::string{fill};
}

std::string split_row(std::string_view hex) {
	return R"(<noteRow noteDataWithSplitProb="0x)" + std::string{hex} + R"("/>)";
}

constexpr uint8_t kAlways = static_cast<uint8_t>(kProbabilityValueCount);

} // namespace

// clang-format off
describe note_codec("a note row's notes", ${
	it("decodes a row's notes into the model's note", _ {
		const std::vector<Note> notes = notes_of(split_row(record("00000000", "00000018", "64", "40", "14", "0302", "00")));
		expect(notes.size()).to_equal(std::size_t{1});
		expect(notes[0].iterance).to_equal(Iterance::from_packed(0x0302));
	});

	it("reads noteAnchors onto the notes in order", _ {
		const auto notes = notes_of(R"(<noteRow noteDataWithSplitProb="0x)" + record("00000000", "00000018", "64", "40", "14", "0000", "00")
		                            + record("00000018", "00000018", "64", "40", "14", "0000", "00") + R"(" noteAnchors="0x00F1"/>)");
		expect(notes.size()).to_equal(std::size_t{2});
		expect(notes[0].anchor.is_derived()).to_equal(true);
		expect(int{notes[1].anchor.byte()}).to_equal(int{static_cast<int8_t>(0xF1)});
	});

	it("leaves every marker derived when noteAnchors does not hold one per note", _ {
		const auto notes = notes_of(R"(<noteRow noteDataWithSplitProb="0x)" + record("00000000", "00000018", "64", "40", "14", "0000", "00")
		                            + record("00000018", "00000018", "64", "40", "14", "0000", "00") + R"(" noteAnchors="0x05"/>)");
		expect(notes.size()).to_equal(std::size_t{2});
		expect(notes[0].anchor.is_derived()).to_equal(true);
		expect(notes[1].anchor.is_derived()).to_equal(true);
	});

	it("drops a note's marker with the note, keeping the others' on theirs", _ {
		// The second note starts inside the first, so the reader drops it
		const auto notes = notes_of(R"(<noteRow noteDataWithSplitProb="0x)" + record("00000000", "00000018", "64", "40", "14", "0000", "00")
		                            + record("0000000C", "00000006", "64", "40", "14", "0000", "00")
		                            + record("00000030", "00000006", "64", "40", "14", "0000", "00") + R"(" noteAnchors="0x010203"/>)");
		expect(notes.size()).to_equal(std::size_t{2});
		expect(int{notes[0].anchor.byte()}).to_equal(1);
		expect(int{notes[1].anchor.byte()}).to_equal(3);
	});

	it("reads every field of the current form", _ {
		const auto notes = notes_of(split_row(record("00000060", "00000018", "64", "40", "14", "0402", "02")));
		expect(notes).to_equal(std::vector<Note>{{.pos = 96, .length = 24, .velocity = 100, .probability = 20,
		                                              .iterance = {.divisor = 4, .steps = 0x02}, .fill = 2, .lift = 64}});
	});

	it("drops a note that starts before the one before it ends, or past the longest sequence", _ {
		const auto notes = notes_of(split_row(record("00000000", "0000000A", "64", "40", "14", "0000", "00")
		                                      + record("00000005", "00000001", "64", "40", "14", "0000", "00")
		                                      + record("60000000", "00000001", "64", "40", "14", "0000", "00")
		                                      + record("0000000A", "00000001", "64", "40", "14", "0000", "00")));
		expect(notes.size()).to_equal(std::size_t{2});
		expect(notes[1].pos).to_equal(10);
	});

	it("clamps what the firmware clamps", _ {
		const auto notes = notes_of(split_row(record("00000000", "00000000", "00", "C8", "95", "0000", "07")));
		expect(notes).to_equal(std::vector<Note>{{.pos = 0, .length = 1, .velocity = 64, .probability = kAlways,
		                                              .iterance = {}, .fill = 0, .lift = kDefaultLift}});
	});

	it("reads a probability of 0, alone or following the previous roll, as always (main #5385)", _ {
		const auto notes = notes_of(split_row(record("00000000", "00000001", "64", "40", "00", "0000", "00")
		                                      + record("00000001", "00000001", "64", "40", "80", "0000", "00")));
		expect(notes.size()).to_equal(std::size_t{2});
		expect(int{notes[0].probability}).to_equal(int{kAlways});
		expect(int{notes[1].probability}).to_equal(int{kAlways});
	});

	it("keeps a probability that follows the previous roll", _ {
		const auto notes = notes_of(split_row(record("00000000", "00000001", "64", "40", "8A", "0000", "00")));
		expect(int{notes[0].probability}).to_equal(int{kFollowPreviousProbability | 10});
	});

	it("reads the lift form from a file older than community 1.3, its probability byte holding fill and iterance", _ {
		const std::string row = R"(<noteRow noteDataWithLift="0x)"
		                        + std::string{"00000000000000016440"} + "00"
		                        + std::string{"00000001000000016440"} + "80"
		                        + std::string{"00000002000000016440"} + "15"
		                        + std::string{"00000003000000016440"} + "0A" + R"("/>)";
		const auto notes = notes_of(row, "c1.2.0");
		expect(notes.size()).to_equal(std::size_t{4});
		expect(int{notes[0].fill}).to_equal(int{std::to_underlying(FillMode::FILL)});
		expect(int{notes[0].probability}).to_equal(int{kAlways});
		expect(int{notes[1].fill}).to_equal(int{std::to_underlying(FillMode::NOT_FILL)});
		expect(notes[2].iterance).to_equal(kIterancePresets[2]);
		expect(int{notes[2].probability}).to_equal(int{kAlways});
		expect(int{notes[3].probability}).to_equal(10);
		expect(notes[3].iterance).to_equal(kIteranceOff);
	});

	it("reads the lift form only from an older file, and then the current form only", _ {
		const std::string both = R"(<noteRow noteDataWithLift="0x0000000000000001644000" noteDataWithSplitProb="0x)"
		                         + record("00000005", "00000001", "64", "40", "14", "0000", "00") + R"("/>)";
		expect(notes_of(both, "c1.3.0")[0].pos).to_equal(5);
		expect(notes_of(both, "c1.2.0")[0].pos).to_equal(0);
		expect(notes_of(R"(<noteRow noteDataWithLift="0x0000000000000001644000"/>)", "c1.3.0").size())
		    .to_equal(std::size_t{0});
	});

	it("reads nothing without the 0x prefix, and ignores a short tail", _ {
		expect(notes_of(R"(<noteRow noteDataWithSplitProb="0000000000000001644014000000"/>)").size())
		    .to_equal(std::size_t{0});
		const auto tail = notes_of(split_row(record("00000000", "00000001", "64", "40", "14", "0000", "00")
		                                     + "0000000000"));
		expect(tail.size()).to_equal(std::size_t{1});
	});

	it("reads a hex digit as the firmware does, a lowercase one included", _ {
		const auto notes = notes_of(split_row(record("00000000", "00000001", "6a", "40", "14", "0000", "00")));
		expect(int{notes[0].velocity}).to_equal((('6' - 48) << 4) | ('a' - 55));
	});

	it("reads the oldest list of notes after any hex notes, each with the defaults it lacks", _ {
		const auto notes = notes_of(
		    R"(<noteRow><notes><note pos="10" length="0" velocity="200"/><note pos="5"/></notes></noteRow>)");
		expect(notes).to_equal(std::vector<Note>{
		    {.pos = 10, .length = 1, .velocity = 127, .probability = kAlways, .iterance = {}, .fill = 0, .lift = kDefaultLift},
		    {.pos = 11, .length = 1, .velocity = 64, .probability = kAlways, .iterance = {}, .fill = 0, .lift = kDefaultLift}});
	});

	it("reads the oldest list's numbers as numbers: a pos before the last note's end rises to it, a velocity clamps", _ {
		const auto notes = notes_of(
		    R"(<noteRow><notes><note pos="-5" length="2"/><note pos="3" velocity="300"/></notes></noteRow>)");
		expect(notes.size()).to_equal(std::size_t{2});
		expect(notes[0].pos).to_equal(0);
		expect(notes[1].pos).to_equal(3);
		expect(int{notes[1].velocity}).to_equal(127);
	});

	it("drops a list note longer than the longest sequence, and reads a negative length as 1", _ {
		const auto notes = notes_of(
		    R"(<noteRow><notes><note pos="0" length="1700000000"/><note pos="4" length="-1"/></notes></noteRow>)");
		expect(notes).to_equal(std::vector<Note>{{.pos = 4, .length = 1, .velocity = 64, .probability = kAlways,
		                                             .iterance = {}, .fill = 0, .lift = kDefaultLift}});
	});

	it("places a list note without a pos at the end of the note before", _ {
		const auto notes =
		    notes_of(R"(<noteRow><notes><note pos="10" length="4"/><note length="2"/></notes></noteRow>)");
		expect(notes.size()).to_equal(std::size_t{2});
		expect(notes[1].pos).to_equal(14);
	});

	it("starts the list after the last hex note, so the row stays in order", _ {
		const std::string hex = record("00000060", "00000018", "64", "40", "14", "0000", "00");
		const auto notes = notes_of(R"(<noteRow noteDataWithSplitProb="0x)" + hex
		                            + R"("><notes><note pos="0" length="1"/></notes></noteRow>)");
		expect(notes.size()).to_equal(std::size_t{2});
		expect(notes[1].pos).to_equal(0x60 + 0x18);
	});

	it("normalises a row as the firmware's reader would: clamps each note, then drops what overlaps", _ {
		std::vector<Note> row{{.pos = 0, .length = 0, .velocity = 0, .probability = kFollowPreviousProbability | 20,
		                          .iterance = {.divisor = 0, .steps = 0x03}, .fill = 9, .lift = 200},
		                         {.pos = 0, .length = 4}};
		normalise_notes(row);
		expect(row).to_equal(std::vector<Note>{{.pos = 0, .length = 1, .velocity = 64, .probability = kAlways,
		                                           .iterance = {}, .fill = 0, .lift = kDefaultLift}});
	});

	it("reads a JSON row as the XML one", _ {
		const std::string hex = record("00000060", "00000018", "64", "40", "14", "0402", "02");
		const Value json = *deluge::serialization::parse_json(R"({"noteRow": {"noteDataWithSplitProb": "0x)" + hex + R"("}})");
		expect(decode_notes(*json.find("noteRow"), deluge::serialization::version::FirmwareVersion::parse("c1.3.0")))
		    .to_equal(notes_of(split_row(hex)));
	});

	it("makes a new note that always plays, at the default lift", _ {
		const Note note = new_note(96, 24, 100);
		expect(note.pos).to_equal(96);
		expect(note.length).to_equal(24);
		expect(note.velocity).to_equal(uint8_t{100});
		expect(note.probability).to_equal(static_cast<uint8_t>(kProbabilityValueCount));
		expect(note.lift).to_equal(kDefaultLift);
		expect(note.fill).to_equal(std::to_underlying(FillMode::OFF));
	});
});
// clang-format on

DELUGE_SPEC(note_codec_spec, note_codec)
