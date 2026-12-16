#include "serialization/value.h"
#include "support/printers/value_printer.h"
#include <cppspec.hpp>

// clang-format off
describe value("deluge::serialization::Value", ${
	using deluge::serialization::Value;
	it("scalar holds its string", _{
		Value v = Value::make_scalar("42");
		expect(v.is_scalar()).to_be_true();
		expect(v.str()).to_equal(std::string("42"));
	});
	it("map preserves insertion order and finds by key", _{
		Value m = Value::make_map();
		m.set("id", Value::make_scalar("7"));
		m.set("section", Value::make_scalar("2"));
		expect(m.is_map()).to_be_true();
		expect(m.entries().size()).to_equal(std::size_t{2});
		expect(m.entries()[0].first).to_equal(std::string("id"));       // order, not sorted
		expect(m.entries()[1].first).to_equal(std::string("section"));
		expect(m.find("id")->str()).to_equal(std::string("7"));
		expect(m.find("missing")).to_be_null();
	});
	it("array appends in order", _{
		Value a = Value::make_array();
		a.append(Value::make_scalar("a"));
		a.append(Value::make_scalar("b"));
		expect(a.is_array()).to_be_true();
		expect(a.items().size()).to_equal(std::size_t{2});
		expect(a.items()[1].str()).to_equal(std::string("b"));
	});
	it("compares structure, order, text and kind", _{
		using deluge::serialization::ScalarKind;
		Value a = Value::make_map();
		a.set("x", Value::make_integer(96));
		a.set("y", Value::make_scalar("96"));
		Value b = Value::make_map();
		b.set("x", Value::make_integer(96));
		b.set("y", Value::make_scalar("96"));
		expect(a).to_equal(b);
		expect(a.find("x")->scalar_kind()).to_equal(ScalarKind::NUMBER);
		expect(*a.find("x")).not_().to_equal(*a.find("y"));   // number 96 is not text "96"
		Value c = Value::make_map();
		c.set("y", Value::make_scalar("96"));
		c.set("x", Value::make_integer(96));
		expect(a).not_().to_equal(c);                            // order matters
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
