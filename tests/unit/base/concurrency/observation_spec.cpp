// deluge.base.concurrency.observation: the newest-wins slot the render reports upward through.
#include <cppspec.hpp>

import std;
import deluge.base.concurrency.observation;

using deluge::base::concurrency::Observation;

namespace {

struct Reading {
	int a = 0;
	int b = 0;
};

template <class T>
concept observation_ok = requires { typename Observation<T>; };

} // namespace

// clang-format off
describe observation("deluge.base.concurrency.Observation<T>", $ {
	it("rejects a type that is not trivially copyable", _ {
		static_assert(!observation_ok<std::string>);
		static_assert(observation_ok<Reading>);
	});

	it("gives nothing new before a publish and a default from latest", _ {
		Observation<Reading> o;
		expect(o.take_new().has_value()).to_be_false();
		expect(o.latest().a).to_equal(0);
		expect(o.sequence()).to_equal(0u);
	});

	it("gives the newest of several publishes once", _ {
		Observation<Reading> o;
		o.publish({.a = 1, .b = 10});
		o.publish({.a = 2, .b = 20});
		o.publish({.a = 3, .b = 30});
		const std::optional<Reading> got = o.take_new();
		expect(got.has_value()).to_be_true();
		expect(got->a).to_equal(3);
		expect(got->b).to_equal(30);
		expect(o.take_new().has_value()).to_be_false();
		expect(o.latest().a).to_equal(3);
	});

	it("keeps latest at the last value taken until a newer one arrives", _ {
		Observation<Reading> o;
		o.publish({.a = 4, .b = 0});
		expect(o.latest().a).to_equal(4);
		expect(o.take_new().has_value()).to_be_false(); // latest() took it
		o.publish({.a = 5, .b = 0});
		expect(o.take_new()->a).to_equal(5);
	});

	it("counts publishes", _ {
		Observation<Reading> o;
		for (int i = 0; i < 3; i++) {
			o.publish({.a = i, .b = 0});
		}
		expect(o.sequence()).to_equal(3u);
	});

	it("gives the value a publish_with wrote in place", _ {
		Observation<Reading> o;
		o.publish_with([](Reading& back) noexcept { back.a = 6; back.b = 60; });
		expect(o.latest().b).to_equal(60);
	});

	it("leaves a publish_with's unwritten part as its buffer held it", _ {
		Observation<Reading> o;
		o.publish_with([](Reading& back) noexcept { back.a = 7; });
		expect(o.latest().b).to_equal(0);
	});

	it("counts a publish_with as a publish", _ {
		Observation<Reading> o;
		o.publish_with([](Reading& back) noexcept { back.a = 8; });
		expect(o.sequence()).to_equal(1u);
	});
});

CPPSPEC_SPEC(observation)
