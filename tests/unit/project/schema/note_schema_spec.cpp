#include "argparse.hpp"
#include "project/doc_note_row.h"
#include "project/iterance.h"
#include "project/note_probability.h"
#include "project/schema/clip_schema.h"
#include "serialization/parse_json.h"
#include "serialization/schema/codec.h"
#include "serialization/schema/descriptor.h"
#include "serialization/schema/report.h"
#include "serialization/value.h"
#include "serialization/write_json.h"
#include "support/printers/doc_note_printer.h"
#include "support/printers/schema_report_printer.h"
#include "support/schema/generator.h"
#include "support/schema/round_trip.h"

#include <cstdint>
#include <cstdlib>
#include <string>
#include <vector>

#include <cppspec.hpp>

using namespace deluge::project;
using namespace deluge::project::schema;
using deluge::serialization::parseJson;
using deluge::serialization::Value;
using deluge::serialization::write_json;
namespace sch = deluge::serialization::schema;

namespace {
inline constexpr sch::Schema<DocNoteRow> kRowSchema{&kNoteRowDesc};

DocNoteRow row_with_notes() {
	DocNoteRow row;
	row.y = 60;
	row.notes = {
	    {.pos = 0, .length = 24, .velocity = 100, .probability = 20, .iterance = 0, .fill = 0, .lift = 64},
	    {.pos = 24,
	     .length = 12,
	     .velocity = 90,
	     .probability = kFollowPreviousProbability | 10,
	     .iterance = 0,
	     .fill = 1,
	     .lift = 70},
	    {.pos = 48,
	     .length = 6,
	     .velocity = 1,
	     .probability = 5,
	     .iterance = Iterance{.divisor = 4, .steps = 0b1010}.packed(),
	     .fill = 2,
	     .lift = 127},
	};
	return row;
}

std::vector<std::string> keys(const Value& map) {
	std::vector<std::string> found;
	for (const auto& [key, value] : map.entries()) {
		found.push_back(key);
	}
	return found;
}
} // namespace

// clang-format off
describe note_schema("a note row's notes in the clean format", ${
	it("round-trip every field, the packed ones in their parts", _ {
		const DocNoteRow row = row_with_notes();
		const auto back = sch::decode(kRowSchema, *parseJson(write_json(sch::encode(kRowSchema, row))));
		expect(back).to_have_value();
		expect(back->value.notes).to_equal(row.notes);
		expect(back->report.notes.size()).to_equal(std::size_t{0});
	});

	it("write each note as its stored values, the packed ones split", _ {
		const Value written = sch::encode(kRowSchema, row_with_notes());
		const Value& follows = written.find("notes")->items()[1];
		expect(keys(follows)).to_equal(std::vector<std::string>{"pos", "length", "velocity", "lift", "probability",
		    "followsPrevious", "iteranceDivisor", "iteranceSteps", "fill", "anchor"});
		expect(follows.find("probability")->str()).to_equal(std::string{"10"});
		expect(follows.find("followsPrevious")->str()).to_equal(std::string{"true"});
		expect(follows.find("fill")->str()).to_equal(std::string{"notFill"});
		const Value& custom = written.find("notes")->items()[2];
		expect(custom.find("iteranceDivisor")->str()).to_equal(std::string{"4"});
		expect(custom.find("iteranceSteps")->str()).to_equal(std::string{"10"});
	});

	it("clamp a probability past its range, keep a fill whose word is unknown, and give a missing field a new note's", _ {
		const auto back = sch::decode(kRowSchema, *parseJson(R"({"notes": [{"probability": 30, "fill": "sometimes"}]})"));
		expect(int{back->value.notes[0].probability}).to_equal(kProbabilityValueCount);
		expect(int{back->value.notes[0].fill}).to_equal(0);
		expect(back->value.notes[0].length).to_equal(1);
		expect(int{back->value.notes[0].velocity}).to_equal(int{kDefaultVelocity});
		expect(int{back->value.notes[0].lift}).to_equal(int{kDefaultLift});
		expect(back->report.notes).to_equal(std::vector<sch::LoadNote>{
		    {sch::LoadNote::Kind::Clamped, "notes/0/probability"}, {sch::LoadNote::Kind::UnknownWord, "notes/0/fill"}});
	});

	it("write a note's anchor as its byte when it is marked, as null when not, and read it back", _ {
		DocNoteRow row = row_with_notes();
		row.notes[1].anchor = deluge::music::AnchorMarker::offset(-1);
		const Value written = sch::encode(kRowSchema, row);
		expect(written.find("notes")->items()[0].find("anchor")->str()).to_equal(std::string{"null"}); // derived: absent, as null
		expect(written.find("notes")->items()[1].find("anchor")->str()).to_equal(std::string{"-1"});
		const auto back = sch::decode(kRowSchema, *parseJson(write_json(written)));
		expect(back->value.notes).to_equal(row.notes);
	});

	it("round-trip generated rows", _ {
		for (uint32_t seed = 1; seed <= 200; ++seed) {
			const auto checked = sch::test::round_trip(kRowSchema, sch::test::Generator{seed}.record(kNoteRowDesc));
			expect(checked.error_or(std::string{})).to_equal(std::string{});
		}
	});
});
// clang-format on

int note_schema_spec(int argc, char** const argv) {
	return CppSpec::parse(argc, argv).add_specs(note_schema).exec().is_success() ? EXIT_SUCCESS : EXIT_FAILURE;
}
