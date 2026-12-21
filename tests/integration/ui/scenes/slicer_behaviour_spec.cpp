/// @file
/// @brief What the slicer does to its slice table, its mode and the drum through the board's encoders, buttons and
///        pads: the REGION clip count and its wrap, the MANUAL table's moves, fences, transposes and deletes.

#include "fake_slice_ops.h"
#include "ui/scenes/slicing/slicer_scene.h"

#include "ui/shell/profile.h"
#include "ui/shell/scene.h"
#include "ui/shell/shell.h"

#include "hid/display/display.h"

#include "support/popup_capture.h"
#include "support/slicer_scene_fixtures.h"

// NOT `support/card_access.h`; the omission is deliberate. Nothing here drives a listing, and the
// card-touching half of `SliceCore::do_slice` is behind `SliceOps::commit`, whose fake performs no
// I/O. `SdRoot` would assert a card touch that does not happen, as `QuietAudio` would a hold on the
// audio routine nothing here needs.

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <span>
#include <utility>

#include "cppspec.hpp"
#include "support/spec_main.h"

import deluge.ui.gfx.grid.pad_grid;

using deluge::ui::gfx::Color;

using namespace deluge::ui::scenes;
using deluge::ui::scenes::slicing::kSlicerSceneKind;
using deluge::ui::scenes::slicing::Mode;
using deluge::ui::scenes::slicing::slicer_scene;
using deluge::ui::scenes::slicing::SlicerScene;
using deluge::ui::shell::BoardProfile;
using deluge::ui::shell::SceneId;
using deluge::ui::shell::SceneKind;
using deluge::ui::shell::Shell;
using deluge::ui::shell::ShellConfig;
namespace sf = deluge::ui::scenes::spec::slicer_fx;
using sf::FakeOps;
using sf::kNumClusters;
using sf::kSampleLength;
using sf::Rig;
using sf::seed_port;

namespace {

/// @brief Turn the REGION count to @p target in steps the encoder edge count can carry, one detent per step past
///        the wrap's edges so each landing is exact.
void count_to(Rig& r, int32_t target, uint32_t& at) {
	while (slicer_scene().num_clips() != target) {
		const int32_t gap = target - slicer_scene().num_clips();
		const int32_t step = std::clamp(gap, -60, 60);
		r.turn_select(step, at);
		r.settle(at);
		at += 2;
	}
}

/// @return The start positions of the first @p n slices.
std::vector<int32_t> starts(int32_t n) {
	std::vector<int32_t> v;
	for (int32_t i = 0; i < n; i++) {
		v.push_back(slicer_scene().slice(i).start_pos);
	}
	return v;
}

} // namespace

// clang-format off
describe slicer_behaviour("the slicer, through the board", $ {

	before_each([] {
		if (display == nullptr) {
			display = &deluge::ui::scenes::spec::quiet_display();
		}
	});

	// Rules from origin/main:src/deluge/gui/ui/slicer.cpp (selectEncoderAction, horizontalEncoderAction,
	// verticalEncoderAction, buttonAction, padAction).

	it("steps the REGION clip count one per detent", _ {
		Rig r;
		r.open();
		r.tick(0);
		const int32_t start = slicer_scene().num_clips();
		r.turn_select(1, 10);
		r.settle(10);
		r.turn_select(3, 20);
		r.settle(20);
		expect(slicer_scene().num_clips()).to_equal(start + 4);
		r.turn_select(-2, 30);
		r.settle(30);
		expect(slicer_scene().num_clips()).to_equal(start + 2);
	});

	it("wraps the REGION count from 256 up to 2 and from 2 down to 256, one detent at a time", _ {
		Rig r;
		r.open();
		r.tick(0);
		uint32_t at = 10;
		count_to(r, 256, at);
		r.turn_select(1, at);
		r.settle(at);
		expect(slicer_scene().num_clips()).to_equal(2);
		at += 2;
		r.turn_select(-1, at);
		r.settle(at);
		expect(slicer_scene().num_clips()).to_equal(256);
	});

	it("does not wrap a multi-detent turn that steps over the edge", _ {
		Rig r;
		r.open();
		r.tick(0);
		uint32_t at = 10;
		count_to(r, 256, at);
		r.turn_select(2, at);
		r.settle(at);
		expect(slicer_scene().num_clips()).to_equal(258);
	});

	it("lets a fast turn carry the REGION count below one, as main's equality test does", _ {
		Rig r;
		r.open();
		r.tick(0);
		const int32_t start = slicer_scene().num_clips();
		r.turn_select(-(start + 4), 10);
		r.settle(10);
		expect(slicer_scene().num_clips()).to_equal(-4);
	});

	it("never adds a manual slice on the select encoder, and a turn down removes them", _ {
		Rig r;
		r.open();
		slicer_scene().set_mode(Mode::Manual);
		r.tick(0);
		r.turn_horizontal(3, 5); // slice 0 leaves the start of the sample
		r.settle(5);
		seed_port({100000, 200000, 300000});
		expect(slicer_scene().num_manual_slices()).to_equal(4);
		r.turn_select(5, 10);
		r.settle(10);
		expect(slicer_scene().num_manual_slices()).to_equal(4);
		r.turn_select(-1, 20);
		r.settle(20);
		expect(slicer_scene().num_manual_slices()).to_equal(3);
		expect(slicer_scene().current_slice()).to_be_less_than(3, "the cursor stays on a slice that exists");
		r.turn_select(-60, 30);
		r.settle(30);
		expect(slicer_scene().num_manual_slices()).to_equal(1, "the table floors at one slice");
		expect(slicer_scene().slice(0).start_pos).to_equal(0, "the one slice left starts at the sample's start");
		expect(slicer_scene().current_slice()).to_equal(0);
	});

	it("places tapped slices in ascending order whatever order they were tapped in", _ {
		Rig r;
		r.open();
		slicer_scene().set_mode(Mode::Manual);
		r.tick(0);
		seed_port({300000, 100000, 200000, 50000});
		expect(slicer_scene().num_manual_slices()).to_equal(5);
		expect(starts(5)).to_equal(std::vector<int32_t>{0, 50000, 100000, 200000, 300000});
	});

	it("leaves the horizontal encoder alone in REGION mode", _ {
		Rig r;
		r.open();
		r.tick(0);
		r.turn_horizontal(5, 10);
		r.settle(10);
		expect(slicer_scene().slice(0).start_pos).to_equal(0);
	});

	it("moves the current slice's start 100 samples a detent, or 10 with shift held", _ {
		Rig r;
		r.open();
		slicer_scene().set_mode(Mode::Manual);
		r.tick(0);
		r.turn_horizontal(3, 10);
		r.settle(10);
		r.turn_horizontal(-1, 20);
		r.settle(20);
		expect(slicer_scene().slice(0).start_pos).to_equal(200);
		r.shift(true, 30);
		r.settle(30);
		r.turn_horizontal(3, 40);
		r.settle(40);
		r.shift(false, 50);
		r.settle(50);
		expect(slicer_scene().slice(0).start_pos).to_equal(230);
	});

	it("keeps a slice's start inside the sample", _ {
		Rig r;
		r.open();
		slicer_scene().set_mode(Mode::Manual);
		r.tick(0);
		r.turn_horizontal(-5, 10);
		r.settle(10);
		expect(slicer_scene().slice(0).start_pos).to_equal(0);
		for (int32_t i = 0; i < 90; i++) {
			const uint32_t at = 20 + static_cast<uint32_t>(i) * 2;
			r.turn_horizontal(60, at);
			r.settle(at);
		}
		expect(static_cast<int64_t>(slicer_scene().slice(0).start_pos)).to_equal(static_cast<int64_t>(kSampleLength));
	});

	it("stops an interior slice one sample short of each neighbour", _ {
		Rig r;
		FakeOps ops;
		slicer_scene().set_ops(&ops);
		r.open();
		slicer_scene().set_mode(Mode::Manual);
		r.tick(0);
		seed_port({100000, 200000, 300000});
		r.pad(1, 0, 64, 10); // slice 1 under the cursor
		r.settle(10);
		r.pad(1, 0, 0, 12);
		r.settle(12);
		expect(slicer_scene().current_slice()).to_equal(1);
		for (int32_t i = 0; i < 40; i++) {
			const uint32_t at = 20 + static_cast<uint32_t>(i) * 2;
			r.turn_horizontal(60, at);
			r.settle(at);
		}
		expect(slicer_scene().slice(1).start_pos).to_equal(200000 - 1);
		for (int32_t i = 0; i < 80; i++) {
			const uint32_t at = 200 + static_cast<uint32_t>(i) * 2;
			r.turn_horizontal(-60, at);
			r.settle(at);
		}
		expect(slicer_scene().slice(1).start_pos).to_equal(0 + 1);
	});

	it("transposes the current slice only, and holds it within two octaves each way", _ {
		Rig r;
		FakeOps ops;
		slicer_scene().set_ops(&ops);
		r.open();
		slicer_scene().set_mode(Mode::Manual);
		r.tick(0);
		seed_port({100000});
		r.turn_vertical(5, 10);
		r.settle(10);
		expect(slicer_scene().slice(0).transpose).to_equal(5);
		r.turn_vertical(60, 20);
		r.settle(20);
		expect(slicer_scene().slice(0).transpose).to_equal(24);
		r.turn_vertical(-60, 30);
		r.settle(30);
		r.turn_vertical(-60, 40);
		r.settle(40);
		expect(slicer_scene().slice(0).transpose).to_equal(-24);
		expect(slicer_scene().slice(1).transpose).to_equal(0);
	});

	it("leaves the vertical encoder alone in REGION mode", _ {
		Rig r;
		r.open();
		r.tick(0);
		r.turn_vertical(5, 10);
		r.settle(10);
		expect(slicer_scene().slice(0).transpose).to_equal(0);
	});

	it("switches REGION and MANUAL on the X encoder button, silencing the drum each time", _ {
		Rig r;
		FakeOps ops;
		slicer_scene().set_ops(&ops);
		r.open();
		r.tick(0);
		expect(static_cast<int>(slicer_scene().mode())).to_equal(static_cast<int>(Mode::Region));
		r.x_enc(true, 10);
		r.settle(10);
		expect(static_cast<int>(slicer_scene().mode())).to_equal(static_cast<int>(Mode::Manual));
		r.x_enc(false, 20);
		r.x_enc(true, 30);
		r.settle(30);
		expect(static_cast<int>(slicer_scene().mode())).to_equal(static_cast<int>(Mode::Region));
		expect(ops.kill_voices_calls).to_equal(2);
		expect(ops.stop_previewing_calls).to_equal(1, "only the way into MANUAL stops a preview");
	});

	it("tells the transpose of the current slice on the Y encoder button in MANUAL, and nothing in REGION", _ {
		{
			Rig r;
			FakeOps ops;
			slicer_scene().set_ops(&ops);
			r.open();
			r.tick(0);
			r.y_enc(true, 10);
			r.settle(10);
			expect(r.popup()).to_equal(std::string{});
		}
		Rig r;
		FakeOps ops;
		slicer_scene().set_ops(&ops);
		r.open();
		slicer_scene().set_mode(Mode::Manual);
		r.tick(0);
		r.turn_vertical(-7, 10);
		r.settle(10);
		r.y_enc(true, 20);
		r.settle(20);
		expect(r.popup().find("-7")).not_().to_equal(std::string::npos);
	});

	it("deletes the slice whose pad is held on SAVE, keeping the rest in order", _ {
		Rig r;
		FakeOps ops;
		slicer_scene().set_ops(&ops);
		r.open();
		slicer_scene().set_mode(Mode::Manual);
		r.tick(0);
		seed_port({100000, 200000, 300000});
		r.pad(2, 0, 64, 10);
		r.settle(10);
		r.save(true, 20);
		r.settle(20);
		expect(slicer_scene().num_manual_slices()).to_equal(3);
		expect(starts(3)).to_equal(std::vector<int32_t>{0, 100000, 300000});
	});

	it("deletes nothing on SAVE when no slice pad is held", _ {
		Rig r;
		FakeOps ops;
		slicer_scene().set_ops(&ops);
		r.open();
		slicer_scene().set_mode(Mode::Manual);
		r.tick(0);
		seed_port({100000, 200000, 300000});
		r.pad(2, 0, 64, 10);
		r.settle(10);
		r.pad(2, 0, 0, 12);
		r.settle(12);
		r.save(true, 20);
		r.settle(20);
		expect(slicer_scene().num_manual_slices()).to_equal(4);
	});

	it("floors the table at one slice, cursor on it, when the last placed slice is deleted", _ {
		Rig r;
		FakeOps ops;
		slicer_scene().set_ops(&ops);
		r.open();
		slicer_scene().set_mode(Mode::Manual);
		r.tick(0);
		seed_port({100000});
		r.pad(1, 0, 64, 10);
		r.settle(10);
		r.save(true, 20);
		r.settle(20);
		expect(slicer_scene().num_manual_slices()).to_equal(1);
		expect(slicer_scene().current_slice()).to_equal(0);
	});
});
// clang-format on

DELUGE_SPEC(slicer_behaviour_spec, slicer_behaviour)
