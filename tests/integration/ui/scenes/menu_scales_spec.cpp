/// @file
/// @brief The two preset-scale checklists -- `active_scales` and `default_active_scale` -- against the reference rows
///        `tests/golden/ui/menu_oracle/menu_scales.tsv` and `pixels/menu_scales_*.pbm` hold for main's
///        `ActiveScaleMenu`.
///
/// Every comparison drives the port through a real `Shell` and the real input path from its own copy of the same
/// sentinel bitset, and compares what it left with the frozen answer main gave.
///
/// The trap this spec is shaped against is the one that matters for a *pair* of near-identical items: `active_scales`
/// edits the song's bitset and `default_active_scale` edits `FlashStorage`'s, and nothing about the two renders
/// distinguishes them. So the item-to-bitset mapping is proved by mutation -- each item is driven and the *other*
/// bitset is asserted unchanged -- rather than by reading the two `ScaleSet` values back out of the items that carry
/// them.

#include "gui/l10n/language.h"
#include "gui/ui/menu_view_of.h"
#include "libdeluge/board.h"
#include "libdeluge/control_surface.h"
#include "support/printers/pitch_class_set_printer.h"
#include "support/scale_presets.h"
#include "ui/scenes/menu/context.h"
#include "ui/scenes/menu/menu_scene.h"
#include "ui/scenes/menu/node.h"
#include "ui/scenes/menu/node_id.h"
#include "ui/scenes/menu/nodes/nodes.h"
#include "ui/scenes/menu/nodes/roots.h"
#include "ui/scenes/menu/nodes/scales.h"
#include "ui/scenes/menu/nodes/settings.h"
#include "ui/scenes/profile.h"
#include "ui/scenes/registry.h"

#include "base/notify/notice_queue.h"
#include "ui/shell/profile.h"
#include "ui/shell/profiles/deluge.h"
#include "ui/shell/router.h"
#include "ui/shell/scene.h"
#include "ui/shell/shell.h"

#include "gui/l10n/l10n.h"
#include "gui/l10n/strings.h"
#include "model/song/song.h"
#include "music/scales.h"
#include "storage/flash_storage.h"

#include "support/menu_scales_fixtures.h"
#include "support/oracle_table.h"
#include "support/song_fixture.h"

#include "support/mocks/fake_surfaces.h"
#include "ui/widgets/core/style.h"
#include "unit/ui/gfx/support/pbm.h"

#include <algorithm>
#include <bit>
#include <bitset>
#include <cstddef>
#include <cstdint>
#include <fstream>
#include <set>
#include <sstream>
#include <string>
#include <vector>

#include "support/menu_context.h"

#include "cppspec.hpp"
#include "support/matchers/value_matchers.h"
#include "support/spec_main.h"
#include "unit/ui/gfx/support/golden.h"

using namespace deluge::ui::scenes;
using deluge::l10n::String;
using deluge::ui::scenes::menu::MenuContext;
using deluge::ui::scenes::menu::Node;
using deluge::ui::scenes::menu::nodes::ScaleSet;
using deluge::ui::shell::BoardProfile;
using deluge::ui::shell::SceneId;
using deluge::ui::shell::SceneKind;
using deluge::ui::shell::Shell;
using deluge::ui::shell::ShellConfig;

namespace {

namespace nodes = deluge::ui::scenes::menu::nodes;
using spec::scales::bits_hex;
using spec::scales::complement;
using spec::scales::has;
using spec::scales::ScalesGuard;
using spec::scales::sentinel_bits;

void select_language() {
	deluge::l10n::chosenLanguage = &deluge::l10n::built_in::english;
	deluge::base::notify::Notice discard;
	while (deluge::base::notify::notices().pop(discard)) {}
}

/// Board encoder indices (`kDelugeEncoders`) and the
/// select-encoder button's matrix position (`kMatrix`).
constexpr uint8_t kSelectEncoder = 3;
constexpr uint8_t kSelectEncButtonX = 4, kSelectEncButtonY = 3;

constexpr const Node* kRoots[] = {&nodes::root_settings, &nodes::root_song};

/// @brief A 128x64 single-panel board (`menu_scene_spec.cpp`'s `board_64`).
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

	void edges(uint8_t index, int16_t count, uint32_t at_ms) {
		shell.on_board_event(DelugeInputEvent{DELUGE_EVENT_ENCODER, index, 0, count}, at_ms);
	}
	/// One detent of the (detented, two edges per detent) select encoder.
	void turn(int32_t detents, uint32_t at_ms) { edges(kSelectEncoder, static_cast<int16_t>(detents * 2), at_ms); }
	void press(uint32_t at_ms) {
		shell.on_board_event(DelugeInputEvent{DELUGE_EVENT_BUTTON, kSelectEncButtonX, kSelectEncButtonY, 255}, at_ms);
		shell.on_board_event(DelugeInputEvent{DELUGE_EVENT_BUTTON, kSelectEncButtonX, kSelectEncButtonY, 0}, at_ms);
	}
	/// @brief Land the cursor on @p row through the real input path, one detent per tick.
	void walk_to(int32_t row, uint32_t& at) {
		for (int32_t i = 0; i < row; i++) {
			turn(1, at);
			shell.tick(at + 5);
			at += 10;
		}
	}
};

menu::MenuScene& scene() {
	return menu_scene();
}

spec::OracleTable& table() {
	return spec::OracleTable::named("menu_scales");
}

/// @brief The panel `pixels/<name>.pbm` holds.
std::string frozen_panel(std::string_view name) {
	std::ifstream in(spec::oracle_dir() + "/pixels/" + std::string{name} + ".pbm");
	std::stringstream text;
	text << in.rdbuf();
	return text.str();
}

/// @brief Drop the five bezel rows the port's root frame cannot ink, from both sides.
///        (`context_menu_scene_spec.cpp`'s `below_bezel`, same reasoning.)
std::string below_bezel(const std::string& pbm) {
	size_t pos = 0;
	int newlines = 0;
	while (pos < pbm.size() && newlines < 2) {
		if (pbm[pos] == '\n') {
			newlines++;
		}
		pos++;
	}
	std::string out = pbm.substr(0, pos);
	for (int i = 0; i < 5 && pos < pbm.size(); i++) {
		const size_t next = pbm.find('\n', pos);
		pos = next == std::string::npos ? pbm.size() : next + 1;
	}
	out += pbm.substr(pos);
	return out;
}

} // namespace

// clang-format off
describe menu_scales_table("scenes::menu the two scale checklists: the table", $ {
	it("covers exactly the two nodes, by identity", _ {
		select_language();
		const uint16_t assigned = menu::assign_node_ids(nodes::kAllRoots);
		std::set<const Node*> found;
		for (uint16_t id = 1; id <= assigned; id++) {
			const Node* n = menu::node_by_id(id);
			if (n != nullptr && n->kind == menu::Kind::Custom
			    && dynamic_cast<const nodes::ActiveScalesItem*>(n->custom) != nullptr) {
				found.insert(n);
			}
		}
		const std::set<const Node*> expected{&nodes::active_scales, &nodes::default_active_scale};
		expect(found).to_equal(expected);
	});

	it("is no placeholder, and gives each node its own item", _ {
		expect(nodes::active_scales.custom->is_placeholder()).to_be_false();
		expect(nodes::default_active_scale.custom->is_placeholder()).to_be_false();
		// Two instances, not one shared: the bitset an item edits is its only state.
		expect(nodes::active_scales.custom).not_().to_equal(nodes::default_active_scale.custom);
	});

	it("draws one row per preset scale, and no scalelike beyond them", _ {
		// Main's list ends at the last preset, so the user scale, random and none are out of
		// reach: the port is walked well past its end, and the row its press toggles is the last one the frozen list
		// names.
		select_language();
		const std::string count = table().value("scales", "count");
		expect(count.find_first_not_of("0123456789")).to_equal(std::string::npos);
		const size_t rows = count.empty() ? 0 : std::stoul(count);
		expect(rows).to_equal(static_cast<size_t>(deluge::test::preset_count()));
		const size_t listed = std::min(rows, static_cast<size_t>(deluge::test::preset_count()));
		for (size_t i = 0; i < listed; i++) {
			const std::string path = "scales/" + std::to_string(i);
			expect(path + " " + std::string{deluge::test::preset_name(i)}).to_equal(path + " " + table().value(path, "name"));
		}
		Rig r;
		ScalesGuard guard;
		currentSong->project.scale.disabled_scales = {};
		(void)r.open(nodes::active_scales);
		r.shell.tick(5);
		uint32_t at = 10;
		r.walk_to(static_cast<int32_t>(listed) + 8, at); // one detent at a time, well past the end
		r.press(at);
		r.shell.tick(at + 5);
		const auto& after = currentSong->project.scale.disabled_scales;
		expect(std::popcount(deluge::music::built_in_scales().bits_of(after))).to_equal(1);
		expect(has(after, listed - 1)).to_be_true();
	});
});

describe menu_scales_write("scenes::menu the two scale checklists: the write", $ {
	it("toggles the row the cursor is on, exactly where main toggles it", _ {
		select_language();
		for (const int32_t row : {0, 1, 4, static_cast<int32_t>(deluge::test::preset_count() - 1)}) {
			Rig r;
			ScalesGuard guard;

			// --- the port, from the sentinel, through the real input path
			currentSong->project.scale.disabled_scales = sentinel_bits();
			(void)r.open(nodes::active_scales);
			r.shell.tick(5);
			uint32_t at = 10;
			r.walk_to(row, at);
			expect(static_cast<int>(scene().state().list[0].cursor)).to_equal(row);
			r.press(at);
			r.shell.tick(at + 5);

			const std::string path = "scales/toggle/" + std::to_string(row);
			expect(path + " " + bits_hex(currentSong->project.scale.disabled_scales))
			    .to_equal(path + " " + table().value(path, "bits"));
			// ... and something actually moved, or the comparison proves nothing.
			expect(currentSong->project.scale.disabled_scales).not_().to_equal(sentinel_bits());
		}
	});

	it("stays on the page after a toggle, which is legacy's NO_NAVIGATION", _ {
		select_language();
		Rig r;
		ScalesGuard guard;
		currentSong->project.scale.disabled_scales = {};
		(void)r.open(nodes::root_song);
		r.shell.tick(5);
		// Walk to `active_scales` and enter it.
		const MenuContext ctx = spec::ctx_of(*r.song.song, deluge::gui::menuViewOf(r.song.clip), 0, false, false, false, false);
		int32_t index = -1;
		{
			int32_t i = 0;
			for (const Node* child : nodes::root_song.children) {
				if (child->relevant == nullptr || child->relevant(ctx)) {
					if (child == &nodes::active_scales) {
						index = i;
					}
					i++;
				}
			}
		}
		to_be_at_least(expect(index), 0);
		uint32_t at = 10;
		r.walk_to(index, at);
		r.press(at);
		r.shell.tick(at + 5);
		at += 10;
		expect(scene().focused()).to_equal(&nodes::active_scales);
		expect(static_cast<int>(scene().state().depth)).to_equal(1);

		// Now press: the bit flips and the page stays.
		r.press(at);
		r.shell.tick(at + 5);
		expect(scene().focused()).to_equal(&nodes::active_scales);
		expect(currentSong->project.scale.disabled_scales.contains(deluge::test::preset_at(0))).to_be_true();
	});

	it("a turn moves the cursor and toggles nothing", _ {
		select_language();
		Rig r;
		ScalesGuard guard;
		currentSong->project.scale.disabled_scales = sentinel_bits();
		(void)r.open(nodes::active_scales);
		r.shell.tick(5);
		uint32_t at = 10;
		r.walk_to(5, at);
		expect(static_cast<int>(scene().state().list[0].cursor)).to_equal(5);
		expect(currentSong->project.scale.disabled_scales).to_equal(sentinel_bits());
	});

	it("each item edits its own bitset and leaves the other alone", _ {
		// The lookalike-mapping proof. Two items, two indistinguishable renders; the only way to
		// know which is which is to move one and check that the other did not move.
		select_language();
		{
			Rig r;
			ScalesGuard guard;
			currentSong->project.scale.disabled_scales = {};
			FlashStorage::defaultDisabledScales = {};
			(void)r.open(nodes::active_scales);
			r.shell.tick(5);
			r.press(10);
			r.shell.tick(15);
			expect(currentSong->project.scale.disabled_scales.contains(deluge::test::preset_at(0))).to_be_true();
			expect(FlashStorage::defaultDisabledScales.empty()).to_be_true();
		}
		{
			Rig r;
			ScalesGuard guard;
			currentSong->project.scale.disabled_scales = {};
			FlashStorage::defaultDisabledScales = {};
			(void)r.open(nodes::default_active_scale);
			r.shell.tick(5);
			r.press(10);
			r.shell.tick(15);
			expect(FlashStorage::defaultDisabledScales.contains(deluge::test::preset_at(0))).to_be_true();
			expect(currentSong->project.scale.disabled_scales.empty()).to_be_true();
		}
	});

	it("reads back through the same accessor the legacy item reads, for every scale", _ {
		select_language();
		spec::SongFixture fixture = spec::make_synth_song();
		ScalesGuard guard;
		const MenuContext ctx = spec::ctx_of(*currentSong, deluge::gui::menuViewOf(nullptr), 0, false, true, false, false);
		const auto* song_item = dynamic_cast<const nodes::ActiveScalesItem*>(nodes::active_scales.custom);
		const auto* default_item = dynamic_cast<const nodes::ActiveScalesItem*>(nodes::default_active_scale.custom);
		expect(song_item).not_().to_be_null();
		expect(default_item).not_().to_be_null();
		expect(static_cast<int>(song_item->set())).to_equal(static_cast<int>(ScaleSet::Song));
		expect(static_cast<int>(default_item->set())).to_equal(static_cast<int>(ScaleSet::Default));

		currentSong->project.scale.disabled_scales = sentinel_bits();
		FlashStorage::defaultDisabledScales = complement(sentinel_bits()); // deliberately the complement
		for (size_t i = 0; i < deluge::test::preset_count(); i++) {
			expect(song_item->is_disabled(ctx, i)).to_equal(currentSong->project.scale.disabled_scales.contains(deluge::test::preset_at(i)));
			expect(default_item->is_disabled(ctx, i)).to_equal(FlashStorage::defaultDisabledScales.contains(deluge::test::preset_at(i)));
			// The complement makes "read the wrong bitset" a failure at every index rather than at
			// two thirds of them.
			expect(song_item->is_disabled(ctx, i)).not_().to_equal(default_item->is_disabled(ctx, i));
		}
	});

	it("treats a null song as legacy does: nothing disabled, and a write that goes nowhere", _ {
		// `isDisabled`'s `else return false` and `setDisabled`'s `else if (currentSong)`
		// (`origin/main:src/deluge/gui/menu_item/active_scales.cpp`). A settings-root context always has a song, so
		// this is the defensive arm rather than a reachable screen -- ported because legacy has it.
		spec::SongFixture fixture = spec::make_synth_song();
		ScalesGuard guard;
		const MenuContext empty{};
		const auto* song_item = dynamic_cast<const nodes::ActiveScalesItem*>(nodes::active_scales.custom);
		for (size_t i = 0; i < deluge::test::preset_count(); i++) {
			expect(song_item->is_disabled(empty, i)).to_be_false();
		}
		song_item->set_disabled(empty, 3, true);
		expect(song_item->is_disabled(empty, 3)).to_be_false();
	});
});

describe menu_scales_pixels("scenes::menu the two scale checklists: pixels", $ {
	it("draws exactly what main's ActiveScaleMenu draws, at three cursor positions", _ {
		select_language();
		for (const int32_t row : {0, 4, static_cast<int32_t>(deluge::test::preset_count() - 1)}) {
			Rig r; // builds the song the port reads through `currentSong`
			ScalesGuard guard;

			currentSong->project.scale.disabled_scales = sentinel_bits();
			(void)r.open(nodes::active_scales);
			r.shell.tick(5);
			uint32_t at = 10;
			r.walk_to(row, at);
			r.shell.tick(at + 10);
			const std::string port = below_bezel(r.fake.pbm(0));

			const std::string name = row == static_cast<int32_t>(deluge::test::preset_count() - 1) ? "last" : std::to_string(row);
			const std::string frozen = frozen_panel("menu_scales_" + name);
			expect(frozen.empty()).to_be_false();
			expect(port).to_equal(below_bezel(frozen));
		}
	});

	it("turns the scale list five rows a click while shift is held, clamping at the last", _ {
		// `SoundEditor::selectEncoderAction` hands `ActiveScaleMenu` the offset times 5; it clamps `currentPos + offset`.
		select_language();
		Rig r;
		ScalesGuard guard;
		(void)r.open(nodes::active_scales);
		r.shell.tick(5);
		r.shell.on_board_event(DelugeInputEvent{DELUGE_EVENT_BUTTON, 8, 0, 255}, 8); // SHIFT
		r.turn(1, 10);
		r.shell.tick(15);
		const auto& list = scene().state().list;
		expect(static_cast<int32_t>(list[scene().state().depth].cursor)).to_equal(5);
		r.turn(10, 20);
		r.shell.tick(25);
		expect(static_cast<int32_t>(list[scene().state().depth].cursor)).to_equal(static_cast<int32_t>(deluge::test::preset_count() - 1));
		r.shell.on_board_event(DelugeInputEvent{DELUGE_EVENT_BUTTON, 8, 0, 0}, 30);
	});

	it("records the goldens at both panel geometries", _ {
		select_language();
		Rig r;
		ScalesGuard guard;
		currentSong->project.scale.disabled_scales = sentinel_bits();
		(void)r.open(nodes::active_scales);
		r.shell.tick(5);
		uint32_t at = 10;
		r.walk_to(4, at);
		r.shell.tick(at + 10);
		expect_golden(self, "ui/menu/menu_active_scales_48.pbm", r.fake.pbm(0));

		Rig r64{board_64(), profile_64()};
		currentSong->project.scale.disabled_scales = sentinel_bits();
		(void)r64.open(nodes::active_scales);
		r64.shell.tick(5);
		uint32_t at64 = 10;
		r64.walk_to(4, at64);
		r64.shell.tick(at64 + 10);
		expect_golden(self, "ui/menu/menu_active_scales_64.pbm", r64.fake.pbm(0));
	});

	it("is byte-identical after twenty quiet ticks, and toggles nothing", _ {
		select_language();
		Rig r;
		ScalesGuard guard;
		currentSong->project.scale.disabled_scales = sentinel_bits();
		(void)r.open(nodes::active_scales);
		r.shell.tick(5);
		// The focused row's side scroller is the one clock-driven thing `list` has, and every scale
		// name fits its box, so nothing may move.
		const std::string first = r.fake.pbm(0);
		for (uint32_t t = 1; t <= 20; t++) {
			r.shell.tick(5 + t * 15);
			expect(r.fake.pbm(0)).to_equal(first);
		}
		expect(currentSong->project.scale.disabled_scales).to_equal(sentinel_bits());
	});
});

describe menu_scales_reference_rows("scenes::menu the two scale checklists: the reference rows", $ {
	it("parses menu_scales.tsv clean and asks every row of it", _ {
		spec::OracleTable& t = table();
		expect(t.problems().size()).to_equal(size_t{0});
		expect(t.size()).to_be_greater_than(size_t{20});
		expect(t.unasked()).to_equal(std::string{});
	});
});
// clang-format on

DELUGE_SPEC(menu_scales_spec, menu_scales_table, menu_scales_write, menu_scales_pixels, menu_scales_reference_rows)
