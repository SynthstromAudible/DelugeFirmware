/// @file
/// @brief The three `Kind::Range` items -- `default_tempo`, `default_swing_amount`, `default_key`: their table, their
///        storage in `FlashStorage::defaultRanges`, and their panels.
///
/// `RangeStorageGuard` restores whatever the process had before, so no example leaks into the next.

#include "base/notify/notice_queue.h"
#include "gui/l10n/language.h"
#include "gui/l10n/strings.h"
#include "gui/ui/menu_view_of.h"
#include "gui/ui/shell_host/host_ports.h"
#include "libdeluge/board.h"
#include "model/song/song.h"
#include "project/song.h"
#include "storage/flash_storage.h"
#include "support/mocks/fake_surfaces.h"
#include "support/song_fixture.h"
#include "ui/scenes/menu/bindings.h"
#include "ui/scenes/menu/context.h"
#include "ui/scenes/menu/menu_scene.h"
#include "ui/scenes/menu/node.h"
#include "ui/scenes/menu/node_id.h"
#include "ui/scenes/menu/nodes/nodes.h"
#include "ui/scenes/menu/nodes/settings.h"
#include "ui/scenes/profile.h"
#include "ui/scenes/registry.h"
#include "ui/shell/profile.h"
#include "ui/shell/profiles/deluge.h"
#include "ui/shell/router.h"
#include "ui/shell/scene.h"
#include "ui/shell/shell.h"
#include "ui/widgets/core/style.h"
#include "ui/widgets/oled/value_steps.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <fstream>
#include <set>
#include <span>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "support/menu_context.h"
#include "support/spec_main.h"
#include "unit/ui/gfx/support/golden.h"

import deluge.music.core;

#include "cppspec.hpp"

using namespace deluge::ui::scenes;
using deluge::l10n::String;
using deluge::ui::scenes::menu::MenuContext;
using deluge::ui::scenes::menu::Node;
using deluge::ui::shell::BoardProfile;
using deluge::ui::shell::SceneId;
using deluge::ui::shell::SceneKind;
using deluge::ui::shell::Shell;
using deluge::ui::shell::ShellConfig;
using deluge::ui::widgets::oled::RangeEdge;

namespace {

namespace nodes = deluge::ui::scenes::menu::nodes;

void select_language() {
	deluge::l10n::chosenLanguage = &deluge::l10n::built_in::english;
	deluge::base::notify::Notice discard;
	while (deluge::base::notify::notices().pop(discard)) {}
}

constexpr const Node* kRoots[] = {&nodes::root_settings};

/// @brief A context over the host's ports alone: what the range nodes read their DEVICE rows through.
MenuContext host_context() {
	MenuContext ctx{};
	ctx.ports = deluge::gui::shell_host::host_ports();
	return ctx;
}

/// @brief Saves and restores every `FlashStorage::defaultRanges` slot, plus the global the comparisons steer.
///
/// An example that moved one and did not put it back would steer the next one.
struct RangeStorageGuard {
	std::array<FlashStorage::DefaultRange, FlashStorage::NUM_DEFAULT_RANGE_SLOTS> saved{};

	RangeStorageGuard() {
		for (size_t i = 0; i < saved.size(); i++) {
			saved[i] = FlashStorage::defaultRanges[i];
		}
	}
	RangeStorageGuard(const RangeStorageGuard&) = delete;
	RangeStorageGuard& operator=(const RangeStorageGuard&) = delete;
	~RangeStorageGuard() {
		for (size_t i = 0; i < saved.size(); i++) {
			FlashStorage::defaultRanges[i] = saved[i];
		}
	}
};

/// C major: a key spelled with sharps.
deluge::music::Key c_major_key() {
	deluge::music::Key key;
	key.mode = deluge::music::PitchClassSet{0, 2, 4, 5, 7, 9, 11};
	return key;
}

struct Rig {
	spec::SongFixture song = spec::make_synth_song();
	const BoardProfile& profile;
	deluge::ui::shell::SceneRegistry reg = scene_registry();
	uitest::FakeSurfaceSet fake;
	Shell shell{fake, profile, reg, deluge::ui::shell::Services{}, ShellConfig{}};

	Rig(const Rig&) = delete;
	Rig& operator=(const Rig&) = delete;

	/// @brief Tear the stack down, so every scene's `on_exit` always runs.
	///
	/// `MenuScene` is a process singleton (`ui/shell/scene.h`'s `SceneState` cache): an example that
	/// left it -- or anything pushed above it -- on the stack would make the NEXT example's
	/// `on_enter` see stale state instead of a fresh one, the cross-contamination
	/// `support/recorder_scene_fixtures.h`'s `~Rig` was written to stop (a leaked recorder there makes the next
	/// `on_enter` refuse outright and fails every later example). Popping
	/// unconditionally means every example starts from the same place whatever the one before it did.
	~Rig() {
		while (shell.stack().depth() > 0) {
			shell.stack().pop(SceneKind::Null);
		}
		menu_scene().reset_process_state(); // each example starts with the rows a boot has
	}

	explicit Rig(const DelugeBoard& board = deluge::ui::shell::kDelugeBoard, const BoardProfile& p = deluge_profile())
	    : profile(p), fake(board, p) {}

	MenuContext open(const Node& root) {
		const MenuContext ctx = spec::ctx_of(*song.song, deluge::gui::menuViewOf(song.clip), 0, false, false, false,
		                                     /*kit_global_fx=*/false);
		(void)menu::assign_node_ids(kRoots);
		menu_scene().open(root, ctx);
		shell.init(SceneId{SceneKind::FirstApp, menu::node_id(root)});
		return ctx;
	}
};

/// @brief A 128x64 single-panel board, so the same scene is recorded at the other shipped panel
///        geometry too -- `menu_scene_spec.cpp`'s `board_64` helpers, and the same rule: the 48/64
///        split comes from `BoardProfile::style_by_index`, not from a switch inside the scene.
constexpr DelugeDisplayDesc kDisplays64[] = {{128, 64, 0}};

DelugeBoard board_64() {
	DelugeBoard b = deluge::ui::shell::kDelugeBoard;
	b.display_height = 64;
	b.display_count = 1;
	b.displays = kDisplays64;
	return b;
}

const BoardProfile& profile_64() {
	static const BoardProfile p = [] {
		static constexpr const deluge::ui::widgets::core::Style* kStyles[] = {
		    &deluge::ui::widgets::core::kDelugeStyle64};
		BoardProfile q = deluge_profile();
		q.style_by_index = kStyles;
		return q;
	}();
	return p;
}

menu::MenuScene& scene() {
	return menu_scene();
}

/// @brief Which `FlashStorage::defaultRanges` slot a node's lower end reads, and which its upper end reads, each read
///        through the node's own rows so this cannot disagree with the table.
std::pair<int, int> slots_of(const Node& node) {
	// Probe: park a unique value in each slot's fields, ask the node, and see which one it answered with. Beats a
	// hand-written node -> slot table, which is the thing under test.
	RangeStorageGuard guard;
	const MenuContext ctx = host_context();
	for (uint8_t i = 0; i < FlashStorage::NUM_DEFAULT_RANGE_SLOTS; i++) {
		FlashStorage::defaultRanges[i] = {.lower = 1000 + i, .upper = 2000 + i};
	}
	return {menu::bindings::read(node, ctx) - 1000, menu::bindings::read_upper(node, ctx) - 2000};
}

/// @brief What the port blitted to the Main surface, as a PBM.
std::string port_panel_pbm(Rig& r) {
	return r.fake.pbm(0);
}

} // namespace

// clang-format off
describe menu_range_tables("scenes::menu Kind::Range -- the table", $ {
	it("has exactly three consumers in the whole tree, by identity", _ {
		// The rule is "a kind exists only if at least 3 items use it". Three is what justifies
		// `Kind::Range`, so three is what the tree must hold -- asserted as a *set of nodes*, not a count with slack: a fourth range item added
		// without revisiting the rule fails here, and so does one of these three quietly reverting to
		// `Kind::Custom`.
		select_language();
		const uint16_t assigned = menu::assign_node_ids(nodes::kAllRoots);
		std::set<const Node*> found;
		for (uint16_t id = 1; id <= assigned; id++) {
			const Node* n = menu::node_by_id(id);
			if (n != nullptr && n->kind == menu::Kind::Range) {
				found.insert(n);
			}
		}
		const std::set<const Node*> expected{&nodes::default_tempo, &nodes::default_swing_amount,
		                                     &nodes::default_key};
		expect(found).to_equal(expected);
		expect(static_cast<int>(found.size())).to_equal(3);
	});

	it("gives each node a spec, and points both ends of each at its own storage slot", _ {
		// The lookalike-mapping trap: three nodes, three near-identical specs. Probed, not asserted
		// from a hand-written table -- and then the probe result is checked against a single
		// transposition of itself, so an all-zero answer cannot pass.
		const Node* order[] = {&nodes::default_tempo, &nodes::default_swing_amount, &nodes::default_key};
		std::vector<int> observed;
		for (const Node* n : order) {
			expect(n->bind.range_spec).not_().to_be_null();
			expect(n->bind.range_spec->format).not_().to_be_null();
			expect(n->bind.range_spec->upper_path.text().empty()).to_be_false();
			const auto [lower, upper] = slots_of(*n);
			expect(upper).to_equal(lower);
			observed.push_back(lower);
		}
		const std::vector<int> expected{FlashStorage::DEFAULT_RANGE_TEMPO, FlashStorage::DEFAULT_RANGE_SWING_AMOUNT,
		                                FlashStorage::DEFAULT_RANGE_KEY};
		expect(observed).to_equal(expected);
		std::vector<int> swapped = observed;
		std::swap(swapped[0], swapped[2]);
		expect(swapped).not_().to_equal(expected);
	});

	it("reads and writes FlashStorage::defaultRanges through its DEVICE rows, both ends", _ {
		RangeStorageGuard guard;
		const MenuContext ctx = host_context();
		FlashStorage::defaultRanges[FlashStorage::DEFAULT_RANGE_TEMPO] = {.lower = 77, .upper = 188};
		expect(menu::bindings::read(nodes::default_tempo, ctx)).to_equal(77);
		expect(menu::bindings::read_upper(nodes::default_tempo, ctx)).to_equal(188);
		menu::bindings::write(nodes::default_tempo, ctx, 100);
		menu::bindings::write_upper(nodes::default_tempo, ctx, 200);
		expect(FlashStorage::defaultRanges[FlashStorage::DEFAULT_RANGE_TEMPO].lower).to_equal(100);
		expect(FlashStorage::defaultRanges[FlashStorage::DEFAULT_RANGE_TEMPO].upper).to_equal(200);
	});

	it("shows an end the flash holds past the range as it is, as main's widget does", _ {
		// Main's `IntegerRange` and `KeyRange` show `lower`/`upper` as they hold them; only a turn clamps. A flash byte
		// can hold anything.
		RangeStorageGuard guard;
		const MenuContext ctx = host_context();
		FlashStorage::defaultRanges[FlashStorage::DEFAULT_RANGE_TEMPO] = {.lower = 250, .upper = 30};
		expect(menu::bindings::read(nodes::default_tempo, ctx)).to_equal(250);
		expect(menu::bindings::read_upper(nodes::default_tempo, ctx)).to_equal(30);
	});
});

describe menu_range_pixels("scenes::menu Kind::Range -- pixels", $ {

	it("records the goldens at both panel geometries", _ {
		select_language();
		{
			RangeStorageGuard guard;
			FlashStorage::defaultRanges[FlashStorage::DEFAULT_RANGE_TEMPO] = {.lower = 90, .upper = 150};
			Rig r;
			(void)r.open(nodes::default_tempo);
			r.shell.tick(5);   // enter_leaf seeds LEFT on a split pair
			r.shell.tick(15);
			expect_golden(self, "ui/menu/menu_default_tempo_48.pbm", r.fake.pbm(0));

			Rig r64{board_64(), profile_64()};
			FlashStorage::defaultRanges[FlashStorage::DEFAULT_RANGE_TEMPO] = {.lower = 90, .upper = 150};
			(void)r64.open(nodes::default_tempo);
			r64.shell.tick(5);
			r64.shell.tick(15);
			expect_golden(self, "ui/menu/menu_default_tempo_64.pbm", r64.fake.pbm(0));
		}
		{
			RangeStorageGuard guard;
			FlashStorage::defaultRanges[FlashStorage::DEFAULT_RANGE_KEY] = {.lower = 1, .upper = 4};
			Rig k;
			// The key's ends are spelled as the song's key is (main #5345): C major, so with sharps
			k.song.song->project.scale.key = c_major_key();
			(void)k.open(nodes::default_key);
			k.shell.tick(5);
			k.shell.tick(15);
			expect_golden(self, "ui/menu/menu_default_key_48.pbm", k.fake.pbm(0));

			Rig k64{board_64(), profile_64()};
			FlashStorage::defaultRanges[FlashStorage::DEFAULT_RANGE_KEY] = {.lower = 1, .upper = 4};
			k64.song.song->project.scale.key = c_major_key();
			(void)k64.open(nodes::default_key);
			k64.shell.tick(5);
			k64.shell.tick(15);
			expect_golden(self, "ui/menu/menu_default_key_64.pbm", k64.fake.pbm(0));
		}
	});

	it("is byte-identical after twenty quiet ticks, and moves no value", _ {
		select_language();
		RangeStorageGuard guard;
		FlashStorage::defaultRanges[FlashStorage::DEFAULT_RANGE_TEMPO] = {.lower = 90, .upper = 150};
		Rig r;
		(void)r.open(nodes::default_tempo);
		r.shell.tick(5);
		const std::string first = port_panel_pbm(r);
		for (uint32_t t = 1; t <= 20; t++) {
			r.shell.tick(5 + t * 15);
			expect(port_panel_pbm(r)).to_equal(first);
		}
		expect(FlashStorage::defaultRanges[FlashStorage::DEFAULT_RANGE_TEMPO].lower).to_equal(90);
		expect(FlashStorage::defaultRanges[FlashStorage::DEFAULT_RANGE_TEMPO].upper).to_equal(150);
		expect(scene().next_timer().has_value()).to_be_false();
	});
});

// clang-format on

DELUGE_SPEC(menu_ranges_spec, menu_range_tables, menu_range_pixels)
