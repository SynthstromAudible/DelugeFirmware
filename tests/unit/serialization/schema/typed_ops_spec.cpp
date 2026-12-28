/*
 * Copyright © 2026 Synthstrom Audible Limited
 *
 * This file is part of The Synthstrom Audible Deluge Firmware.
 *
 * The Synthstrom Audible Deluge Firmware is free software: you can redistribute it and/or modify it under the
 * terms of the GNU General Public License as published by the Free Software Foundation,
 * either version 3 of the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY;
 * without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along with this program.
 * If not, see <https://www.gnu.org/licenses/>.
 */

#include "serialization/schema/descriptor.h"
#include "serialization/schema/function_ref.h"
#include "serialization/schema/reader.h"
#include "serialization/schema/report.h"
#include "serialization/schema/scalars.h"
#include "serialization/schema/typed_ops.h"

#include "serialization/schema/extras.h"
#include "serialization/schema/fields.h"
#include "serialization/schema/plugin_node.h"
#include "serialization/schema/value_codec.h"
#include "serialization/schema/walk_context.h"
#include "serialization/schema/writer.h"
import deluge.serialization.value;
#include "support/printers/schema_report_printer.h"
#include "support/printers/value_printer.h"

#include <array>
#include <csignal>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <expected>
#include <initializer_list>
#include <optional>
#include <signal.h>
#include <stdlib.h>
#include <string>
#include <string_view>
#include <sys/wait.h>
#include <unistd.h>
#include <utility>
#include <vector>

#include <cppspec.hpp>

namespace {

using namespace deluge::serialization::schema;
using deluge::serialization::Value;

/// A byte written as two hex digits.
struct Code {
	uint8_t byte{};
	bool operator==(const Code&) const = default;
};
/// A number held while its flag is set.
struct Flagged {
	bool held{};
	int32_t value{};
	bool operator==(const Flagged&) const = default;
};
/// A shape of two kinds that both describe this one object.
struct Shape {
	bool square{};
	int32_t size{};
	bool operator==(const Shape&) const = default;
};
using Numbers = std::vector<int32_t>;

struct Gadget {
	Code code;
	Flagged spare;
	Numbers numbers;
	Shape shape;
	int32_t state{};
	bool operator==(const Gadget&) const = default;
};

/// The context the gadget's plugin writes and reads through: its state is written times the factor.
struct Scale {
	int32_t factor{1};
};
/// A context of another type.
struct Other {};

inline constexpr std::size_t kNumbersCapacity = 3;

// The typed functions the helpers wrap.

void write_code(const Code& code, const ScalarRule& /*rule*/, Writer& out) {
	std::array<char, 3> digits{};
	std::snprintf(digits.data(), digits.size(), "%02x", code.byte); // NOLINT(cppcoreguidelines-pro-type-vararg)
	out.text(digits.data());
}
std::expected<void, LoadError::Kind> read_code(Code& code, const ScalarRule& /*rule*/, Reader& in,
                                               WalkContext& /*context*/) {
	const std::optional<std::string> text = in.text();
	if (!text || text->size() != 2) {
		return std::unexpected(LoadError::Kind::WrongType);
	}
	code.byte = static_cast<uint8_t>(std::stoul(*text, nullptr, 16));
	return {};
}

bool flag_held(const Flagged& flagged) {
	return flagged.held;
}
const int32_t& flag_value(const Flagged& flagged) {
	return flagged.value;
}
int32_t& flag_emplace(Flagged& flagged) {
	flagged = {.held = true, .value = 0};
	return flagged.value;
}
void flag_reset(Flagged& flagged) {
	flagged = {};
}

void each_number(const Numbers& numbers, FunctionRef<void(const int32_t&)> visit) {
	for (const int32_t& number : numbers) {
		visit(number);
	}
}
void clear_numbers(Numbers& numbers) {
	numbers.clear();
}
Appended append_number(Numbers& numbers, std::size_t /*index*/, std::size_t /*alternative*/,
                       FunctionRef<void(int32_t&)> fill) {
	if (numbers.size() >= kNumbersCapacity) {
		return Appended::Full;
	}
	fill(numbers.emplace_back());
	return Appended::Yes;
}

std::size_t shape_kind(const Shape& shape) {
	return shape.square ? 1 : 0;
}
Shape& shape_made(Shape& shape, std::size_t kind) {
	shape = {.square = kind == 1, .size = 0};
	return shape;
}

bool state_held(const int32_t& state) {
	return state != 0;
}
void write_state(const int32_t& state, Writer& out, const Scale& scale) {
	Value entries = Value::make_map();
	entries.set("v", Value::make_integer(int64_t{state} * scale.factor));
	write_plugin_node(out, 1, 0, entries);
}
PluginRead read_state(int32_t& state, const Value& node, const Scale& scale, WalkContext& /*context*/) {
	if (is_null(node)) {
		state = 0;
		return PluginRead::Decoded;
	}
	const std::optional<PluginNode> parsed = read_plugin_node(node);
	if (!parsed) {
		return PluginRead::Bad;
	}
	const Value* v = parsed->entries->find("v");
	const std::optional<int64_t> scaled = v != nullptr ? v->as_integer() : std::nullopt;
	if (!scaled) {
		return PluginRead::Keep;
	}
	state = static_cast<int32_t>(*scaled / scale.factor);
	return PluginRead::Decoded;
}

// The gadget described through the typed helpers.

inline constexpr ScalarCodec kCodeCodec = scalar_codec_of<&write_code, &read_code>("code");
inline constexpr OptionalOps kSpareOps = optional_ops_of<&flag_held, &flag_value, &flag_emplace, &flag_reset>();
inline constexpr ListOps kNumberOps = list_ops_of<&each_number, &clear_numbers, &append_number>(kNumbersCapacity);
inline constexpr PluginOps kStateOps = plugin_ops_of<&state_held, &write_state, &read_state>("test.scaled", 1);

inline constexpr std::array kSizeFields{scalar<&Shape::size>("size")};
inline constexpr RecordDesc kCircleDesc = closed_record<kSizeFields>("circle");
inline constexpr RecordDesc kSquareDesc = closed_record<kSizeFields>("square");
inline constexpr std::array kShapeAlternatives{Alternative{"circle", &kCircleDesc},
                                               Alternative{"square", &kSquareDesc}};
inline constexpr VariantDesc kShapeKinds = variant_ops_of<&shape_kind, &itself<Shape>, &shape_made>(kShapeAlternatives);

inline constexpr FieldDesc kNumberValue = value_scalar<int32_t>();

inline constexpr std::array kTypedFields{
    scalar_with<&Gadget::code>("code", kCodeCodec, {}),
    FieldDesc{.key = "spare",
	          .access = kMemberAccess<&Gadget::spare>,
	          .shape = OptionalShape{.ops = &kSpareOps, .value = &kNumberValue}},
    list_with("numbers", kMemberAccess<&Gadget::numbers>, kNumberOps, kNumberValue),
    variant<&Gadget::shape>("shape", kShapeKinds),
    plugin<&Gadget::state>("state", kStateOps),
};
inline constexpr RecordDesc kTypedDesc = closed_record<kTypedFields>("gadget");
inline constexpr Schema<Gadget> kTyped{&kTypedDesc};

// The same gadget through hand-written ops over void*: the reference the helpers must match.

namespace hand {

void write_code(const void* member, const ScalarRule& rule, Writer& out, const WalkContext& /*walk*/) {
	::write_code(*static_cast<const Code*>(member), rule, out);
}
std::expected<void, LoadError::Kind> read_code(void* member, const ScalarRule& rule, Reader& in, WalkContext& walk) {
	return ::read_code(*static_cast<Code*>(member), rule, in, walk);
}
bool has_value(const void* member) {
	return static_cast<const Flagged*>(member)->held;
}
const void* value(const void* member) {
	return &static_cast<const Flagged*>(member)->value;
}
void* emplace(void* member) {
	return &flag_emplace(*static_cast<Flagged*>(member));
}
void reset(void* member) {
	flag_reset(*static_cast<Flagged*>(member));
}
void for_each(const void* list, FunctionRef<void(const void*)> visit) {
	for (const int32_t& number : *static_cast<const Numbers*>(list)) {
		visit(&number);
	}
}
void clear(void* list) {
	static_cast<Numbers*>(list)->clear();
}
Appended append(void* list, std::size_t index, std::size_t alternative, FunctionRef<void(void*)> fill) {
	return append_number(*static_cast<Numbers*>(list), index, alternative, [&](int32_t& item) { fill(&item); });
}
std::size_t kind(const void* member) {
	return shape_kind(*static_cast<const Shape*>(member));
}
const void* view(const void* member) {
	return member;
}
void* made(void* member, std::size_t kind) {
	return &shape_made(*static_cast<Shape*>(member), kind);
}
bool has_state(const void* member) {
	return *static_cast<const int32_t*>(member) != 0;
}
void write(const void* member, Writer& out, const WalkContext& walk) {
	write_state(*static_cast<const int32_t*>(member), out, *walk.caller<Scale>());
}
std::expected<PluginOutcome, LoadError> read(void* member, Reader& in, WalkContext& walk) {
	const Scale* scale = walk.caller<Scale>();
	if (scale == nullptr) {
		(void)in.value();
		return std::unexpected(walk.error(LoadError::Kind::NoCallerContext));
	}
	Value node = in.value();
	switch (read_state(*static_cast<int32_t*>(member), node, *scale, walk)) {
	case PluginRead::Decoded:
		return PluginDecoded{};
	case PluginRead::Keep:
		return PluginKept{std::move(node)};
	case PluginRead::Bad:
		break;
	}
	return std::unexpected(walk.error(LoadError::Kind::BadPluginState));
}
bool never_ready(const void* /*member*/) {
	return false;
}

inline constexpr ScalarCodec kCodeCodec{.form = "code", .write = &write_code, .read = &read_code};
inline constexpr OptionalOps kSpareOps{.has_value = &has_value, .value = &value, .emplace = &emplace, .reset = &reset};
inline constexpr ListOps kNumberOps{
    .for_each = &for_each, .clear = &clear, .append = &append, .capacity = kNumbersCapacity};
inline constexpr PluginOps kStateOps{.name = "test.scaled",
                                     .version = 1,
                                     .has_state = &has_state,
                                     .write = &write,
                                     .read = &read,
                                     .ready = &never_ready,
                                     .takes_caller = true};
inline constexpr VariantDesc kShapeKinds{
    .alternatives = kShapeAlternatives, .index = &kind, .get = &view, .emplace = &made};

inline constexpr std::array kFields{
    scalar_with<&Gadget::code>("code", kCodeCodec, {}),
    FieldDesc{.key = "spare",
	          .access = kMemberAccess<&Gadget::spare>,
	          .shape = OptionalShape{.ops = &kSpareOps, .value = &kNumberValue}},
    list_with("numbers", kMemberAccess<&Gadget::numbers>, kNumberOps, kNumberValue),
    variant<&Gadget::shape>("shape", kShapeKinds),
    plugin<&Gadget::state>("state", kStateOps),
};
inline constexpr RecordDesc kDesc = closed_record<kFields>("gadget");
inline constexpr Schema<Gadget> kSchema{&kDesc};

} // namespace hand

Gadget full_gadget() {
	return {.code = {.byte = 0x1f},
	        .spare = {.held = true, .value = 7},
	        .numbers = {1, 2, 3},
	        .shape = {.square = true, .size = 4},
	        .state = 5};
}

// A length written through the caller's scale: a scalar codec that takes the caller context typed.

struct Measured {
	int32_t length{};
	bool operator==(const Measured&) const = default;
};

void write_scaled(const int32_t& length, const ScalarRule& /*rule*/, Writer& out, const Scale& scale) {
	out.integer(int64_t{length} * scale.factor);
}
std::expected<void, LoadError::Kind> read_scaled(int32_t& length, const ScalarRule& /*rule*/, Reader& in,
                                                 WalkContext& /*context*/, const Scale& scale) {
	const std::optional<int64_t> scaled = in.integer();
	if (!scaled) {
		return std::unexpected(LoadError::Kind::WrongType);
	}
	length = static_cast<int32_t>(*scaled / scale.factor);
	return {};
}

inline constexpr ScalarCodec kScaledCodec = scalar_codec_of<&write_scaled, &read_scaled>("scaled");
inline constexpr std::array kMeasuredFields{scalar_with<&Measured::length>("length", kScaledCodec, {})};
inline constexpr RecordDesc kMeasuredDesc = closed_record<kMeasuredFields>("measured");
inline constexpr Schema<Measured> kMeasured{&kMeasuredDesc};

// Records that hold the gadget, or only shapes, a level down.

struct Holder {
	Gadget gadget;
	Shape shape;
};
inline constexpr std::array kHolderFields{record<&Holder::gadget>("gadget", kTypedDesc)};
inline constexpr RecordDesc kHolderDesc = closed_record<kHolderFields>("holder");
inline constexpr std::array kShapeHolderFields{variant<&Holder::shape>("shape", kShapeKinds)};
inline constexpr RecordDesc kShapeHolderDesc = closed_record<kShapeHolderFields>("shapeHolder");

/// Whether @p run aborts, run in a child process.
template <typename Run>
bool aborts(Run run) {
	std::fflush(nullptr);
	const pid_t child = fork();
	if (child == 0) {
		run();
		std::_Exit(0);
	}
	int status = 0;
	waitpid(child, &status, 0);
	return WIFSIGNALED(status) && WTERMSIG(status) == SIGABRT;
}

// Plugins read in stream.

/// Its node is its state times the scale; text is a node it cannot read, which it keeps.
std::expected<PluginOutcome, LoadError> read_streamed(int32_t& state, Reader& in, const Scale& scale,
                                                      WalkContext& walk) {
	if (in.peek() == Token::Text) {
		return PluginKept{in.value()};
	}
	const std::optional<int64_t> scaled = in.integer();
	if (!scaled) {
		return std::unexpected(walk.error(LoadError::Kind::WrongType));
	}
	state = static_cast<int32_t>(*scaled / scale.factor);
	return PluginDecoded{};
}
void write_streamed(const int32_t& state, Writer& out, const Scale& scale) {
	out.integer(int64_t{state} * scale.factor);
}

struct Streamed {
	int32_t state{0};
	Extras extras;
	bool operator==(const Streamed&) const = default;
};
inline constexpr PluginOps kStreamedOps =
    plugin_ops_of<&state_held, &write_streamed, &read_streamed>("test.streamed", 1);
inline constexpr std::array kStreamedFields{plugin<&Streamed::state>("state", kStreamedOps)};
inline constexpr RecordDesc kStreamedDesc = open_record<&Streamed::extras, kStreamedFields>("streamed");
inline constexpr Schema<Streamed> kStreamed{&kStreamedDesc};

/// A slot whose plugin reads its node knowing the slot's id: its state is the id plus the node.
struct Slot {
	int32_t id{0};
	int32_t state{0};
	bool operator==(const Slot&) const = default;
};
bool slot_held(const Slot& slot) {
	return slot.state != 0;
}
void write_slot(const Slot& slot, Writer& out, const Scale& /*scale*/) {
	out.integer(slot.state - slot.id);
}
std::expected<PluginOutcome, LoadError> read_slot(Slot& slot, Reader& in, const Scale& /*scale*/, WalkContext& walk) {
	const std::optional<int64_t> offset = in.integer();
	if (!offset) {
		return std::unexpected(walk.error(LoadError::Kind::WrongType));
	}
	slot.state = slot.id + static_cast<int32_t>(*offset);
	return PluginDecoded{};
}
/// The slot's plugin is ready once its id is read.
bool slot_ready(const Slot& slot) {
	return slot.id != 0;
}
inline constexpr PluginOps kSlotOps = plugin_ops_of<&slot_held, &write_slot, &read_slot, &slot_ready>("test.slot", 1);
inline constexpr std::array kSlotFields{scalar<&Slot::id>("id"), plugin_with("state", kSelf, kSlotOps)};
inline constexpr RecordDesc kSlotDesc = closed_record<kSlotFields>("slot");
inline constexpr Schema<Slot> kSlot{&kSlotDesc};

/// A document of @p entries, in their order.
Value document_of(std::initializer_list<std::pair<std::string_view, Value>> entries) {
	Value document = Value::make_map();
	for (const auto& [key, value] : entries) {
		document.set(std::string{key}, value);
	}
	return document;
}

} // namespace

// clang-format off
describe typed_ops("the typed edges of the walk", ${
	it("encodes a record as its hand-written ops do", _ {
		const Scale scale{.factor = 3};
		expect(encode(kTyped, full_gadget(), scale)).to_equal(encode(hand::kSchema, full_gadget(), scale));
		Gadget absent = full_gadget();
		absent.spare = {};
		absent.shape = {};
		expect(encode(kTyped, absent, scale)).to_equal(encode(hand::kSchema, absent, scale));
	});

	it("decodes a record as its hand-written ops do", _ {
		const Scale scale{.factor = 3};
		const Value written = encode(hand::kSchema, full_gadget(), scale);
		const auto typed = decode(kTyped, written, scale);
		const auto reference = decode(hand::kSchema, written, scale);
		expect(typed).to_have_value();
		expect(reference).to_have_value();
		expect(typed->value).to_equal(reference->value);
		expect(typed->value).to_equal(full_gadget());
	});

	it("gives a list its capacity", _ {
		expect(kNumberOps.capacity).to_equal(kNumbersCapacity);
	});

	it("refuses a plugin node read through another caller's context", _ {
		const Value written = encode(kTyped, full_gadget(), Scale{.factor = 3});
		const auto read = decode(kTyped, written, Other{});
		expect(read).not_().to_have_value();
		expect(read.error()).to_equal(LoadError{LoadError::Kind::NoCallerContext, "state"});
	});

	it("refuses a plugin node read with no caller context", _ {
		const Value written = encode(kTyped, full_gadget(), Scale{.factor = 3});
		const auto read = decode(kTyped, written);
		expect(read).not_().to_have_value();
		expect(read.error()).to_equal(LoadError{LoadError::Kind::NoCallerContext, "state"});
	});

#ifdef NDEBUG
	it("writes a plugin node as null with no caller context", _ {
		expect(*encode(kTyped, full_gadget()).find("state")).to_equal(Value::make_null());
	});
#else
	it("stops a debug build that writes a plugin node with no caller context", _ {
		expect(aborts([] { (void)encode(kTyped, full_gadget()); })).to_equal(true);
	});

	it("stops a debug build that writes a plugin node through another caller's context", _ {
		expect(aborts([] { (void)encode(kTyped, full_gadget(), Other{}); })).to_equal(true);
	});

	it("stops a debug build that writes a schema needing a caller with no caller, its plugins all empty", _ {
		Gadget empty = full_gadget();
		empty.state = 0;
		expect(aborts([&] { (void)encode(kTyped, empty); })).to_equal(true);
	});
#endif

	it("knows which records need a caller context", _ {
		expect(needs_caller(kTypedDesc)).to_equal(true);
		expect(needs_caller(kHolderDesc)).to_equal(true);
		expect(needs_caller(kMeasuredDesc)).to_equal(true);
		expect(needs_caller(kCircleDesc)).to_equal(false);
		expect(needs_caller(kShapeHolderDesc)).to_equal(false);
	});

	it("hands a codec that takes it the caller context, typed", _ {
		const Scale scale{.factor = 3};
		const Value written = encode(kMeasured, Measured{.length = 4}, scale);
		expect(*written.find("length")).to_equal(Value::make_integer(12));
		const auto read = decode(kMeasured, written, scale);
		expect(read).to_have_value();
		expect(read->value).to_equal(Measured{.length = 4});
	});

	it("refuses a value whose codec takes a caller context the walk lacks", _ {
		const Value written = encode(kMeasured, Measured{.length = 4}, Scale{.factor = 3});
		const auto read = decode(kMeasured, written, Other{});
		expect(read).not_().to_have_value();
		expect(read.error()).to_equal(LoadError{LoadError::Kind::NoCallerContext, "length"});
	});

	it("knows the member type each codec is made for", _ {
		expect(codec_fits(kCodeCodec, &kTypeTag<Code>)).to_equal(true);
		expect(codec_fits(kCodeCodec, &kTypeTag<int32_t>)).to_equal(false);
		expect(codec_fits(kScalar<int8_t>, &kTypeTag<int8_t>)).to_equal(true);
		expect(codec_fits(kScalar<int8_t>, &kTypeTag<int32_t>)).to_equal(false);
	});

	it("hands the caller back only as the type it was made from", _ {
		const Scale scale{.factor = 2};
		const WalkContext walk{scale};
		expect(walk.caller<Scale>()).to_equal(&scale);
		expect(walk.caller<Other>()).to_equal(static_cast<const Other*>(nullptr));
		expect(WalkContext{}.caller<Scale>()).to_equal(static_cast<const Scale*>(nullptr));
	});
	it("reads a plugin node in stream through its Reader", _ {
		const auto read = decode(kStreamed, document_of({{"state", Value::make_integer(21)}}), Scale{.factor = 3});
		expect(read).to_have_value();
		expect(read->value.state).to_equal(7);
	});

	it("keeps a node an in-stream plugin cannot read, whole, under its key", _ {
		const auto read = decode(kStreamed, document_of({{"state", Value::make_text("later")}}), Scale{.factor = 3});
		expect(read).to_have_value();
		expect(read->report.notes).to_equal(std::vector<LoadNote>{{LoadNote::Kind::PluginStateKept, "state"}});
		expect(*encode(kStreamed, read->value, Scale{.factor = 3}).find("state")).to_equal(Value::make_text("later"));
	});

	it("passes on the error an in-stream plugin read finds, at its path", _ {
		const auto read = decode(kStreamed, document_of({{"state", Value::make_bool(true)}}), Scale{.factor = 3});
		expect(read).not_().to_have_value();
		expect(read.error()).to_equal(LoadError{LoadError::Kind::WrongType, "state"});
	});

	it("reads a plugin that is not ready yet after the record's other keys", _ {
		const auto id_first = decode(kSlot, document_of({{"id", Value::make_integer(7)}, {"state", Value::make_integer(5)}}),
		                             Scale{.factor = 1});
		const auto id_after = decode(kSlot, document_of({{"state", Value::make_integer(5)}, {"id", Value::make_integer(7)}}),
		                             Scale{.factor = 1});
		expect(id_first).to_have_value();
		expect(id_after).to_have_value();
		expect(id_first->value).to_equal(Slot{.id = 7, .state = 12});
		expect(id_after->value).to_equal(Slot{.id = 7, .state = 12});
	});

	it("answers a scope's caller inside it and the outer caller after", _ {
		const Scale outer{.factor = 2};
		const Other inner;
		WalkContext walk{outer};
		walk.enter("node");
		{
			const WalkContext::CallerScope scope{walk, inner};
			expect(walk.caller<Other>()).to_equal(&inner);
			expect(walk.caller<Scale>()).to_equal(static_cast<const Scale*>(nullptr));
			walk.note(LoadNote::Kind::PluginStateKept);
		}
		expect(walk.caller<Scale>()).to_equal(&outer);
		walk.leave();
		expect(std::move(walk).take_report().notes)
		    .to_equal(std::vector<LoadNote>{{LoadNote::Kind::PluginStateKept, "node"}});
	});
});
// clang-format on

CPPSPEC_SPEC(typed_ops);
