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

// A param set is freed at once, so it must be out of the render's reach when it is destroyed (LanePublication::gone):
// its manager lets go of it first, and the player bound to it is let go of before it is freed. The render reaches an
// owner's held sets through their manager while the published snapshot still names the owner, as it did the replaced
// default synth's at boot, when a block landing mid-teardown bound a set already freed.

#include "definitions_cxx.hpp"
#include "libdeluge/audio_io.h"
#include "memory/general_memory_allocator.h"
#include "model/project_bridge/param_held.h"
#include "model/song/song.h"
#include "modulation/params/param_collection.h"
#include "modulation/params/param_manager.h"
#include "processing/players/binding.h"
#include "processing/players/played_set.h"
#include "processing/players/player_block.h"
#include "processing/sound/sound.h"
#include "processing/sound/sound_drum.h"

#include "project/lane_play.h"
#include "support/song_fixture.h"

#include "cppspec.hpp"

namespace {

/// Lets the render begin @p blocks blocks.
void render_blocks(int blocks) {
	for (int block = 0; block < blocks; block++) {
		deluge_audio_await_block();
	}
}

/// A binding that notes, when its set goes, whether the set's manager still names any set, and any main set: what a
/// render block landing then would find.
class TeardownProbe final : public deluge::players::Binding {
public:
	explicit TeardownProbe(ParamManager& manager) : manager_(manager) {}

	void sourceGone(const ParamCollection& /*collection*/) override {
		gone_ = true;
		named_any_ = manager_.containsAnyParamCollectionsIncludingExpression();
		named_main_ = manager_.containsAnyMainParamCollections();
	}
	std::optional<int32_t> advance(const deluge::players::Advance& /*advance*/) override { return std::nullopt; }
	bool has_automation() override { return false; }
	void schedule_now(const ParamCollection& /*collection*/) override {}
	void pingponged(const ParamCollection& /*collection*/) override {}
	void schedule_all_now() override {}
	void sought(const ParamCollection& /*collection*/, int32_t /*key*/,
	            const deluge::project::lane_play::Context& /*where*/) override {}
	void grabbed(const ParamCollection& /*collection*/, int32_t /*key*/, int32_t /*pos*/, int32_t /*length*/) override {
	}
	[[nodiscard]] std::optional<int32_t> played(const ParamCollection& /*collection*/, int32_t /*key*/) const override {
		return std::nullopt;
	}
	[[nodiscard]] bool overriding(const ParamCollection& /*collection*/, int32_t /*key*/) const override {
		return false;
	}
	void apply(const deluge::players::PlayerCommand& /*command*/) override {}

	[[nodiscard]] bool gone() const { return gone_; }
	[[nodiscard]] bool named_any() const { return named_any_; }
	[[nodiscard]] bool named_main() const { return named_main_; }

private:
	ParamManager& manager_;
	bool gone_ = false;
	bool named_any_ = true;
	bool named_main_ = true;
};

/// A drum in no song, holding a clipless set: the render reaches it through nothing but its player. Null when the set
/// could not be made.
SoundDrum* make_held_drum() {
	ParamManagerForTimeline params;
	if (params.setupWithPatching() != Error::NONE) {
		return nullptr;
	}
	Sound::initParams(&params);
	void* memory = GeneralMemoryAllocator::get().alloc(sizeof(SoundDrum));
	auto* drum = new (memory) SoundDrum();
	deluge::bridge::hold_params(*drum, nullptr, &params, true);
	return drum;
}

void destroy_drum(SoundDrum* drum) {
	drum->~SoundDrum();
	GeneralMemoryAllocator::get().dealloc(drum);
}

} // namespace

// clang-format off
describe param_set_teardown("a param set leaves the render's reach before it is freed", ${
	it("names no set from its manager once the first of them is being destroyed", _ {
		ParamManagerForTimeline manager;
		expect(manager.setupWithPatching()).to_equal(Error::NONE);
		TeardownProbe probe{manager};
		manager.getUnpatchedParamSet()->setBinding(&probe);

		manager.destructAndForgetParamCollections();

		expect(probe.gone()).to_be_true();
		expect(probe.named_any()).to_be_false();
	});

	it("names no main set from its manager once the first of them is being destroyed", _ {
		ParamManagerForTimeline manager;
		expect(manager.setupWithPatching()).to_equal(Error::NONE);
		TeardownProbe probe{manager};
		manager.getUnpatchedParamSet()->setBinding(&probe);

		manager.destructAndForgetMainParamCollections();

		expect(probe.gone()).to_be_true();
		expect(probe.named_main()).to_be_false();
	});

	it("lets go of the player bound to a dropped held set before the set is freed", _ {
		deluge::ui::scenes::spec::SongFixture f = deluge::ui::scenes::spec::make_kit_song();
		Song* const saved = currentSong;
		deluge::ui::scenes::spec::make_current(f.song);
		render_blocks(1);
		SoundDrum* drum = make_held_drum();
		expect(drum).not_().to_be_null();
		deluge::players::bindTo(drum->player(), drum->clipless_params(), false, deluge::players::Position{},
		                        std::nullopt);
		expect(drum->player().bound()).to_be_true();

		deluge::bridge::drop_held_params(*drum);

		expect(drum->player().bound()).to_be_false();
		expect(drum->clipless_params()).to_be_null();
		destroy_drum(drum);
		deluge::ui::scenes::spec::make_current(saved);
	});
});
// clang-format on

CPPSPEC_SPEC(param_set_teardown)
