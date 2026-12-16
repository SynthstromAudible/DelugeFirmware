// A menu's own questions -- which items apply, how many ranges a source has and which one the picker starts on, which
// file the sample browser opens on, where a kit row's play direction lives -- are answered from the record, the
// runtime facts and the scenes' view state, never from the engine's objects.

#include "fakes.h"
#include "gui/ui/menu_view_of.h"
#include "gui/ui/shell_host/host_ports.h"
#include "instruments/classic/sound_state.h"
#include "model/drum/midi_drum.h"
#include "project/clip_address.h"
#include "project/doc_clip.h"
#include "serialization/value.h"
#include "ui/scenes/bind/ports/write_sink.h"
#include "ui/scenes/browser/browser_scene.h"
#include "ui/scenes/menu/bindings.h"
#include "ui/scenes/menu/context.h"
#include "ui/scenes/menu/menu_scene.h"
#include "ui/scenes/menu/menu_state.h"
#include "ui/scenes/menu/node.h"
#include "ui/scenes/menu/nodes/multi_range.h"
#include "ui/scenes/menu/nodes/nodes.h"
#include "ui/scenes/menu/nodes/sound_actions.h"
#include "ui/scenes/menu/nodes/sound_root.h"
#include "ui/scenes/menu/relevance.h"
#include "ui/scenes/menu/value_session.h"
#include "ui/scenes/services/view_state.h"

#include "model/edits/setting_edit.h"
#include "model/instrument/kit.h"
#include "model/song/song.h"
#include "processing/sound/sound_drum.h"
#include "processing/sound/sound_instrument.h"
#include "project/setting_group.h"
#include "storage/multi_range/multi_range.h"
#include "ui/shell/profile.h"
#include "ui/views/oled/menu.h"
#include "ui/widgets/oled/value_steps.h"
#include "unit/ui/widgets/support/frames.h"

#include "support/printers/doc_clip_printer.h"
#include "support/song_fixture.h"

#include "instruments/classic/state_access.h"

#include "support/menu_context.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "cppspec.hpp"
#include "support/spec_main.h"

using namespace deluge::ui::scenes;
using deluge::ui::scenes::menu::MenuContext;
namespace nodes = deluge::ui::scenes::menu::nodes;
using deluge::serialization::Value;

namespace {

/// @brief Give source @p s of @p sound three sample ranges, recorded as a gesture records them.
void give_three_ranges(::Sound& sound, int32_t s) {
	deluge::edits::settingFor(sound, s == 0 ? "osc1/type" : "osc2/type", Value::makeScalar("sample"));
	(void)sound.getOrCreateFirstRange(s);
	sound.sourceResources[s].ranges.getElement(0)->topNote = 40;
	sound.sourceResources[s].ranges.insertMultiRange(1)->topNote = 60;
	sound.sourceResources[s].ranges.insertMultiRange(2)->topNote = 32767;
	deluge::edits::recordRanges(sound, s);
}

/// @brief The cursor the range picker opens on over @p ctx.
int32_t picker_cursor(const MenuContext& ctx) {
	menu::MenuState state{};
	nodes::kMultiRangeItem.on_focus(ctx, state);
	return state.walk.range_choice;
}

/// @brief One frame of the range picker over @p ctx with a select turn of @p turn (SHIFT held when @p shift), then
///        the item's `commit_pending`, as `after_render` runs it. Returns the frame's panel.
std::string range_frame(const MenuContext& ctx, menu::MenuState& st, int8_t turn, bool shift = false,
                        bool commit = true) {
	deluge::ui::test::Rig48 rig;
	rig.begin_tick(1000);
	rig.input.turn = turn;
	rig.input.shift = shift;
	st.tick = {};
	(void)nodes::kMultiRangeItem.draw(rig.frame, ctx, st);
	if (commit) {
		(void)nodes::kMultiRangeItem.commit_pending(ctx, st);
	}
	return rig.pbm();
}

/// @brief A range picker's state on @p cursor, at depth 0.
menu::MenuState picker_on(int16_t cursor) {
	menu::MenuState st{};
	st.path[0] = &nodes::multi_range;
	st.depth = 0;
	st.list[0].cursor = cursor;
	return st;
}

} // namespace

// clang-format off
describe menu_range_writes("the range picker's writes", ${
	it("an edge turn moves the edge's note", _ {
		spec::SongFixture f = spec::make_synth_song();
		auto& sound = *static_cast<SoundInstrument*>(f.instrument);
		give_three_ranges(sound, 0);
		const MenuContext ctx = spec::ctx_of(*f.song, deluge::gui::menuViewOf(f.clip), 0, false, false, false, false);
		menu::MenuState st = picker_on(0);
		st.edit_edge = deluge::ui::widgets::oled::RangeEdge::Right;
		(void)range_frame(ctx, st, 1);
		expect(static_cast<int32_t>(sound.sourceResources[0].ranges.getElement(0)->topNote)).to_equal(41);
	});

	it("a SHIFT turn inserts a range after the cursor's, and the cursor follows it", _ {
		spec::SongFixture f = spec::make_synth_song();
		auto& sound = *static_cast<SoundInstrument*>(f.instrument);
		give_three_ranges(sound, 0);
		const MenuContext ctx = spec::ctx_of(*f.song, deluge::gui::menuViewOf(f.clip), 0, false, false, false, false);
		menu::MenuState st = picker_on(0);
		(void)range_frame(ctx, st, 1, /*shift=*/true);
		expect(sound.sourceResources[0].ranges.size()).to_equal(size_t{4});
		expect(static_cast<int32_t>(st.list[0].cursor)).to_equal(1);
	});

	it("a cursor move makes the range the source's default", _ {
		spec::SongFixture f = spec::make_synth_song();
		auto& sound = *static_cast<SoundInstrument*>(f.instrument);
		give_three_ranges(sound, 0);
		const MenuContext ctx = spec::ctx_of(*f.song, deluge::gui::menuViewOf(f.clip), 0, false, false, false, false);
		sound.sourceResources[0].defaultRangeI = 0;
		menu::MenuState st = picker_on(0);
		(void)range_frame(ctx, st, 1);
		expect(sound.sourceResources[0].defaultRangeI).to_equal(1);
		expect(static_cast<int32_t>(st.walk.range_choice)).to_equal(1);
	});

	it("an edge turn leaves the ranges unwritten until after the render, and shows the new edge", _ {
		spec::SongFixture f = spec::make_synth_song();
		auto& sound = *static_cast<SoundInstrument*>(f.instrument);
		give_three_ranges(sound, 0);
		const MenuContext ctx = spec::ctx_of(*f.song, deluge::gui::menuViewOf(f.clip), 0, false, false, false, false);
		menu::MenuState st = picker_on(0);
		st.edit_edge = deluge::ui::widgets::oled::RangeEdge::Right;
		const std::string turned = range_frame(ctx, st, 1, false, /*commit=*/false);
		expect(static_cast<int32_t>(sound.sourceResources[0].ranges.getElement(0)->topNote)).to_equal(40);
		expect(st.walk.pending_range_edit.has_value()).to_be_true();
		expect(nodes::kMultiRangeItem.commit_pending(ctx, st)).to_be_true();
		expect(static_cast<int32_t>(sound.sourceResources[0].ranges.getElement(0)->topNote)).to_equal(41);
		expect(st.walk.pending_range_edit.has_value()).to_be_false();
		menu::MenuState again = st;
		expect(turned).to_equal(range_frame(ctx, again, 0));
	});

	it("a SHIFT insert is written after the render, and the frame already shows the new range", _ {
		spec::SongFixture f = spec::make_synth_song();
		auto& sound = *static_cast<SoundInstrument*>(f.instrument);
		give_three_ranges(sound, 0);
		const MenuContext ctx = spec::ctx_of(*f.song, deluge::gui::menuViewOf(f.clip), 0, false, false, false, false);
		menu::MenuState st = picker_on(0);
		const std::string turned = range_frame(ctx, st, 1, /*shift=*/true, /*commit=*/false);
		expect(sound.sourceResources[0].ranges.size()).to_equal(size_t{3});
		expect(static_cast<int32_t>(st.list[0].cursor)).to_equal(1);
		expect(nodes::kMultiRangeItem.commit_pending(ctx, st)).to_be_true();
		expect(sound.sourceResources[0].ranges.size()).to_equal(size_t{4});
		menu::MenuState again = st;
		expect(turned).to_equal(range_frame(ctx, again, 0));
	});

	it("a cursor move's default range is written after the render", _ {
		spec::SongFixture f = spec::make_synth_song();
		auto& sound = *static_cast<SoundInstrument*>(f.instrument);
		give_three_ranges(sound, 0);
		const MenuContext ctx = spec::ctx_of(*f.song, deluge::gui::menuViewOf(f.clip), 0, false, false, false, false);
		sound.sourceResources[0].defaultRangeI = 0;
		menu::MenuState st = picker_on(0);
		(void)range_frame(ctx, st, 1, false, /*commit=*/false);
		expect(sound.sourceResources[0].defaultRangeI).to_equal(0);
		expect(st.walk.pending_default_range).to_equal(std::optional<int16_t>{1});
		(void)nodes::kMultiRangeItem.commit_pending(ctx, st);
		expect(sound.sourceResources[0].defaultRangeI).to_equal(1);
		expect(st.walk.pending_default_range.has_value()).to_be_false();
	});

	it("two edge turns on consecutive ticks each move the edge once", _ {
		spec::SongFixture f = spec::make_synth_song();
		auto& sound = *static_cast<SoundInstrument*>(f.instrument);
		give_three_ranges(sound, 0);
		const MenuContext ctx = spec::ctx_of(*f.song, deluge::gui::menuViewOf(f.clip), 0, false, false, false, false);
		menu::MenuState st = picker_on(0);
		st.edit_edge = deluge::ui::widgets::oled::RangeEdge::Right;
		(void)range_frame(ctx, st, 1);
		(void)range_frame(ctx, st, 1);
		expect(static_cast<int32_t>(sound.sourceResources[0].ranges.getElement(0)->topNote)).to_equal(42);
	});

	it("a failed insert puts the cursor and the window back", _ {
		spec::SongFixture f = spec::make_synth_song();
		auto& sound = *static_cast<SoundInstrument*>(f.instrument);
		give_three_ranges(sound, 0);
		MenuContext ctx = spec::ctx_of(*f.song, deluge::gui::menuViewOf(f.clip), 0, false, false, false, false);
		deluge::ui::scenes::bind::test::RecordingSoundWrites refusing;
		refusing.accept = false;
		ctx.ports.sound_writes = &refusing;
		menu::MenuState st = picker_on(1);
		st.list[0].scroll = 0;
		(void)range_frame(ctx, st, -1, /*shift=*/true); // before range 1: the window would move with it
		expect(static_cast<int32_t>(st.list[0].cursor)).to_equal(1);
		expect(static_cast<int32_t>(st.list[0].scroll)).to_equal(0);
		expect(static_cast<int32_t>(st.walk.range_choice)).to_equal(1);
		expect(st.walk.pending_range_edit.has_value()).to_be_false();
		expect(sound.sourceResources[0].ranges.size()).to_equal(size_t{3});
		menu::MenuState after = st;
		const std::string next = range_frame(ctx, after, 0);
		menu::MenuState fresh = picker_on(1);
		fresh.list[0].scroll = 0;
		expect(next).to_equal(range_frame(ctx, fresh, 0));
	});

	it("labels row 63 by its own top note on a source with more ranges than the picker lists", _ {
		spec::SongFixture f = spec::make_synth_song();
		auto& sound = *static_cast<SoundInstrument*>(f.instrument);
		deluge::edits::settingFor(sound, "osc1/type", Value::makeScalar("sample"));
		(void)sound.getOrCreateFirstRange(0);
		sound.sourceResources[0].ranges.getElement(0)->topNote = 20;
		for (int32_t i = 1; i < 66; i++) {
			sound.sourceResources[0].ranges.insertMultiRange(i)->topNote = static_cast<int16_t>(i == 65 ? 32767 : 20 + i);
		}
		deluge::edits::recordRanges(sound, 0);
		const MenuContext ctx = spec::ctx_of(*f.song, deluge::gui::menuViewOf(f.clip), 0, false, false, false, false);
		menu::MenuState st = picker_on(63);
		nodes::RangeRows rows;
		const deluge::ui::views::oled::MenuList page = nodes::kMultiRangeItem.present(ctx, st, rows, 128);
		expect(page.rows.size()).to_equal(nodes::kMaxRangeRows);
		const std::string label{page.rows[63].label};
		expect(label.substr(label.size() - 3)).not_().to_equal(std::string{"top"});
		char buf[nodes::kRangeRowChars];
		deluge::ui::shell::TextScratch scratch;
		expect(label).to_equal(std::string{nodes::range_row_label(ctx, 63, buf, sizeof(buf), scratch)});
	});

	it("an edge turn with a popup up writes nothing", _ {
		spec::SongFixture f = spec::make_synth_song();
		auto& sound = *static_cast<SoundInstrument*>(f.instrument);
		give_three_ranges(sound, 0);
		MenuContext ctx = spec::ctx_of(*f.song, deluge::gui::menuViewOf(f.clip), 0, false, false, false, false);
		deluge::ui::scenes::bind::test::FakeUiFacts popup;
		popup.popup = true;
		ctx.ports.ui = &popup;
		menu::MenuState st = picker_on(0);
		st.edit_edge = deluge::ui::widgets::oled::RangeEdge::Right;
		(void)range_frame(ctx, st, 1);
		expect(static_cast<int32_t>(sound.sourceResources[0].ranges.getElement(0)->topNote)).to_equal(40);
		expect(st.walk.pending_range_edit.has_value()).to_be_false();
	});
});

describe menu_records("a menu's questions, answered from the record", ${
	it("opens the range picker on the range the source remembers, and on the middle one for a source with none", _ {
		// `MultiRange::beginSession` (`origin/main:src/deluge/gui/menu_item/multi_range.cpp`) reads
		// `SourceResources::defaultRangeI`, which a flick and every played note (`SourceResources::getRange`) write.
		spec::SongFixture f = spec::make_synth_song();
		auto& sound = *static_cast<SoundInstrument*>(f.instrument);
		give_three_ranges(sound, 0);
		give_three_ranges(sound, 1);
		MenuContext ctx = spec::ctx_of(*f.song, deluge::gui::menuViewOf(f.clip), 0, false, false, false, false);
		expect(menu::range_count(ctx)).to_equal(3);
		expect(menu::range_top_note(ctx, 1)).to_equal(60);
		(void)sound.sourceResources[0].getRange(70); // a note played in range 2
		expect(sound.sourceResources[0].defaultRangeI).to_equal(2);
		expect(picker_cursor(ctx)).to_equal(2);
		const MenuContext other = spec::ctx_of(*f.song, deluge::gui::menuViewOf(f.clip), 1, false, false, false, false);
		expect(picker_cursor(other)).to_equal(1);
		// `MultiRange::beginSession` (`origin/main:src/deluge/gui/menu_item/multi_range.cpp`): the invalid default is
		// worked out afresh and written back.
		expect(sound.sourceResources[1].defaultRangeI).to_equal(1);
	});

	it("a re-read of the range picker keeps the edge being edited and the range, and writes nothing", _ {
		// `MultiRange` has no `readCurrentValue`: `readValueAgain` redraws and nothing else, where `beginSession` clears
		// the edge and files the default range.
		spec::SongFixture f = spec::make_synth_song();
		auto& sound = *static_cast<SoundInstrument*>(f.instrument);
		give_three_ranges(sound, 0);
		MenuContext ctx = spec::ctx_of(*f.song, deluge::gui::menuViewOf(f.clip), 0, false, false, false, false);
		sound.sourceResources[0].defaultRangeI = 2;
		menu::MenuState st{};
		st.path[0] = &nodes::multi_range;
		st.depth = 0;
		st.edit_edge = deluge::ui::widgets::oled::RangeEdge::Right;
		st.list[0].cursor = 0;
		menu::ValueSession{}.read_again({ctx, st});
		expect(static_cast<int>(st.edit_edge)).to_equal(static_cast<int>(deluge::ui::widgets::oled::RangeEdge::Right));
		expect(static_cast<int>(st.list[0].cursor)).to_equal(0);
		expect(static_cast<int>(st.walk.range_choice)).to_equal(-1);
		expect(sound.sourceResources[0].defaultRangeI).to_equal(2);
	});

	it("a re-read of the modulation list puts a cursor past the last cable back on the list, as PatchCables::readValueAgain does", _ {
		spec::SongFixture f = spec::make_synth_song();
		MenuContext ctx = spec::ctx_of(*f.song, deluge::gui::menuViewOf(f.clip), 0, false, false, false, false);
		menu::MenuState st{};
		st.path[0] = &nodes::patch_cables;
		st.depth = 0;
		st.list[0].cursor = 99; // the cables it was on deleted under it
		menu::ValueSession{}.read_again({ctx, st});
		expect(st.list[0].cursor).to_be_less_than(99);
	});

	it("opens the range picker on the range already selected, and remembers it for the source", _ {
		// `origin/main:src/deluge/gui/menu_item/multi_range.cpp` `MultiRange::beginSession`: a current range becomes
		// the default before the default is read.
		spec::SongFixture f = spec::make_synth_song();
		auto& sound = *static_cast<SoundInstrument*>(f.instrument);
		give_three_ranges(sound, 0);
		MenuContext ctx = spec::ctx_of(*f.song, deluge::gui::menuViewOf(f.clip), 0, false, false, false, false);
		sound.sourceResources[0].defaultRangeI = 0;
		menu::select_range(ctx, 2);
		expect(picker_cursor(ctx)).to_equal(2);
		expect(sound.sourceResources[0].defaultRangeI).to_equal(2);
	});

	it("opens the range picker on the middle range when the one remembered is past the end", _ {
		spec::SongFixture f = spec::make_synth_song();
		auto& sound = *static_cast<SoundInstrument*>(f.instrument);
		give_three_ranges(sound, 0);
		const MenuContext ctx = spec::ctx_of(*f.song, deluge::gui::menuViewOf(f.clip), 0, false, false, false, false);
		sound.sourceResources[0].defaultRangeI = 7;
		expect(picker_cursor(ctx)).to_equal(1);
		expect(sound.sourceResources[0].defaultRangeI).to_equal(1);
	});

	it("opens the sample browser on the range's recorded file", _ {
		spec::SongFixture f = spec::make_synth_song();
		auto& sound = *static_cast<SoundInstrument*>(f.instrument);
		deluge::edits::settingFor(sound, "osc1/type", Value::makeScalar("sample"));
		auto* range = sound.getOrCreateFirstRange(0);
		range->getAudioFileHolder()->filePath = "SAMPLES/KICKS/K1.WAV";
		deluge::edits::recordRanges(sound, 0);
		MenuContext ctx = spec::ctx_of(*f.song, deluge::gui::menuViewOf(f.clip), 0, false, false, false, false);
		std::string dir;
		std::string name;
		browser::descriptor(browser::BrowserId::Sample).start_at(ctx, dir, name);
		const deluge::instruments::classic::SoundState* state = deluge::gui::shell_host::host_ports().sound->sound_state(*ctx.addresses.slot);
		const std::vector<deluge::synth::SourceRange> ranges =
		    state != nullptr ? deluge::instruments::classic::source_ranges(*state, deluge::instruments::classic::SourceId::A)
		                     : std::vector<deluge::synth::SourceRange>{};
		expect(state).not_().to_be_null();
		if (state != nullptr) {
			expect(ranges.empty()).to_be_false();
		}
		const std::string recorded = !ranges.empty() ? ranges[0].file_path : std::string{};
		expect(recorded.empty()).to_be_false();
		expect(dir + "/" + name).to_equal(recorded);
	});

	it("answers each sound predicate from the record", _ {
		spec::SongFixture f = spec::make_synth_song();
		auto& sound = *static_cast<SoundInstrument*>(f.instrument);
		const MenuContext subtractive = spec::ctx_of(*f.song, deluge::gui::menuViewOf(f.clip), 0, false, false, false, false);
		expect(menu::relevance::is_subtractive(subtractive)).to_be_true();
		expect(menu::relevance::is_fm(subtractive)).to_be_false();
		expect(menu::relevance::osc0_file_selector(subtractive)).to_be_true();
		expect(menu::relevance::bend_submenu(subtractive)).to_be_true();
		expect(menu::relevance::is_midi_out(subtractive)).to_be_false();
		expect(menu::relevance::stutter_quantize_allowed(subtractive)).to_equal(
		    !sound.effects().stutter.use_song_stutter);
		deluge::edits::settingFor(sound, "mode", Value::makeScalar("fm"));
		const MenuContext fm = spec::ctx_of(*f.song, deluge::gui::menuViewOf(f.clip), 0, false, false, false, false);
		expect(menu::relevance::is_fm(fm)).to_be_true();
		expect(menu::relevance::is_subtractive(fm)).to_be_false();

		spec::SongFixture midi = spec::make_midi_song();
		const MenuContext on_midi =
		    spec::ctx_of(*midi.song, deluge::gui::menuViewOf(midi.clip), 0, false, false, false, false);
		expect(menu::relevance::is_midi_out(on_midi)).to_be_true();
	});

	it("writes a MIDI drum row's play direction to its note row", _ {
		spec::SongFixture kit = spec::make_kit_song();
		(void)spec::add_drum<MIDIDrum>(kit);
		MenuContext ctx = spec::ctx_of(*kit.song, deluge::gui::menuViewOf(kit.clip), 0, false, false, false, false);
		bind::test::RecordingWrites recording;
		ctx.ports.writes = &recording;
		menu::bindings::write(nodes::sequence_direction, ctx, 1);
		expect(recording.requests.size()).to_equal(size_t{1});
		if (!recording.requests.empty()) {
			expect(recording.requests[0].target.group).to_equal(deluge::project::SettingGroupId::NOTE_ROW);
		}
	});

	it("reads and writes nothing of a song the app does not play, on every node of every clip root", _ {
		// The menus' sink and facts act on the song the app plays: over any other song every node finds nothing to
		// edit, and a write changes nothing of it.
		spec::SongFixture synth = spec::make_synth_song();
		spec::SongFixture kit = spec::make_kit_song();
		(void)spec::add_drum<SoundDrum>(kit);
		spec::SongFixture midi = spec::make_midi_song();
		spec::AudioSongFixture audio = spec::make_audio_clip_song();
		spec::SongFixture playing = spec::make_synth_song(); // the song the app plays: none of the above
		deluge::ui::scenes::spec::make_current(playing.song);

		struct Case {
			Song* song;
			Clip* clip;
		};
		const Case cases[] = {{synth.song, synth.clip}, {kit.song, kit.clip}, {midi.song, midi.clip},
		                      {audio.song, audio.clip}};
		size_t written = 0;
		for (const Case& c : cases) {
			const MenuContext ctx = spec::ctx_of(*c.song, deluge::gui::menuViewOf(c.clip), 0, false, false, false, false);
			expect(ctx.ports.controls).to_be_null();
			expect(ctx.ports.writes).to_be_null();
			const deluge::project::DocClip before =
			    *c.song->project.resolveClip(deluge::project::ClipAddress{c.clip->id()});
			const auto swing = c.song->project.groove.swing_interval;
			std::vector<const menu::Node*> stack{menu::MenuScene::roots().begin(), menu::MenuScene::roots().end()};
			while (!stack.empty()) {
				const menu::Node* node = stack.back();
				stack.pop_back();
				if (node == nullptr || node == menu::MenuScene::roots()[static_cast<size_t>(MenuContext::Root::Settings)]) {
					continue;
				}
				for (const menu::Node* child : node->children) {
					stack.push_back(child);
				}
				if (node->bind.target.valid() || node->bind.param.valid() || node->bind.set != nullptr) {
					const menu::IntRange range = menu::bindings::range(*node, ctx);
					const int32_t now = menu::bindings::read(*node, ctx);
					menu::bindings::write(*node, ctx, now < range.max ? now + 1 : range.min);
					written++;
				}
			}
			expect(*c.song->project.resolveClip(deluge::project::ClipAddress{c.clip->id()})).to_equal(before);
			expect(c.song->project.groove.swing_interval).to_equal(swing);
		}
		expect(written).to_be_greater_than(size_t{100});
		deluge::ui::scenes::spec::make_current(playing.song);
	});
});

DELUGE_SPEC(menu_records_spec, menu_range_writes, menu_records)
