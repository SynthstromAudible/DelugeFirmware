/// @file
/// @brief The transition frame per destination (`shell_host/clip_frames.h`) against legacy's frozen transition store.
///
/// Each example walks a transition case of the frozen oracle (`tests/golden/ui/note_edit_oracle/transition_*`) up to
/// the step that starts its animation, calls `clip_transition_frame` in that step's place, and compares the transition
/// store's rows 0-9 with the rows the oracle recorded after that step on the pre-rewire views. The opens are the
/// session rows' expand and the grid's and the arranger's explodes, the backs the rows' collapse and the grid's and the
/// arranger's implodes, on the synth, kit and MIDI songs, each clip opening in its own view, the keyboard or the
/// automation view, and the songs' audio clip.

#include "board_layout.hpp"
#include "gui/ui/shell_guest_note_session.h"
#include "gui/ui/shell_host/clip_frames.h"
#include "gui/ui/shell_host/host_ports.h"
#include "model/model_stack.h"
#include "project/clip_address.h"
#include "project/param_address.h"
#include "ui/scenes/automation/automation_scene.h"
#include "ui/scenes/automation/context.h"
#include "ui/scenes/bind/ports/root_views.h"

#include "definitions_cxx.hpp"
#include "gui/ui/ui.h"
#include "hid/led/pad_leds.h"
#include "model/clip/audio_clip.h"
#include "model/clip/instrument_clip.h"
#include "model/edits/edit.h"
#include "model/edits/set_param_value.h"
#include "model/project_bridge/param_ids.h"
#include "model/project_bridge/param_selection.h"
#include "model/song/song.h"
#include "modulation/params/param.h"

#include "support/differential/differential.h"
#include "support/differential/frozen.h"
#include "support/note_edit_rig.h"

#include <cstdint>
#include <cstring>
#include <filesystem>
#include <format>
#include <optional>
#include <string>
#include <vector>

#include "ui/shell/profile.h"

#include "cppspec.hpp"
#include "support/spec_main.h"

import deluge.ui.gfx.color;
import deluge.ui.gfx.palette;

using deluge::ui::gfx::Color;

namespace diff = deluge::ui::test::differential;
namespace ne = deluge::ui::test::note_edit;
namespace host = deluge::gui::shell_host;
using deluge::project::ClipAddress;
using deluge::ui::scenes::bind::AutomationEntry;
using deluge::ui::scenes::bind::ShortcutPad;
using deluge::ui::shell::ButtonId;

namespace {

using K = ne::SongKind;
using S = ne::Start;
using O = ne::ClipOpensIn;

/// @brief Where the oracle's transition cases are.
std::filesystem::path oracle_dir() {
	return std::filesystem::path{GOLDEN_ROOT} / "ui" / "note_edit_oracle";
}

/// @brief A transition case's steps as the differential spec builds them: the open, its animation run out, then
///        SESSION tapped and that animation run out.
std::vector<diff::Step> case_steps(S start, bool audio) {
	std::vector<diff::Step> s;
	const auto pad = [&](uint8_t x, uint8_t y) {
		s.push_back(diff::Step::pad(x, y, true));
		s.push_back(diff::Step::pad(x, y, false));
	};
	const auto idle = [&] { s.push_back(diff::Step::turn(ne::kIdle, 0).then_wait(600)); };
	switch (start) {
	case S::SESSION_ROWS:
		pad(3, audio ? 7 : 6);
		break;
	case S::SESSION_GRID:
		pad(17, 6);
		pad(audio ? 1 : 0, 7);
		break;
	default:
		pad(4, 0);
		break;
	}
	idle();
	s.push_back(diff::Step::press(ButtonId::Session, true));
	s.push_back(diff::Step::press(ButtonId::Session, false));
	idle();
	return s;
}

/// @brief The index of the step that opens the clip (the pad's release), and of the one that goes back: SESSION's
///        release from the instrument clip view and the audio clip view, its press from the automation view and the
///        keyboard. A frame index is the step's own plus one.
struct Triggers {
	size_t open;
	size_t back;
};
Triggers triggers(S start, bool back_on_release) {
	const size_t release = back_on_release ? 1 : 0;
	return start == S::SESSION_GRID ? Triggers{3, 5 + release} : Triggers{1, 3 + release};
}

/// @brief The transition store's rows in a frozen frame's model: everything after the digests' first line.
std::string store_rows(const diff::Frame& f) {
	const size_t nl = f.model.find('\n');
	return nl == std::string::npos ? std::string{} : f.model.substr(nl + 1);
}

/// @brief The window the clip navigation shows, triplets off: its scroll, and a screen's width of its zoom on.
host::ClipTimeWindow navigation_window() {
	const auto& v = currentSong->persistentView;
	const auto start = static_cast<int32_t>(v.xScroll[NAVIGATION_CLIP]);
	return {.start = start, .end = start + static_cast<int32_t>(kDisplayWidth * v.xZoom[NAVIGATION_CLIP])};
}

const char* song_name(K k) {
	return k == K::KIT ? "kit" : k == K::MIDI ? "midi" : "synth";
}
const char* start_name(S s) {
	return s == S::SESSION_ROWS ? "rows" : s == S::SESSION_GRID ? "grid" : "arranger";
}
const char* opens_name(O o) {
	return o == O::KEYBOARD ? "keyboard" : o == O::AUTOMATION ? "automation" : "clip";
}

/// @brief One transition case, walked up to an animation's step and the frame drawn there by the host.
struct Walk {
	ne::Rig rig{K::SYNTH};
	ne::LiveSide live{rig};

	/// @brief The case's start entered, then its steps fed and read as `diff::record` feeds and reads them, up to the
	///        step at @p trigger (not fed).
	void to(const std::vector<diff::Step>& steps, size_t trigger) {
		live.enter();
		uint32_t at = diff::kFirstFrameMs;
		(void)live.frame(at);
		for (size_t i = 0; i < trigger; ++i) {
			at += 1;
			live.feed(steps[i], at);
			at += steps[i].wait_ms;
			(void)live.frame(at);
		}
	}
};

/// @brief The play cursor off while a case runs: the frozen frames hold the clip view's pads without its tick column.
struct FlashCursorOff {
	uint8_t saved = PadLEDs::flashCursor;
	FlashCursorOff() { PadLEDs::flashCursor = FLASH_CURSOR_OFF; }
	~FlashCursorOff() { PadLEDs::flashCursor = saved; }
	FlashCursorOff(const FlashCursorOff&) = delete;
	FlashCursorOff& operator=(const FlashCursorOff&) = delete;
};

} // namespace

// clang-format off
describe clip_frames("shell_host/clip_frames: a clip's transition frame, drawn by its destination's host function", $ {
	it("draws each instrument clip destination's open and back as legacy drew them, stopped and playing", _ {
		const FlashCursorOff cursor_off;
		Walk w;
		for (const bool playing : {false, true}) {
			for (const K k : {K::SYNTH, K::KIT, K::MIDI}) {
				for (const O o : {O::INSTRUMENT_CLIP, O::KEYBOARD, O::AUTOMATION}) {
					for (const S start : {S::SESSION_ROWS, S::SESSION_GRID, S::ARRANGER}) {
						const std::string name = std::format("transition_{} {} {} ({})", start_name(start), song_name(k),
						                                     opens_name(o), playing ? "playing" : "stopped");
						const std::optional<std::string> text =
						    diff::read_file(oracle_dir() / diff::frozen_file_name(name));
						const std::optional<std::vector<diff::Frame>> frames =
						    text ? diff::frozen_decode(*text) : std::nullopt;
						expect(frames.has_value()).to_be_true(name + " is frozen");
						if (!frames) {
							continue;
						}
						w.rig.kind = k;
						w.rig.start = start;
						w.rig.opens_in = o;
						w.rig.playing = playing;
						const host::ClipDestination want = o == O::KEYBOARD     ? host::ClipDestination::KEYBOARD
						                                   : o == O::AUTOMATION ? host::ClipDestination::AUTOMATION
						                                                        : host::ClipDestination::INSTRUMENT_CLIP;
						const std::vector<diff::Step> steps = case_steps(start, false);
						const Triggers t = triggers(start, o == O::INSTRUMENT_CLIP);
						const bool rows = start == S::SESSION_ROWS;

						w.to(steps, t.open);
						const ClipAddress clip{w.rig.f.clip->id()};
						expect(host::clip_destination(clip)).to_equal(want, name);
						// The mode the caller sets before it asks.
						currentUIMode = rows ? UI_MODE_INSTRUMENT_CLIP_EXPANDING : UI_MODE_EXPLODE_ANIMATION;
						const std::optional<host::ClipFrame> open =
						    host::clip_transition_frame(clip, rows ? host::FrameUse::EXPAND : host::FrameUse::EXPLODE);
						currentUIMode = UI_MODE_NONE;
						expect(open.has_value()).to_be_true(name + " opens");
						if (open) {
							expect(currentSong->persistentView.tripletsOn).to_be_false();
							expect(*open).to_equal(host::ClipFrame{.destination = want, .window = navigation_window()}, name + ": the open");
						}
						expect(ne::store_digest()).to_equal(store_rows((*frames)[t.open + 1]), name + ": the open's store rows");

						w.to(steps, t.back); // a fresh song: the clip's address is the new one's
						const ClipAddress again{w.rig.f.clip->id()};
						const std::optional<host::ClipFrame> back =
						    host::clip_transition_frame(again, rows ? host::FrameUse::COLLAPSE : host::FrameUse::IMPLODE);
						expect(back.has_value()).to_be_true(name + " goes back");
						if (back) {
							expect(*back).to_equal(host::ClipFrame{.destination = want, .window = navigation_window()}, name + ": the back");
						}
						expect(ne::store_digest()).to_equal(store_rows((*frames)[t.back + 1]), name + ": the back's store rows");
					}
				}
			}
		}
	});

	it("draws no pads for the audio clip's open, and implodes from the image on the LEDs", _ {
		Walk w;
		for (const bool playing : {false, true}) {
			for (const S start : {S::SESSION_ROWS, S::SESSION_GRID, S::ARRANGER_AUDIO}) {
				const std::string name = std::format("transition_{} audio ({})", start_name(start),
				                                     playing ? "playing" : "stopped");
				const std::optional<std::string> text = diff::read_file(oracle_dir() / diff::frozen_file_name(name));
				const std::optional<std::vector<diff::Frame>> frames = text ? diff::frozen_decode(*text) : std::nullopt;
				expect(frames.has_value()).to_be_true(name + " is frozen");
				if (!frames) {
					continue;
				}
				w.rig.kind = K::SYNTH;
				w.rig.start = start;
				w.rig.opens_in = O::INSTRUMENT_CLIP;
				w.rig.playing = playing;
				const std::vector<diff::Step> steps = case_steps(start, true);
				const Triggers t = triggers(start, true);
				const bool rows = start == S::SESSION_ROWS;

				w.to(steps, t.open);
				// The caller makes the clip current before it asks.
				currentSong->setCurrentClip(w.rig.audio);
				const ClipAddress clip{w.rig.audio->id()};
				expect(host::clip_destination(clip)).to_equal(host::ClipDestination::AUDIO_CLIP, name);
				const std::optional<host::ClipFrame> open =
				    host::clip_transition_frame(clip, rows ? host::FrameUse::EXPAND : host::FrameUse::EXPLODE);
				expect(open.has_value()).to_be_true(name + " opens");
				if (open) {
					expect(*open).to_equal(host::ClipFrame{.destination = host::ClipDestination::AUDIO_CLIP,
					                                       .window = navigation_window(),
					                                       .pads_drawn = false},
					                         name + ": the open");
				}
				expect(ne::store_digest()).to_equal(store_rows((*frames)[t.open + 1]), name + ": the open's store rows");

				w.to(steps, t.back); // a fresh song, its audio clip opened by the case's own steps
				const ClipAddress again{w.rig.audio->id()};
				const std::optional<host::ClipFrame> back =
				    host::clip_transition_frame(again, rows ? host::FrameUse::COLLAPSE : host::FrameUse::IMPLODE);
				expect(back.has_value()).to_be_true(name + " goes back");
				if (back) {
					expect(back->pads_drawn).to_be_false(name + ": the back draws no pads");
				}
				expect(ne::store_digest()).to_equal(store_rows((*frames)[t.back + 1]), name + ": the back's store rows");
			}
		}
	});

	it("opens a clip on the keyboard before the automation view, and an audio clip on the automation view", _ {
		ne::Rig rig{K::SYNTH};
		InstrumentClip& clip = *rig.f.clip;
		const ClipAddress address{clip.id()};
		expect(host::clip_destination(address)).to_equal(host::ClipDestination::INSTRUMENT_CLIP);
		clip.onAutomationClipView = true;
		expect(host::clip_destination(address)).to_equal(host::ClipDestination::AUTOMATION);
		clip.onKeyboardScreen = true;
		expect(host::clip_destination(address)).to_equal(host::ClipDestination::KEYBOARD);
		clip.onKeyboardScreen = false;
		clip.onAutomationClipView = false;

		const ClipAddress audio{rig.audio->id()};
		expect(host::clip_destination(audio)).to_equal(host::ClipDestination::AUDIO_CLIP);
		rig.audio->onAutomationClipView = true;
		expect(host::clip_destination(audio)).to_equal(host::ClipDestination::AUTOMATION);
		rig.audio->onAutomationClipView = false;
	});

	it("draws the automation view's open without opening its scene: the entry asked for and the model wait for the open", _ {
		Walk w;
		w.rig.kind = K::SYNTH;
		w.rig.start = S::SESSION_ROWS;
		w.rig.opens_in = O::AUTOMATION;
		const std::vector<diff::Step> steps = case_steps(S::SESSION_ROWS, false);
		w.to(steps, triggers(S::SESSION_ROWS, false).open);
		::Clip& clip = *getCurrentClip();
		const auto shortcut_of = [&clip] {
			return std::format("{},{}", clip.lastSelectedParamShortcutX, clip.lastSelectedParamShortcutY);
		};
		const std::string shortcut = shortcut_of();
		auto& scene = deluge::ui::scenes::automation::automation_scene();
		const deluge::ui::scenes::automation::Mode mode = scene.mode();
		// An entry asked for the switch's open: the note editor, which writes the clip's shortcut as it opens. The
		// switch draws its transition frame before it opens the view.
		scene.open_on(AutomationEntry{.mode = AutomationEntry::Mode::NOTE_VELOCITY,
		                              .velocity_shortcut = ShortcutPad{.x = 15, .y = 1}},
		              [&] {
			              currentUIMode = UI_MODE_INSTRUMENT_CLIP_EXPANDING;
			              (void)host::clip_transition_frame(ClipAddress{clip.id()}, host::FrameUse::EXPAND);
			              currentUIMode = UI_MODE_NONE;
			              expect(shortcut_of()).to_equal(shortcut, "the clip's shortcut");
			              expect(static_cast<int>(scene.mode())).to_equal(static_cast<int>(mode), "the scene's editor");
			              scene.open(ClipAddress{clip.id()}, &currentSong->project);
		              });
		expect(static_cast<int>(scene.mode()))
		    .to_equal(static_cast<int>(deluge::ui::scenes::automation::Mode::Note), "the open takes the entry asked for");
	});

	// `main`'s transitions call `renderMainPads` with no undefined area: `renderAutomationColumn` draws every column, and
	// past the clip's end its square's width goes negative, its middle position with it, where
	// `getValuePossiblyAtPos` answers the lane's value now.
	it("draws the lane's value past the automation editor's clip end in a transition, as main's renderAutomationColumn does", _ {
		Walk w;
		w.rig.kind = K::SYNTH;
		w.rig.start = S::SESSION_ROWS;
		w.rig.opens_in = O::AUTOMATION;
		const std::vector<diff::Step> steps = case_steps(S::SESSION_ROWS, false);
		w.to(steps, triggers(S::SESSION_ROWS, false).open);
		::Clip& clip = *getCurrentClip();
		clip.selectedParam = deluge::bridge::pluginParamOf(deluge::modulation::params::Kind::Patched,
		                                                   deluge::modulation::params::LOCAL_LPF_FREQ);
		expect(clip.selectedParam.has_value()).to_be_true();
		// The filter halfway open, unautomated: a bar some rows high.
		const deluge::project::ParamAddress lpf{
		    .owner = deluge::project::OwnerId::instrument(*clip.output->id()),
		    .space = deluge::project::ParamSpace::ENGINE,
		    .id = deluge::bridge::paramIdOf(deluge::modulation::params::Kind::Patched,
		                                    deluge::modulation::params::LOCAL_LPF_FREQ),
		    .clip_id = clip.id()};
		deluge::edits::Context ctx{*currentSong, currentSong->project};
		deluge::edits::SetParamValue half{lpf, 0, 0, 0, deluge::edits::SetParamValue::Resolve::EXACT, true,
		                                  deluge::edits::SetParamValue::Write::SETUP};
		expect(deluge::edits::apply(ctx, half)).to_equal(Error::NONE);
		// Half the screen past the clip's end.
		currentSong->persistentView.xScroll[NAVIGATION_CLIP] = 0;
		currentSong->persistentView.xZoom[NAVIGATION_CLIP] = static_cast<uint32_t>(clip.loopLength()) >> 3;
		currentUIMode = UI_MODE_INSTRUMENT_CLIP_EXPANDING;
		(void)host::clip_transition_frame(ClipAddress{clip.id()}, host::FrameUse::EXPAND);
		currentUIMode = UI_MODE_NONE;
		const auto column = [](int32_t x) {
			std::string pads;
			for (int32_t y = 0; y < kDisplayHeight; ++y) {
				const Color& c = PadLEDs::imageStore[1 + y][x];
				pads += std::format("{},{},{} ", c.r, c.g, c.b);
			}
			return pads;
		};
		// `renderAutomationUnipolarSquare` at the knob's middle (64), unautomated: the rows whose
		// `nonPatchCableMinPadDisplayValues` (0, 17, 33, 49, 65, …) reach 64 in their `rowTailColour`, the rest black.
		const std::string bar = "2,53,2 9,46,2 17,38,2 24,31,2 0,0,0 0,0,0 0,0,0 0,0,0 ";
		expect(column(0)).to_equal(bar, "column 0, inside the clip");
		for (int32_t x = 8; x < kDisplayWidth; ++x) {
			expect(column(x)).to_equal(bar, std::format("column {} past the end", x));
		}
		clip.selectedParam.reset();
	});

	// `main`'s note editor in a transition draws each column from its row's square info (`renderNoteEditor` →
	// `renderNoteColumn` → `renderNoteSquare`): `NoteRow::getRowSquareInfo` fills only the squares before the row's
	// loop length, leaving the rest `SQUARE_NO_NOTE`, which `renderNoteSquare` erases to black; the folded editor's
	// `VelocityFold::render` skips those squares the same way. Past the end the note editor draws nothing.
	it("draws nothing past the note editor's clip end in a transition, as main's renderNoteSquare erases a square with "
	   "no note",
	   _ {
		   Walk w;
		   w.rig.kind = K::SYNTH;
		   w.rig.start = S::SESSION_ROWS;
		   w.rig.opens_in = O::AUTOMATION;
		   const std::vector<diff::Step> steps = case_steps(S::SESSION_ROWS, false);
		   w.to(steps, triggers(S::SESSION_ROWS, false).open);
		   ::Clip& clip = *getCurrentClip();
		   // The velocity shortcut remembered with no param selected: the note editor.
		   clip.selectedParam.reset();
		   clip.lastSelectedParamShortcutX = 15;
		   clip.lastSelectedParamShortcutY = 1;
		   // Half the screen past the clip's end.
		   currentSong->persistentView.xScroll[NAVIGATION_CLIP] = 0;
		   currentSong->persistentView.xZoom[NAVIGATION_CLIP] = static_cast<uint32_t>(clip.loopLength()) >> 3;
		   // A note on every square inside the clip, on every row the pads show: whichever row the editor edits.
		   alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
		   ModelStackWithTimelineCounter* stack = setupModelStackWithTimelineCounter(memory, currentSong, &clip);
		   for (int32_t y = 0; y < kDisplayHeight; ++y) {
			   ModelStackWithNoteRow* row =
			       ne::detail::melodic_row_on_screen(stack, static_cast<InstrumentClip&>(clip), y);
			   for (int32_t x = 0; x < 8; ++x) {
				   ne::detail::add_note(row, x, 100);
			   }
		   }
		   // The note editor's row: pad row 3's.
		   deluge::gui::ui::shared_note_edit_session().select_row(
		       3, host::host_ports().velocity_facts->row_at(ClipAddress{clip.id()}, 3));
		   currentUIMode = UI_MODE_INSTRUMENT_CLIP_EXPANDING;
		   (void)host::clip_transition_frame(ClipAddress{clip.id()}, host::FrameUse::EXPAND);
		   currentUIMode = UI_MODE_NONE;
		   const auto column = [](int32_t x) {
			   std::string pads;
			   for (int32_t y = 0; y < kDisplayHeight; ++y) {
				   pads += PadLEDs::imageStore[1 + y][x] == deluge::ui::gfx::colors::black ? '.' : '#';
			   }
			   return pads;
		   };
		   std::string inside;
		   for (int32_t x = 0; x < 8; ++x) {
			   inside += column(x);
		   }
		   expect(inside).to_contain(std::string{"#"}, "the row's notes drawn inside the clip");
		   for (int32_t x = 8; x < kDisplayWidth; ++x) {
			   expect(column(x)).to_equal(std::string(kDisplayHeight, '.'), std::format("column {} past the end", x));
		   }
		   clip.lastSelectedParamShortcutX = kNoSelection;
		   clip.lastSelectedParamShortcutY = kNoSelection;
		   deluge::gui::ui::shared_note_edit_session().reset();
	   });

	it("draws nothing for a clip the song lacks or does not have current", _ {
		ne::Rig rig{K::SYNTH};
		std::memset(PadLEDs::imageStore, 0, sizeof(PadLEDs::imageStore));
		const std::string blank = ne::store_digest();
		uint32_t unknown = 1;
		while (currentSong->clipForId(unknown) != nullptr) {
			++unknown;
		}
		expect(host::clip_transition_frame(ClipAddress{unknown}, host::FrameUse::EXPLODE).has_value()).to_be_false();
		expect(host::clip_transition_frame(ClipAddress{rig.audio->id()}, host::FrameUse::IMPLODE).has_value())
		    .to_be_false();
		expect(ne::store_digest()).to_equal(blank);
	});
});
// clang-format on

DELUGE_SPEC(clip_frames_spec, clip_frames)
