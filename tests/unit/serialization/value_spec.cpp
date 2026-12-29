
#include "support/printers/value_printer.h"
#include <cstddef>

#include <cstdint>
#include <limits>
#include <optional>

#include <cppspec.hpp>

import deluge.serialization.value;

// clang-format off
describe value("deluge::serialization::Value", ${
	using deluge::serialization::Value;
	it("scalar holds its string", _{
		Value v = Value::make_text("42");
		expect(v.is_scalar()).to_be_true();
		expect(v.str()).to_equal(std::string("42"));
	});
	it("map preserves insertion order and finds by key", _{
		Value m = Value::make_map();
		m.set("id", Value::make_text("7"));
		m.set("section", Value::make_text("2"));
		expect(m.is_map()).to_be_true();
		expect(m.entries().size()).to_equal(std::size_t{2});
		expect(m.entries()[0].first).to_equal(std::string("id"));       // order, not sorted
		expect(m.entries()[1].first).to_equal(std::string("section"));
		expect(m.find("id")->str()).to_equal(std::string("7"));
		expect(m.find("missing")).to_be_null();
	});
	it("array appends in order", _{
		Value a = Value::make_array();
		a.append(Value::make_text("a"));
		a.append(Value::make_text("b"));
		expect(a.is_array()).to_be_true();
		expect(a.items().size()).to_equal(std::size_t{2});
		expect(a.items()[1].str()).to_equal(std::string("b"));
	});
	it("gives a message text for any shape: a scalar's own, a mark for a map or array", _{
		expect(Value::make_text("kick").scalar_text()).to_equal(std::string_view("kick"));
		expect(Value::make_bool(true).scalar_text()).to_equal(std::string_view("true"));
		expect(Value::make_map().scalar_text()).to_equal(std::string_view("{map}"));
		expect(Value::make_array().scalar_text()).to_equal(std::string_view("[array]"));
	});
	it("compares structure, order, text and kind", _{
		Value a = Value::make_map();
		a.set("x", Value::make_integer(96));
		a.set("y", Value::make_text("96"));
		Value b = Value::make_map();
		b.set("x", Value::make_integer(96));
		b.set("y", Value::make_text("96"));
		expect(a).to_equal(b);
		expect(a.find("x")->is_number()).to_be_true();
		expect(*a.find("x")).not_().to_equal(*a.find("y"));   // number 96 is not text "96"
		Value c = Value::make_map();
		c.set("y", Value::make_text("96"));
		c.set("x", Value::make_integer(96));
		expect(a).not_().to_equal(c);                            // order matters
	});
	it("writes a real as the shortest text of the width it was made at", _{
		expect(Value::make_real(0.1F).str()).to_equal(std::string("0.1"));
		expect(Value::make_real(0.1).str()).to_equal(std::string("0.1"));
		expect(Value::make_real(1.0F / 3.0F).str()).to_equal(std::string("0.33333334"));
		expect(Value::make_integer(-5).str()).to_equal(std::string("-5"));
		expect(Value::make_bool(true).str()).to_equal(std::string("true"));
		expect(Value::make_null().is_null()).to_be_true();
		expect(Value::make_real(std::numeric_limits<double>::infinity()).is_null()).to_be_true();
	});
	it("keeps a number's text as written beside its value", _{
		const Value fraction = Value::make_number_text("1.50");
		expect(fraction.str()).to_equal(std::string("1.50"));
		expect(fraction.as_real()).to_equal(std::optional{1.5});
		expect(fraction.as_integer()).to_equal(std::optional<int64_t>{});
		const Value padded = Value::make_number_text("007");
		expect(padded.as_integer()).to_equal(std::optional<int64_t>{7});
		expect(padded.str()).to_equal(std::string("007"));
		expect(Value::make_number_text("-0").str()).to_equal(std::string("-0"));
		const Value exponent = Value::make_number_text("1e2");
		expect(exponent.is_integer()).to_be_false();
		expect(exponent.as_real()).to_equal(std::optional{100.0});
		const Value huge = Value::make_number_text("99999999999999999999");
		expect(huge.as_integer()).to_equal(std::optional<int64_t>{});
		expect(huge.as_real()).to_equal(std::optional{1e20});
		expect(huge.str()).to_equal(std::string("99999999999999999999"));
	});
	it("tells text, numbers and literals apart, by their text", _{
		expect(Value::make_text("5")).not_().to_equal(Value::make_number_text("5"));
		expect(Value::make_number_text("1.0")).not_().to_equal(Value::make_number_text("1"));
		expect(Value::make_integer(5)).to_equal(Value::make_number_text("5"));
		expect(Value::make_bool(false).as_bool()).to_equal(std::optional{false});
		expect(Value::make_text("true").as_bool()).to_equal(std::optional<bool>{});
	});
	it("finds and erases nothing in a value that is not a map", _{
		Value scalar = Value::make_integer(3);
		Value array = Value::make_array();
		expect(scalar.find_mut("a")).to_be_null();
		expect(scalar.erase("a")).to_be_false();
		expect(array.find_mut("a")).to_be_null();
		expect(array.erase("a")).to_be_false();
	});
	it("replaces an entry in its place, appends a new one, and erases one", _{
		const auto keys = [](const Value& m) {
			std::string out;
			for (const auto& [key, value] : m.entries()) {
				out += key;
			}
			return out;
		};
		Value child = Value::make_map();
		child.set("c", Value::make_integer(2));
		Value m = Value::make_map();
		m.set("a", Value::make_integer(1));
		m.set("b", child);
		m.set("d", Value::make_integer(3));
		m.replace_or_append("b", Value::make_integer(9));
		expect(keys(m)).to_equal(std::string("abd"));
		expect(*m.find("b")).to_equal(Value::make_integer(9));
		m.replace_or_append("e", Value::make_integer(4));
		expect(keys(m)).to_equal(std::string("abde"));
		expect(m.erase("b")).to_be_true();
		expect(keys(m)).to_equal(std::string("ade"));
		expect(m.erase("x")).to_be_false();
		expect(keys(m)).to_equal(std::string("ade"));
		m.replace_or_append("b", child);
		m.find_mut("b")->replace_or_append("c", Value::make_integer(5));
		expect(*m.find("b")->find("c")).to_equal(Value::make_integer(5));
		expect(m.find_mut("x")).to_be_null();
	});
});
// clang-format on

CPPSPEC_SPEC(value);
