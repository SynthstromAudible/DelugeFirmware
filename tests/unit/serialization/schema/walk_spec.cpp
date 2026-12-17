#include "serialization/parse_json.h"
#include "serialization/schema/codec.h"
#include "serialization/schema/descriptor.h"
#include "serialization/schema/fields.h"
#include "serialization/schema/lookup.h"
#include "serialization/schema/report.h"
#include "serialization/schema/value_reader.h"
#include "serialization/schema/walk_context.h"
#include "serialization/value.h"
#include "serialization/write_json.h"
#include "support/printers/schema_report_printer.h"
#include "support/printers/value_printer.h"
#include "test_schemas.h"

#include <algorithm>
#include <array>

#include <cstddef>
#include <cstdint>
#include <cstdlib>

#include <array>
#include <new>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <cppspec.hpp>

namespace {
/// Every plain allocation in this binary, counted.
std::size_t g_allocations = 0;
} // namespace

void* operator new(std::size_t bytes) {
	++g_allocations;
	if (void* p = std::malloc(bytes == 0 ? 1 : bytes)) {
		return p;
	}
	throw std::bad_alloc{};
}
void operator delete(void* p) noexcept {
	std::free(p);
}
void operator delete(void* p, std::size_t /*bytes*/) noexcept {
	std::free(p);
}

using namespace deluge::serialization;
using namespace deluge::serialization::schema;
using namespace deluge::serialization::schema::test;

namespace {

// A record three deep through two lists: outer/<i>/inner/<j>/value.
struct Leaf {
	int8_t value{};
	int8_t twelve{};
	bool operator==(const Leaf&) const = default;
};
struct Middle {
	std::vector<Leaf> inner;
	bool operator==(const Middle&) const = default;
};
struct Outer {
	std::vector<Middle> outer;
	bool operator==(const Outer&) const = default;
};
inline constexpr std::array kLeafFields{scalar<&Leaf::value>("value", {.min = 0, .max = 5}),
                                        scalar<&Leaf::twelve>("12", {.min = 0, .max = 5})};
inline constexpr RecordDesc kLeafDesc = closed_record<kLeafFields>("leaf");
inline constexpr FieldDesc kLeafValue = value_record(kLeafDesc);
inline constexpr std::array kMiddleFields{list<&Middle::inner>("inner", kLeafValue)};
inline constexpr RecordDesc kMiddleDesc = closed_record<kMiddleFields>("middle");
inline constexpr FieldDesc kMiddleValue = value_record(kMiddleDesc);
inline constexpr std::array kOuterFields{list<&Outer::outer>("outer", kMiddleValue)};
inline constexpr RecordDesc kOuterDesc = closed_record<kOuterFields>("outer");
inline constexpr Schema<Outer> kOuterSchema{&kOuterDesc};

// A list of closed records whose keys are too long for a string's own buffer.
struct Position {
	int32_t horizontal{};
	int32_t vertical{};
	bool operator==(const Position&) const = default;
};
struct Track {
	std::vector<Position> positions;
	bool operator==(const Track&) const = default;
};
inline constexpr std::array kPositionFields{scalar<&Position::horizontal>("horizontalPosition"),
                                            scalar<&Position::vertical>("verticalPosition")};
inline constexpr RecordDesc kPositionDesc = closed_record<kPositionFields>("position");
inline constexpr FieldDesc kPositionValue = value_record(kPositionDesc);
inline constexpr std::array kTrackFields{list<&Track::positions>("recordedPositionsOfTheTrack", kPositionValue)};
inline constexpr RecordDesc kTrackDesc = closed_record<kTrackFields>("track");
inline constexpr Schema<Track> kTrackSchema{&kTrackDesc};

/// A track's document of @p count positions.
Value track_document(std::size_t count) {
	Value positions = Value::make_array();
	for (std::size_t i = 0; i < count; ++i) {
		Value position = Value::make_map();
		position.set("horizontalPosition", Value::make_integer(static_cast<int64_t>(i)));
		position.set("verticalPosition", Value::make_integer(-static_cast<int64_t>(i)));
		positions.append(std::move(position));
	}
	Value track = Value::make_map();
	track.set("recordedPositionsOfTheTrack", std::move(positions));
	return track;
}

/// The allocations decoding @p document makes.
std::size_t allocations_to_decode(const Value& document) {
	const std::size_t before = g_allocations;
	const auto back = decode(kTrackSchema, document);
	return back.has_value() ? g_allocations - before : 0;
}

/// The allocations a vector of @p count positions makes, appended one at a time as the walk appends them.
std::size_t allocations_of_positions(std::size_t count) {
	const std::size_t before = g_allocations;
	std::vector<Position> positions;
	for (std::size_t i = 0; i < count; ++i) {
		positions.emplace_back();
	}
	return g_allocations - before;
}

/// Every record descriptor the test schemas hold.
inline constexpr std::array<const RecordDesc*, 10> kTestRecords{&kKnobDesc,  &kPointDesc, &kCircleDesc, &kSquareDesc,
                                                                &kLabelDesc, &kPanelDesc, &kLeafDesc,   &kMiddleDesc,
                                                                &kOuterDesc, &kTrackDesc};

Value json(std::string_view text) {
	return *parse_json(text);
}
/// The keys of @p map, in order.
std::vector<std::string> keys(const Value& map) {
	std::vector<std::string> found;
	for (const auto& [key, value] : map.entries()) {
		found.push_back(key);
	}
	return found;
}
} // namespace

// clang-format off
describe walk("the generic walk", ${
	it("round-trips a record of every shape through JSON", _ {
		const Panel panel = full_panel();
		const auto back = decode(kPanelSchema, json(write_json(encode(kPanelSchema, panel))));
		expect(back).to_have_value();
		expect(back->value).to_equal(panel);
		expect(back->report.notes.size()).to_equal(std::size_t{0});
	});

	it("writes every field in table order, a variant's kind first", _ {
		const Value written = encode(kPanelSchema, full_panel());
		expect(keys(written)).to_equal(std::vector<std::string>{"level", "colour", "lit", "name", "gain", "length",
		    "origin", "offset", "spare", "knobs", "pair", "labels", "figure", "figures", "plugin", "sparePlugin"});
		expect(keys(*written.find("figure"))).to_equal(std::vector<std::string>{"kind", "side"});
		expect(*written.find("colour")).to_equal(Value::make_text("blue"));
	});

	it("writes an absent optional as null and reads null back as absent", _ {
		Panel panel = full_panel();
		panel.offset.reset();
		const Value written = encode(kPanelSchema, panel);
		expect(written.find("offset")->str()).to_equal(std::string{"null"});
		expect(decode(kPanelSchema, written)->value.offset).to_equal(std::optional<int32_t>{});
	});

	it("keeps a field's default when the document lacks it", _ {
		const auto back = decode(kPanelSchema, json(R"({"level": 3})"));
		Panel expected;
		expected.level = 3;
		expect(back->value).to_equal(expected);
	});

	it("clamps an integer outside its range and notes where", _ {
		const auto back = decode(kPanelSchema, json(R"({"level": 99, "pair": [-9, 1]})"));
		expect(back->value.level).to_equal(int8_t{10});
		expect(back->value.pair[0]).to_equal(int8_t{-5});
		expect(back->report.notes).to_equal(std::vector<LoadNote>{
		    {LoadNote::Kind::Clamped, "level"}, {LoadNote::Kind::Clamped, "pair/0"}});
	});

	it("keeps a field's value for an unknown word, and notes where", _ {
		Panel onto;
		onto.colour = Colour::GREEN;
		const auto back = decode(kPanelSchema, json(R"({"colour": "purple"})"), onto);
		expect(back->value.colour).to_equal(Colour::GREEN);
		expect(back->report.notes).to_equal(std::vector<LoadNote>{{LoadNote::Kind::UnknownWord, "colour"}});
	});

	it("keeps an unknown key of an open record and writes it back after the known ones", _ {
		const auto back = decode(kPanelSchema, json(R"({"future": {"a": [1]}, "level": 1})"));
		expect(back->report.notes).to_equal(std::vector<LoadNote>{{LoadNote::Kind::UnknownKeyKept, "future"}});
		const Value written = encode(kPanelSchema, back->value);
		expect(keys(written).back()).to_equal(std::string{"future"});
		expect(*written.find("future")).to_equal(*json(R"({"future": {"a": [1]}})").find("future"));
	});

	it("drops an unknown key of a closed record and notes where", _ {
		const auto back = decode(kPanelSchema, json(R"({"origin": {"x": 1, "z": 2}})"));
		expect(back->value.origin).to_equal(Point{.x = 1, .y = 0});
		expect(back->report.notes).to_equal(std::vector<LoadNote>{{LoadNote::Kind::UnknownKeyDropped, "origin/z"}});
	});

	it("refuses a value of the wrong type, naming its path", _ {
		const auto back = decode(kPanelSchema, json(R"({"knobs": [{"number": 1}, {"number": "two"}]})"));
		expect(back).not_().to_have_value();
		expect(back.error()).to_equal(LoadError{LoadError::Kind::WrongType, "knobs/1/number"});
	});

	it("refuses a record of several kinds whose first key is not its kind", _ {
		const auto late = decode(kPanelSchema, json(R"({"figure": {"side": 1, "kind": "square"}})"));
		expect(late.error()).to_equal(LoadError{LoadError::Kind::NoKind, "figure"});
		const auto unknown = decode(kPanelSchema, json(R"({"figures": [{"kind": "hexagon"}]})"));
		expect(unknown.error()).to_equal(LoadError{LoadError::Kind::UnknownKind, "figures/0/kind"});
	});

	it("drops the items past a fixed list's end and notes where", _ {
		const auto back = decode(kPanelSchema, json(R"({"pair": [1, 2, 3]})"));
		expect(back->value.pair).to_equal(std::array<int8_t, 2>{1, 2});
		expect(back->report.notes).to_equal(std::vector<LoadNote>{{LoadNote::Kind::TooManyItems, "pair/2"}});
	});

	it("refuses two items of an id-keyed list with one id", _ {
		const auto back = decode(kPanelSchema, json(R"({"labels": [{"cc": 1, "label": "a"}, {"cc": 1, "label": "b"}]})"));
		expect(back.error()).to_equal(LoadError{LoadError::Kind::DuplicateId, "labels/1"});
	});

	it("keeps a plugin node its plugin cannot read, and writes it back once", _ {
		const auto back = decode(kPanelSchema,
		    json(R"({"plugin": {"version": 1, "tickMagnitude": 0, "entries": {"w": 5}}})"));
		expect(back->report.notes).to_equal(std::vector<LoadNote>{{LoadNote::Kind::PluginStateKept, "plugin"}});
		const Value written = encode(kPanelSchema, back->value);
		expect(std::ranges::count(keys(written), std::string{"plugin"})).to_equal(std::ptrdiff_t{1});
		expect(*written.find("plugin")->find("entries")).to_equal(json(R"({"w": 5})"));
	});

	it("writes a field's own value once it holds one, not the node kept for it", _ {
		auto back = decode(kPanelSchema, json(R"({"plugin": {"version": 1, "tickMagnitude": 0, "entries": {"w": 5}}})"));
		back->value.plugin_state = 7;
		const Value written = encode(kPanelSchema, back->value);
		expect(std::ranges::count(keys(written), std::string{"plugin"})).to_equal(std::ptrdiff_t{1});
		expect(*written.find("plugin")->find("entries")).to_equal(json(R"({"v": 7})"));
	});

	it("keeps an optional plugin node its plugin cannot read, leaving the optional empty", _ {
		const auto back = decode(kPanelSchema,
		    json(R"({"sparePlugin": {"version": 1, "tickMagnitude": 0, "entries": {"w": 1}}})"));
		expect(back->value.spare_plugin).to_equal(std::optional<int32_t>{});
		expect(back->report.notes).to_equal(std::vector<LoadNote>{{LoadNote::Kind::PluginStateKept, "sparePlugin"}});
		const Value written = encode(kPanelSchema, back->value);
		expect(std::ranges::count(keys(written), std::string{"sparePlugin"})).to_equal(std::ptrdiff_t{1});
		expect(*written.find("sparePlugin")->find("entries")).to_equal(json(R"({"w": 1})"));
	});

	it("reads the keys after a fixed list it dropped items from", _ {
		const auto back = decode(kPanelSchema, json(R"({"pair": [1, 2, 3], "level": 4})"));
		expect(back->value.level).to_equal(int8_t{4});
	});

	it("refuses a plugin node that is not one", _ {
		const auto back = decode(kPanelSchema, json(R"({"plugin": [1]})"));
		expect(back.error()).to_equal(LoadError{LoadError::Kind::BadPluginState, "plugin"});
	});

	it("notes a clamp three records and two lists deep at its path, a numeric key as it is spelled", _ {
		const auto back = decode(kOuterSchema, json(R"({"outer": [{}, {}, {"inner": [{"value": 9, "12": 7}]}]})"));
		expect(back->report.notes).to_equal(std::vector<LoadNote>{{LoadNote::Kind::Clamped, "outer/2/inner/0/value"},
		                                                         {LoadNote::Kind::Clamped, "outer/2/inner/0/12"}});
	});

	it("reads a key the document holds twice as its second value", _ {
		const auto back = decode(kPanelSchema, json(R"({"level": 1, "level": 3})"));
		expect(back->value.level).to_equal(int8_t{3});
	});

	it("finds every field of a record by its key, and no field for another key", _ {
		for (const RecordDesc* desc : kTestRecords) {
			for (const FieldDesc& field : desc->fields) {
				expect(find_field(*desc, field.key)).to_equal(&field);
			}
			expect(find_field(*desc, "noSuchKey")).to_equal(static_cast<const FieldDesc*>(nullptr));
			expect(desc->by_key.size()).to_equal(desc->fields.size());
		}
	});

	it("allocates nothing for the path or the keys of a list of closed records", _ {
		const Value none = track_document(0);
		const Value many = track_document(1000);
		const std::size_t walk = allocations_to_decode(many) - allocations_to_decode(none);
		expect(walk).to_equal(allocations_of_positions(1000));
	});

	it("makes no room for a path until the walk steps into one", _ {
		const int caller = 1;
		std::size_t before = g_allocations;
		{
			const WalkContext walk;
			const WalkContext with_caller{caller};
		}
		expect(g_allocations - before).to_equal(std::size_t{0});
		WalkContext walk;
		before = g_allocations;
		walk.enter("outer");
		walk.enter(std::size_t{2});
		walk.leave();
		walk.leave();
		expect(g_allocations - before).to_equal(std::size_t{1});
		expect(walk.path()).to_equal(std::string{});
	});

	it("reads a scalar node with no room made for frames", _ {
		const Value node = Value::make_integer(3);
		const std::size_t before = g_allocations;
		ValueReader in{node};
		const std::optional<int64_t> read = in.integer();
		const std::size_t made = g_allocations - before;
		expect(read).to_equal(std::optional<int64_t>{3});
		expect(made).to_equal(std::size_t{0});
	});

	it("finds a member by key and type, and nothing for another type", _ {
		Panel panel = full_panel();
		expect(member_at<int8_t>(kPanelSchema, panel, "level")).to_equal(&panel.level);
		expect(member_at<std::optional<int32_t>>(kPanelSchema, panel, "offset")).to_equal(&panel.offset);
		expect(member_at<int32_t>(kPanelSchema, panel, "level")).to_be_null();
		expect(member_at<int8_t>(kPanelSchema, panel, "nothing")).to_be_null();
	});

	it("names a key it was given a copy of after the key's own storage is gone", _ {
		WalkContext where;
		where.enter("song");
		{
			std::string key(40, 'k'); // past any short-string buffer: its bytes are on the heap
			where.enter_copy(key);
			key.assign(40, 'x');
		}
		where.enter(std::size_t{2});
		expect(where.path()).to_equal("song/" + std::string(40, 'k') + "/2");
	});
});
// clang-format on

int walk_spec(int argc, char** const argv) {
	return CppSpec::parse(argc, argv).add_specs(walk).exec().is_success() ? EXIT_SUCCESS : EXIT_FAILURE;
}
