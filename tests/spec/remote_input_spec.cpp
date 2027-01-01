#include "hid/remote_control/remote_input.h"

#include "cppspec.hpp"
#include <cstdint>
#include <initializer_list>
#include <string>

namespace {
using namespace deluge::hid::remote_control;

// Writes down what it's told to do: "+5 " pressed, "-5 " released, "t2:3 " turned
struct Log final : Target {
	std::string log;
	bool ready = true;
	Input* reenter = nullptr;
	bool press(uint8_t control, bool on) override {
		if (reenter != nullptr) {
			Input* input = reenter;
			reenter = nullptr;
			while (input->doNext(*this) == Input::Result::DONE) {}
		}
		if (ready) {
			log += (on ? "+" : "-") + std::to_string(control) + " ";
		}
		return ready;
	}
	void turn(uint8_t encoder, int8_t amount) override {
		log += "t" + std::to_string(encoder) + ":" + std::to_string(amount) + " ";
	}
};

struct Rig {
	Input input{100};
	Log target;
	bool send(std::initializer_list<uint8_t> message, uint32_t now = 0) {
		return input.receive(message.begin(), message.size(), now);
	}
	std::string run() {
		target.log.clear();
		for (int32_t i = 0; i < 1000 && input.doNext(target) == Input::Result::DONE; i++) {}
		return target.log;
	}
};
} // namespace

// clang-format off
// NOLINTBEGIN
describe remote_input("remote_input", ${
	using namespace deluge::hid::remote_control;

	it("does things in the order they came", _ {
		Rig r;
		r.send({1, 2, 1, 1});
		r.send({3, 3, 63});
		r.send({2, 35, 1});
		r.send({1, 2, 1, 0});
		expect(r.run()).to_equal(std::string("+20 t3:-1 +179 -20 "));
	});

	it("refuses what's out of range or cut short", _ {
		Rig r;
		expect(r.send({1, 18, 0, 1})).to_be_false();
		expect(r.send({1, 0, 8, 1})).to_be_false();
		expect(r.send({1, 0, 0})).to_be_false();
		expect(r.send({2, 36, 1})).to_be_false();
		expect(r.send({3, 6, 65})).to_be_false();
		expect(r.send({9})).to_be_false();
		expect(r.send({})).to_be_false();
		expect(r.run()).to_equal(std::string(""));
	});

	it("only lets go of what it's holding", _ {
		Rig r;
		r.send({2, 0, 0});
		r.send({2, 1, 1});
		r.send({2, 1, 1});
		expect(r.run()).to_equal(std::string("+145 "));
		expect(r.input.isHeld(145)).to_be_true();
		expect(r.input.isHeld(144)).to_be_false();
	});

	it("tries again later, in the same order", _ {
		Rig r;
		r.send({2, 1, 1});
		r.send({2, 1, 0});
		r.target.ready = false;
		expect(r.run()).to_equal(std::string(""));
		expect(r.input.isHeld(145)).to_be_false();
		r.target.ready = true;
		expect(r.run()).to_equal(std::string("+145 -145 "));
	});

	it("doesn't repeat something that ends up back in the queue", _ {
		Rig r;
		r.send({2, 1, 1});
		r.send({2, 2, 1});
		r.target.reenter = &r.input;
		expect(r.run()).to_equal(std::string("+146 +145 "));
	});

	it("lets go of everything, even if that has to wait part way", _ {
		Rig r;
		r.send({2, 1, 1});
		r.send({2, 5, 1});
		r.run();
		r.send({4});
		r.target.log.clear();
		r.input.doNext(r.target);
		r.target.ready = false;
		r.input.doNext(r.target);
		r.target.ready = true;
		r.input.doNext(r.target);
		expect(r.target.log).to_equal(std::string("-145 -149 "));
		expect(r.run()).to_equal(std::string(""));
	});

	it("lets go once the computer's gone quiet", _ {
		Rig r;
		r.send({2, 1, 1}, 10);
		r.run();
		r.send({0}, 100);
		r.input.checkStillThere(199);
		expect(r.run()).to_equal(std::string(""));
		r.input.checkStillThere(200);
		expect(r.run()).to_equal(std::string("-145 "));
	});

	it("adds up turns that are waiting", _ {
		Rig r;
		for (int32_t i = 0; i < 200; i++) {
			r.send({3, 0, 65});
		}
		expect(r.run()).to_equal(std::string("t0:63 t0:63 t0:63 t0:11 "));
	});

	it("leaves nothing held if too much comes at once", _ {
		Rig r;
		r.send({2, 1, 1});
		r.run();
		for (uint8_t i = 0; i < 64; i++) {
			r.send({1, static_cast<uint8_t>(i % 18), static_cast<uint8_t>(i % 8), 1});
		}
		r.run();
		bool any = false;
		for (uint8_t i = 0; i < kNumControls; i++) {
			any |= r.input.isHeld(i);
		}
		expect(any).to_be_false();
	});
});
// NOLINTEND
// clang-format on

CPPSPEC_SPEC(remote_input)
