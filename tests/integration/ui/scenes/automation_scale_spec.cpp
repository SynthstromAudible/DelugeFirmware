/// @file
/// @brief The automation view's SCALE button and the instrument clip sidebar's facts that read the UI around the view
///        (the scale-button mode, the default root's flash, a menu over the view), through the scene's root view.
///
/// The ledger's SCALE cells (`scale_toggle`, `note_scale`, `scale_held_root_flash`) hold the frames; these examples
/// pin what the frames cannot show: the sidebar's facts as the host answers them, and SCALE's arms beyond the plain
/// press. Each reads `main`'s `InstrumentClipView::handleScaleButtonAction` and `drawAuditionSquare`.

#include "board_layout.hpp"
#include "definitions_cxx.hpp"
#include "model/action/action.h"
#include "model/action/action_logger.h"
#include "model/clip/instrument_clip.h"
#include "model/edits/change_scale.h"
#include "model/edits/clip_address_for.h"
#include "model/edits/scale_change_request.h"
#include "model/edits/setting_edit.h"
#include "model/song/song.h"
#include "playback/playback_handler.h"
#include "ports/clip_facts.h"
#include "processing/sound/sound_instrument.h"
#include "project/clip_address.h"
#include "serialization/value.h"
#include "support/automation_rig.h"
#include "support/scene_steps.h"
#include "support/shell_frame.h"
#include "ui/scenes/bind/ports/clip_facts.h"
#include "ui/scenes/menu/menu_scene.h"
#include "ui/scenes/menu/nodes/multi_range.h"
#include "ui/shell/profile.h"
#include "ui/widgets/core/metrics.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <format>
#include <optional>
#include <string>
#include <vector>

#include "project/clip_address.h"
#include "serialization/value.h"
#include "ui/scenes/registry.h"

import deluge.music.core;

#include "support/automation_steps.h"

#include "cppspec.hpp"
#include "support/spec_main.h"

using namespace deluge::ui::test::automation_steps;

namespace {

using am::RootRun;

/// @return The undo steps logged.
[[nodiscard]] int32_t undo_steps() {
	int32_t n = 0;
	for (const Action* a = actionLogger.firstAction[BEFORE]; a != nullptr; a = a->nextAction) {
		n++;
	}
	return n;
}

/// @brief The current clip's sidebar, as the host's clip facts answer it.
bind::ClipSidebarFact sidebar() {
	const project::ClipAddress clip{.clip_id = currentSong->getCurrentClip()->id()};
	return deluge::ports::clip_facts().clip_sidebar(clip).value_or(bind::ClipSidebarFact{});
}

/// @brief How many pad rows of @p fact have @p member set.
size_t rows_with(const bind::ClipSidebarFact& fact, bool bind::ClipSidebarRowFact::* member) {
	return static_cast<size_t>(
	    std::ranges::count_if(fact.rows, [member](const bind::ClipSidebarRowFact& row) { return row.*member; }));
}

/// @brief Pad rows 0 to 7 of @p fact, '#' where the pitch is the default root note SCALE's hold flashes.
std::string default_root_rows(const bind::ClipSidebarFact& fact) {
	std::string rows;
	for (const bind::ClipSidebarRowFact& row : fact.rows) {
		rows += row.default_root ? '#' : '.';
	}
	return rows;
}

/// @brief Pad rows 0 to 7 of @p frame's audition column, '#' where the pad is lit.
std::string lit_audition_rows(const script::Frame& frame) {
	constexpr size_t kAuditionX = kDisplayWidth + 1;
	std::string rows;
	for (size_t y = 0; y < kDisplayHeight; ++y) {
		rows += frame.pads[y][kAuditionX] != script::Frame::Rgb{} ? '#' : '.';
	}
	return rows;
}

/// @brief The synth's first oscillator a sample with three ranges: up to the note above pad row 0's, up to two notes
///        above that, and the rest.
void three_ranges() {
	auto* clip = static_cast<InstrumentClip*>(currentSong->getCurrentClip());
	auto* sound = static_cast<SoundInstrument*>(clip->output);
	deluge::edits::settingFor(*sound, "osc1/type", deluge::serialization::Value::make_text("sample"));
	for (int32_t i = 0; i < 3; i++) {
		(void)sound->sourceResources[0].ranges.insertMultiRange(i);
	}
	const int32_t row0 = clip->getYNoteFromYDisplay(0, currentSong) + sound->getTranspose();
	sound->sourceResources[0].ranges.getElement(0)->topNote = static_cast<int16_t>(row0 + 1);
	sound->sourceResources[0].ranges.getElement(1)->topNote = static_cast<int16_t>(row0 + 3);
	sound->sourceResources[0].ranges.getElement(2)->topNote = 32767;
	deluge::edits::recordRanges(*sound, 0);
}

/// @brief The main grid's 16 columns of @p frame, the sidebar left out (the default root's flash blinks there).
std::vector<script::Frame::Rgb> main_pads(const script::Frame& frame) {
	std::vector<script::Frame::Rgb> pads;
	for (const auto& row : frame.pads) {
		pads.insert(pads.end(), row.begin(), row.begin() + 16);
	}
	return pads;
}

/// @brief Pad row @p y's pitch on the current clip.
int32_t pitch_at(uint8_t y) {
	return static_cast<InstrumentClip*>(currentSong->getCurrentClip())->getYNoteFromYDisplay(y, currentSong);
}

} // namespace

// clang-format off
describe automation_scale("scenes/automation SCALE and the sidebar's facts around the view", $ {
	it("holds the scale-button mode while SCALE is held, the default root note flashing on its rows, as main does", _ {
		RootRun run{K::SYNTH};
		expect(sidebar().scale_mode_button).to_equal(false, "before the press");
		run.step(script::Step::press(ButtonId::Scale, true));
		const bind::ClipSidebarFact held = sidebar();
		expect(held.scale_mode_button).to_equal(true, "SCALE held");
		// `commandFlashRootNote` takes the song's root (`scale_commands::default_root`: C) and turns its flash on at the
		// press; `drawAuditionSquare` lights the rows whose note `same_pitch_class` as it: rows 0 to 7 play 60 to 72 in C
		// major, so C4 (row 0) and C5 (row 7).
		expect(currentSong->project.scale.key.root % 12).to_equal(0, "the song in C");
		expect(default_root_rows(held)).to_equal(std::string{"#......#"}, "rows 0 and 7");
		// The scene flashes them on its own clock: lit at the press, every other melodic audition pad black, then
		// dark and lit again a flash time apart.
		expect(lit_audition_rows(run.last)).to_equal(std::string{"#......#"}, "lit at the press");
		run.settle(static_cast<uint32_t>(deluge::ui::widgets::core::kFlashTime));
		expect(lit_audition_rows(run.last)).to_equal(std::string{"........"}, "dark a flash time on");
		run.settle(static_cast<uint32_t>(deluge::ui::widgets::core::kFlashTime));
		expect(lit_audition_rows(run.last)).to_equal(std::string{"#......#"}, "lit again");
		run.step(script::Step::press(ButtonId::Scale, false));
		expect(sidebar().scale_mode_button).to_equal(false, "SCALE let go");
	});

	// `main`'s `AutomationView::handleEditPadAction` edits only within `editPadActionUIModes` (notes pressed,
	// auditioning), which the scale-button mode is not; its shortcut selection runs before that check, so the
	// overview's pads and SHIFT's still select. `handleMutePadAction` and `handleAuditionPadAction` take a press only
	// within `mutePadActionUIModes` and `auditionPadActionUIModes`, which leave it out too.
	it("takes no param editor or note editor pad press while SCALE is held, as main's edit pads refuse it", _ {
		for (const bool notes : {false, true}) {
			RootRun run{K::SYNTH};
			run.feed(notes ? note_editor(K::SYNTH) : editor(K::SYNTH));
			// Held past the hold time: its release toggles no scale mode.
			run.feed(Steps{}.hold(ButtonId::Scale).wait(500));
			expect(sidebar().scale_mode_button).to_equal(true, "SCALE held");
			const std::vector<script::Frame::Rgb> before = main_pads(run.last);
			run.feed(Steps{}.pad(3, 5).pad(9, 2));
			expect(main_pads(run.last) == before).to_equal(true, notes ? "the note editor" : "the param editor");
			run.feed(Steps{}.release(ButtonId::Scale));
		}
	});

	it("takes no mute pad press while SCALE is held, as main's mute pads refuse it", _ {
		RootRun run{K::SYNTH};
		const uint8_t y = note_row(K::SYNTH, 0);
		run.feed(Steps{}.hold(ButtonId::Scale).wait(500).pad(kMute, y));
		expect(sidebar().rows[y].muted).to_equal(false, "under SCALE");
		run.feed(Steps{}.release(ButtonId::Scale).pad(kMute, y));
		expect(sidebar().rows[y].muted).to_equal(true, "SCALE let go");
	});

	it("lights SCALE as the clip's scale mode across a short press each way, as main does", _ {
		RootRun run{K::SYNTH};
		const auto* clip = static_cast<InstrumentClip*>(currentSong->getCurrentClip());
		const auto lit = [] {
			deluge::ui::scenes::spec::tick_shell();
			return deluge::ui::scenes::spec::led_lit(deluge::ui::shell::ButtonId::Scale);
		};
		const bool before = clip->in_scale_mode();
		run.feed(Steps{}.tap(ButtonId::Scale));
		expect(clip->in_scale_mode()).to_equal(!before, "toggled");
		expect(lit()).to_equal(clip->in_scale_mode(), "after one press");
		run.feed(Steps{}.tap(ButtonId::Scale));
		expect(clip->in_scale_mode()).to_equal(before, "toggled back");
		expect(lit()).to_equal(clip->in_scale_mode(), "after the second");
	});

	it("keeps older steps across SCALE's short presses each way, each press a step of its own", _ {
		RootRun run{K::SYNTH};
		actionLogger.deleteAllLogs();
		(void)deluge::edits::change_scale(
		    *currentSong,
		    deluge::edits::scale::ChangeRoot{.root = static_cast<int16_t>((currentSong->project.scale.key.root + 1) % 12)});
		const int32_t steps = undo_steps();
		expect(steps).to_equal(1, "the older step");
		run.feed(Steps{}.tap(ButtonId::Scale));
		run.feed(Steps{}.tap(ButtonId::Scale));
		expect(undo_steps()).to_equal(steps + 2);
	});

	it("learns the user scale for SCALE under LEARN, as main does", _ {
		RootRun run{K::SYNTH};
		run.forget_popups();
		run.feed(Steps{}.hold(ButtonId::Learn).tap(ButtonId::Scale).release(ButtonId::Learn));
		expect(run.popups).to_contain(std::string{"popup USER"});
		expect(sidebar().scale_mode_button).to_equal(false, "no scale-button mode");
	});

	it("takes the root from the one row auditioned for SCALE, that row kept where it is, as main does", _ {
		RootRun run{K::SYNTH};
		const uint8_t y = note_row(K::SYNTH, 2);
		const int32_t pitch = pitch_at(y);
		expect(currentSong->project.scale.key.root % 12).not_().to_equal(pitch % 12, "another root before");
		run.feed(Steps{}.down(kAudition, y).tap(ButtonId::Scale).up(kAudition, y));
		expect(currentSong->project.scale.key.root % 12).to_equal(pitch % 12, "the row's pitch the root");
		expect(pitch_at(y)).to_equal(pitch, "the row where it was");
		expect(sidebar().scale_mode_button).to_equal(false, "no scale-button mode");
	});

	it("opens the scale list for SCALE under SHIFT in scale mode, as main does", _ {
		RootRun run{K::SYNTH};
		expect(run.last.model).to_contain(std::string{" ui=t "}, "the view the current UI");
		run.feed(Steps{}.hold(ButtonId::Shift).tap(ButtonId::Scale).release(ButtonId::Shift));
		expect(run.last.model).to_contain(std::string{" root=t ui=m "}, "the scale list over the view");
		expect(sidebar().scale_mode_button).to_equal(false, "no scale-button mode");
	});

	it("hides a kit's selected drum under affect-entire while a menu is over the view, as main does", _ {
		RootRun run{K::KIT_AFFECT_ENTIRE};
		expect(sidebar().affect_entire_hides_drum).to_equal(false, "the view the current UI");
		run.feed(Steps{}.tap(ButtonId::SelectEnc));
		expect(run.last.model).to_contain(std::string{" menu_root="}, "the menu over the view");
		expect(sidebar().affect_entire_hides_drum).to_equal(true, "the menu over the view");
		run.feed(Steps{}.tap(ButtonId::Back));
		expect(sidebar().affect_entire_hides_drum).to_equal(false, "the view the current UI again");
	});

	it("marks the rows in the selected range while a range-dependent page is over the view, as main does", _ {
		RootRun run{K::SYNTH, false, three_ranges};
		expect(sidebar().selecting_ranges).to_equal(false, "no menu");
		// The sound menu over the view, then its first oscillator's multi-range page, as the menu's own navigation
		// reaches it.
		run.feed(Steps{}.tap(ButtonId::SelectEnc));
		deluge::ui::scenes::menu::MenuScene& menu = deluge::ui::scenes::menu_scene();
		menu.open(deluge::ui::scenes::menu::nodes::multi_range, menu.menu_context());
		run.settle();
		expect(run.last.model).to_contain(std::string{" root=t ui=m "}, "the page over the automation view");
		expect(menu.focused()).to_equal(&deluge::ui::scenes::menu::nodes::multi_range);
		const bind::ClipSidebarFact under = sidebar();
		expect(under.selecting_ranges).to_equal(true, "the range page over the view");
		const size_t within = rows_with(under, &bind::ClipSidebarRowFact::within_range);
		expect(within).to_be_greater_than(size_t{0});
		expect(within).to_be_less_than(under.rows.size());
	});

	// `main`'s CLIP, SESSION and KEYBOARD act only with no UI mode, and the scale-button mode is one.
	it("refuses CLIP, SESSION and KEYBOARD while SCALE is held, as main does", _ {
		RootRun run{K::SYNTH};
		run.feed(Steps{}.hold(ButtonId::Scale).wait(500));
		expect(sidebar().scale_mode_button).to_equal(true, "SCALE held");
		for (const ButtonId b : {ButtonId::Clip, ButtonId::Session, ButtonId::Keyboard}) {
			run.feed(Steps{}.tap(b));
			expect(run.last.model)
			    .to_contain(std::string{" root=t "},
			                std::format("the view is still the root after button {}", static_cast<int>(b)));
		}
		run.feed(Steps{}.release(ButtonId::Scale));
	});

	// A record count-in was a mode of its own (`UI_MODE_RECORD_COUNT_IN`), which `main`'s CLIP, SESSION and KEYBOARD
	// arms and its edit and mute pads (`editPadActionUIModes`, `mutePadActionUIModes`) did not take.
	it("refuses CLIP, SESSION, KEYBOARD and a mute pad during a record count-in, as main does", _ {
		RootRun run{K::SYNTH};
		const int32_t saved = playbackHandler.ticksLeftInCountIn;
		playbackHandler.ticksLeftInCountIn = 96;
		for (const ButtonId b : {ButtonId::Clip, ButtonId::Session, ButtonId::Keyboard}) {
			run.feed(Steps{}.tap(b));
			expect(run.last.model)
			    .to_contain(std::string{" root=t "},
			                std::format("the view is still the root after button {}", static_cast<int>(b)));
		}
		const uint8_t y = note_row(K::SYNTH, 0);
		run.feed(Steps{}.pad(kMute, y));
		expect(sidebar().rows[y].muted).to_equal(false, "the mute pad refused");
		playbackHandler.ticksLeftInCountIn = saved;
	});

	// A SCALE press the view was left under has no release in the next visit: it must not keep that visit's sidebar
	// pads waiting.
	it("takes a mute pad press after the view reopens with SCALE still held from the last visit", _ {
		RootRun run{K::SYNTH};
		const uint8_t y = note_row(K::SYNTH, 0);
		run.feed(Steps{}.hold(ButtonId::Scale).wait(500));
		RootRun::scene().open(deluge::edits::clipAddressFor(*getCurrentClip()), &currentSong->project);
		run.feed(Steps{}.pad(kMute, y));
		expect(sidebar().rows[y].muted).to_equal(true, "the press taken");
		run.feed(Steps{}.release(ButtonId::Scale));
	});
});
// clang-format on

DELUGE_SPEC(automation_scale_spec, automation_scale)
