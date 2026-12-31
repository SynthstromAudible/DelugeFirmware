#include "hid/remote_control/panel.h"

#include "cppspec.hpp"
#include <array>
#include <cstdint>
#include <vector>

namespace {
using deluge::hid::remote_control::Panel;
using Bytes = std::vector<uint8_t>;

// What a computer makes of the messages
struct Viewer {
	uint8_t colours[18][8][3]{};
	Bytes leds, flashes;
	int32_t messages = 0;
	void read(Panel& panel) {
		uint8_t out[Panel::kMaxMessageLength];
		messages = 0;
		while (size_t length = panel.nextMessage(out)) {
			messages++;
			Bytes body(out + 1, out + length);
			if (out[0] == 0x44) {
				for (size_t i = 0; i < 48; i++) {
					colours[body[0] * 2 + i / 24][(i / 3) % 8][i % 3] = body[1 + i];
				}
			}
			else {
				(out[0] == 0x45 ? leds : flashes) = body;
			}
		}
	}
};

// Every pad different: red is the column, green the row (doubled, as they're halved when sent)
void fill(Panel& panel) {
	for (size_t pair = 0; pair < 9; pair++) {
		uint8_t colours[48];
		for (size_t i = 0; i < 16; i++) {
			colours[i * 3] = 2 * (pair * 2 + i / 8);
			colours[i * 3 + 1] = 2 * (i % 8);
			colours[i * 3 + 2] = 0;
		}
		panel.setColumnPair(pair, colours);
	}
}

bool is(Viewer const& v, size_t x, size_t y, uint8_t r, uint8_t g) {
	return v.colours[x][y][0] == r && v.colours[x][y][1] == g;
}
} // namespace

// clang-format off
// NOLINTBEGIN
describe remote_panel("remote_panel", ${
	it("sends each pad's colour, and only pairs of columns that change", _ {
		Panel panel;
		Viewer v;
		fill(panel);
		v.read(panel);
		bool good = true;
		for (size_t x = 0; x < 18; x++) {
			for (size_t y = 0; y < 8; y++) { good &= is(v, x, y, x, y); }
		}
		expect(good).to_be_true();
		fill(panel);
		v.read(panel);
		expect(v.messages).to_equal(0);
		uint8_t white[48];
		for (auto& c : white) { c = 255; }
		panel.setColumnPair(3, white);
		v.read(panel);
		expect(v.messages).to_equal(1);
		expect(is(v, 7, 7, 127, 127)).to_be_true();
	});

	it("keeps dim pads lit", _ {
		Panel panel;
		Viewer v;
		uint8_t dim[48]{};
		dim[0] = 1;
		panel.setColumnPair(0, dim);
		v.read(panel);
		expect(is(v, 0, 0, 1, 0)).to_be_true();
	});

	it("follows horizontal scrolling, leaving the sidebar and other rows alone", _ {
		Panel panel;
		Viewer v;
		fill(panel);
		panel.setupHorizontalScroll(true, false);
		panel.scrollRow(2, 100, 0, 0);
		v.read(panel);
		expect(is(v, 0, 2, 1, 2)).to_be_true();
		expect(is(v, 15, 2, 50, 0)).to_be_true();
		expect(is(v, 16, 2, 16, 2)).to_be_true();
		expect(is(v, 0, 3, 0, 3)).to_be_true();
		panel.setupHorizontalScroll(false, true);
		panel.scrollRow(3, 100, 0, 0);
		v.read(panel);
		expect(is(v, 0, 3, 50, 0)).to_be_true();
		expect(is(v, 17, 3, 16, 3)).to_be_true();
	});

	it("follows vertical scrolling", _ {
		Panel panel;
		Viewer v;
		uint8_t row[54];
		for (auto& c : row) { c = 100; }
		fill(panel);
		panel.scrollVertically(true, row);
		v.read(panel);
		expect(is(v, 4, 0, 4, 1)).to_be_true();
		expect(is(v, 17, 7, 50, 50)).to_be_true();
		panel.scrollVertically(false, row);
		v.read(panel);
		expect(is(v, 4, 1, 4, 1)).to_be_true();
		expect(is(v, 4, 0, 50, 50)).to_be_true();
	});

	it("sends the LEDs", _ {
		Panel panel;
		Viewer v;
		panel.setLed(0, true);
		panel.setLed(8, true);
		panel.setLed(35, true);
		panel.setKnobLeds(1, {255, 128, 1, 0});
		v.read(panel);
		expect(v.leds == Bytes({1, 2, 0, 0, 0, 1, 0, 0, 0, 0, 127, 64, 1, 0})).to_be_true();
		panel.setLed(8, true);
		v.read(panel);
		expect(v.messages).to_equal(0);
	});

	it("sends flashes once, and only while something's watching", _ {
		Panel panel;
		Viewer v;
		panel.flash(5, 0);
		panel.setMirroring(true);
		panel.flash(127, 1);
		panel.flash(128, 1);
		v.read(panel);
		expect(v.flashes == Bytes({127, 1})).to_be_true();
		for (int32_t i = 0; i < 100; i++) { panel.flash(1, 0); }
		v.read(panel);
		expect(v.flashes.size()).to_equal(Panel::kMaxFlashes * 2);
		v.read(panel);
		expect(v.messages).to_equal(0);
	});

	it("sends everything again when asked", _ {
		Panel panel;
		Viewer v;
		v.read(panel);
		expect(v.messages).to_equal(0);
		panel.sendEverything();
		v.read(panel);
		expect(v.messages).to_equal(10);
	});
});
// NOLINTEND

CPPSPEC_SPEC(remote_panel)
