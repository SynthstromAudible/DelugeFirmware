// deluge.base.concurrency.publication: the render's publication slot — the current value, the successor it takes,
// and what a take displaced, every replaced value retired through a policy that reserved room first.
#include <cppspec.hpp>

import std;
import deluge.base.concurrency.publication;

using deluge::base::concurrency::Publication;
using deluge::base::concurrency::retire_policy;

namespace {

struct Value {
	int id;
};

/// A policy that records each retire as (retired id, successor id or -1) and counts room; a reserve past `limit`
/// throws, as an allocator out of room does.
struct Recorder {
	std::vector<std::pair<int, int>>* retired;
	std::ptrdiff_t* room;
	std::ptrdiff_t limit = 100;

	[[nodiscard]] std::size_t room_for(const Value& /*old*/, const Value* /*successor*/) const { return 1; }
	void reserve(std::size_t n) {
		if (*room + static_cast<std::ptrdiff_t>(n) > limit) {
			throw std::bad_alloc{};
		}
		*room += static_cast<std::ptrdiff_t>(n);
	}
	void retire(Value* old, const Value* successor) noexcept {
		retired->emplace_back(old->id, successor != nullptr ? successor->id : -1);
		--*room;
		delete old;
	}
};

/// A policy whose retire may throw: not a retire_policy.
struct Throws {
	[[nodiscard]] std::size_t room_for(const Value&, const Value*) const { return 1; }
	void reserve(std::size_t) {}
	void retire(Value*, const Value*) {}
};

using Pairs = std::vector<std::pair<int, int>>;

struct Rig {
	Pairs retired;
	std::ptrdiff_t room = 0;
	Publication<Value, Recorder> slot{Recorder{&retired, &room}};
};

std::unique_ptr<Value> value(int id) {
	return std::make_unique<Value>(Value{id});
}

const auto any = [](const Value&) { return true; };

/// Frees a Value and logs its id: a slot's deleter for a value made some other way than `new`.
struct LoggingDelete {
	static inline std::vector<int> freed;
	void operator()(Value* gone) const noexcept {
		freed.push_back(gone->id);
		delete gone; // NOLINT(cppcoreguidelines-owning-memory): the slot hands its deleter what it owns
	}
};

} // namespace

// clang-format off
describe publication("deluge.base.concurrency.Publication<T>", ${
	it("starts empty", _ {
		Rig rig;
		expect(rig.slot.current()).to_be_null();
		expect(rig.slot.staged()).to_be_null();
		expect(rig.slot.displaced_held()).to_be_false();
	});

	it("publishes, retiring the value it replaces with its successor named", _ {
		Rig rig;
		rig.slot.reserve_publish(nullptr);
		rig.slot.publish(value(1));
		rig.slot.reserve_publish(nullptr);
		rig.slot.publish(value(2));
		expect(rig.slot.current()->id).to_equal(2);
		expect(rig.retired).to_equal(Pairs{{1, 2}});
	});

	it("withdraws by publishing nothing", _ {
		Rig rig;
		rig.slot.publish(value(1));
		rig.slot.reserve_publish(nullptr);
		rig.slot.publish(nullptr);
		expect(rig.slot.current()).to_be_null();
		expect(rig.retired).to_equal(Pairs{{1, -1}});
	});

	it("changes nothing when there is no room", _ {
		Rig rig;
		rig.slot.publish(value(1));
		rig.room = 100;
		bool threw = false;
		try {
			rig.slot.reserve_publish(nullptr);
		} catch (const std::bad_alloc&) {
			threw = true;
		}
		expect(threw).to_be_true();
		expect(rig.slot.current()->id).to_equal(1);
		expect(rig.retired).to_equal(Pairs{});
	});

	it("lets the render take a staged successor it accepts", _ {
		Rig rig;
		rig.slot.publish(value(1));
		rig.slot.reserve_stage();
		rig.slot.stage(value(2));
		expect(rig.slot.take_staged([](const Value& v) { return v.id == 3; })).to_be_false();
		expect(rig.slot.current()->id).to_equal(1);
		expect(rig.slot.take_staged(any)).to_be_true();
		expect(rig.slot.current()->id).to_equal(2);
		expect(rig.slot.staged()).to_be_null();
		expect(rig.slot.displaced_held()).to_be_true();
		expect(rig.retired).to_equal(Pairs{});
	});

	it("retires what a take displaced, on the interaction tier", _ {
		Rig rig;
		rig.slot.publish(value(1));
		rig.slot.stage(value(2));
		(void)rig.slot.take_staged(any);
		rig.slot.reserve_displaced();
		rig.slot.retire_displaced();
		expect(rig.slot.displaced_held()).to_be_false();
		expect(rig.retired).to_equal(Pairs{{1, 2}});
	});

	it("shows what a take displaced until it is retired", _ {
		Rig rig;
		rig.slot.publish(value(1));
		rig.slot.stage(value(2));
		(void)rig.slot.take_staged(any);
		const int displaced = rig.slot.displaced() != nullptr ? rig.slot.displaced()->id : 0;
		rig.slot.reserve_displaced();
		rig.slot.retire_displaced();
		expect(std::pair{displaced, rig.slot.displaced() == nullptr}).to_equal(std::pair{1, true});
	});

	it("retires the displaced value, then an older successor, when it stages", _ {
		Rig rig;
		rig.slot.publish(value(1));
		rig.slot.stage(value(2));
		(void)rig.slot.take_staged(any); // 2 current, 1 displaced
		rig.slot.reserve_stage();
		rig.slot.stage(value(3));        // retires 1 (successor: 2, current)
		rig.slot.reserve_stage();
		rig.slot.stage(value(4));        // retires 3, never taken (successor: 2, current)
		expect(rig.retired).to_equal(Pairs{{1, 2}, {3, 2}});
		expect(rig.slot.staged()->id).to_equal(4);
	});

	it("discards a staged successor", _ {
		Rig rig;
		rig.slot.publish(value(1));
		rig.slot.stage(value(2));
		rig.slot.reserve_stage();
		rig.slot.discard_staged();
		expect(rig.slot.staged()).to_be_null();
		expect(rig.retired).to_equal(Pairs{{2, 1}});
	});

	it("hands a withdrawn value back unretired, for an out-of-memory path", _ {
		Rig rig;
		rig.slot.publish(value(1));
		const std::unique_ptr<Value> kept{rig.slot.withdraw_unretired()};
		expect(kept->id).to_equal(1);
		expect(rig.slot.current()).to_be_null();
		expect(rig.retired).to_equal(Pairs{});
	});

	it("releases everything to an owner that is going", _ {
		Rig rig;
		rig.slot.publish(value(1));
		rig.slot.stage(value(2));
		const auto released = rig.slot.release_all();
		const std::unique_ptr<Value> current{released.current};
		const std::unique_ptr<Value> staged{released.staged};
		expect(current->id).to_equal(1);
		expect(staged->id).to_equal(2);
		expect(released.displaced).to_be_null();
		expect(rig.slot.current()).to_be_null();
		expect(rig.slot.staged()).to_be_null();
	});

	it("frees what it still holds at its end with its deleter", _ {
		LoggingDelete::freed.clear();
		{
			Pairs retired;
			std::ptrdiff_t room = 0;
			Publication<Value, Recorder, LoggingDelete> slot{Recorder{&retired, &room}};
			slot.publish(Publication<Value, Recorder, LoggingDelete>::Owned{new Value{1}});
			slot.stage(Publication<Value, Recorder, LoggingDelete>::Owned{new Value{2}});
		}
		std::ranges::sort(LoggingDelete::freed); // in no promised order
		expect(LoggingDelete::freed).to_equal(std::vector<int>{1, 2});
	});

	it("accepts only a policy whose retire cannot fail", _ {
		static_assert(retire_policy<Recorder, Value>);
		static_assert(!retire_policy<Throws, Value>);
	});
});
// clang-format on

CPPSPEC_SPEC(publication)
