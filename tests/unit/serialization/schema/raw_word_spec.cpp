#include "serialization/schema/descriptor.h"
#include "serialization/schema/raw_word.h"

#include "serialization/schema/codec.h"
#include "serialization/schema/fields.h"
#include "serialization/schema/report.h"
#include "serialization/schema/value_codec.h"
#include "serialization/schema/walk_context.h"
import deluge.serialization.value;
#include "support/printers/schema_report_printer.h"
#include "support/printers/value_printer.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

#include <cppspec.hpp>
import deluge.dsp.core;

namespace {

using deluge::serialization::Value;
using deluge::serialization::schema::closed_record;
using deluge::serialization::schema::codec_fits;
using deluge::serialization::schema::decode;
using deluge::serialization::schema::encode;
using deluge::serialization::schema::kRawWord;
using deluge::serialization::schema::kTypeTag;
using deluge::serialization::schema::LoadError;
using deluge::serialization::schema::LoadNote;
using deluge::serialization::schema::RecordDesc;
using deluge::serialization::schema::scalar_with;
using deluge::serialization::schema::Schema;
using Q31 = deluge::dsp::Q<31>;

struct Knob {
	Q31 level = Q31::from_raw(0);
	bool operator==(const Knob&) const = default;
};

inline constexpr std::array kKnobFields{scalar_with<&Knob::level>("level", kRawWord<Q31>, {})};
inline constexpr RecordDesc kKnobDesc = closed_record<kKnobFields>("knob");
inline constexpr Schema<Knob> kKnobSchema{&kKnobDesc};

Value with_level(int64_t level) {
	Value knob = Value::make_map();
	knob.set("level", Value::make_integer(level));
	return knob;
}

} // namespace

// clang-format off
describe raw_word("a fixed-point field written as its raw word", ${
	it("writes the raw word as an integer and reads it back", _ {
		const Knob knob{.level = Q31::from_raw(83886080)};
		const Value written = encode(kKnobSchema, knob);
		expect(*written.find("level")).to_equal(Value::make_integer(83886080));
		const auto back = decode(kKnobSchema, written);
		expect(back).to_have_value();
		expect(back->value.level.raw()).to_equal(int32_t{83886080});
		expect(back->report.notes.size()).to_equal(std::size_t{0});
	});

	it("clamps a word past the raw type's range and notes where", _ {
		const auto high = decode(kKnobSchema, with_level(int64_t{1} << 40));
		expect(high->value.level.raw()).to_equal(INT32_MAX);
		expect(high->report.notes).to_equal(std::vector<LoadNote>{{LoadNote::Kind::Clamped, "level"}});
		const auto low = decode(kKnobSchema, with_level(-(int64_t{1} << 40)));
		expect(low->value.level.raw()).to_equal(INT32_MIN);
	});

	it("records its form as an integer's, so the schema lock does not move", _ {
		expect(kRawWord<Q31>.form).to_equal(std::string_view{"integer"});
	});

	it("refuses a value that is not a number", _ {
		Value knob = Value::make_map();
		knob.set("level", Value::make_text("loud"));
		expect(decode(kKnobSchema, knob).error()).to_equal(LoadError{LoadError::Kind::WrongType, "level"});
	});

	it("is made for its own fixed-point type only", _ {
		expect(codec_fits(kRawWord<Q31>, &kTypeTag<Q31>)).to_equal(true);
		expect(codec_fits(kRawWord<Q31>, &kTypeTag<int8_t>)).to_equal(false);
	});
});
// clang-format on

CPPSPEC_SPEC(raw_word);
