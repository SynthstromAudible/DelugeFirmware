/// @file
/// @brief The arranger, its scene hosted as the root: the pads it claims, held tracks' undo steps, moves and landings,
///        auditions ended with the view, learn through the root view, and the render a closing UI brings.

#include "app/composition.h"
#include "definitions_cxx.hpp"
#include "gui/ui/root_ui.h"
#include "gui/ui/shell_guest_services.h"
#include "gui/ui/shell_runtime.h"
#include "gui/ui/ui.h"
#include "model/song/song.h"
#include "playback/playback_handler.h"
#include "ports/arrangement_rows.h"
#include "ports/automation_view.h"
#include "ports/knob_focus.h"
#include "ports/session_root.h"
#include "ports/track_edits.h"
#include "ports/view.h"
#include "processing/audio_output.h"
#include "project/topology/ids.h"
#include "support/arranger_rig.h"
#include "support/held_gestures.h"
#include "support/learn_cable.h"
#include "support/midi_live_group.h"
#include "support/preset_card.h"
#include "support/root_input.h"
#include "support/shell_frame.h"

#include "model/drum/drum.h"
#include "model/instrument/kit.h"
#include "model/instrument/non_audio_instrument.h"
#include "ports/arranger_root.h"
#include "processing/stem_export/stem_export.h"
#include "project/topology/topology.h"
#include "support/scene_steps.h"
#include "ui/controls/knob_focus.h"
#include "ui/scenes/arranger/arranger_scene.h"
#include "ui/shell/gesture.h"
#include "ui/shell/profile.h"
#include "ui/views/oled/clip_name.h"
#include "ui/views/oled/session_main.h"
#include "ui/widgets/core/input.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <expected>
#include <filesystem>
#include <format>
#include <iterator>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <variant>
#include <vector>

#include "cppspec.hpp"
#include "support/spec_main.h"

/// @brief The global MIDI command waiting for the playback's slow routine (`playback/playback_handler.cpp`, no header).
extern GlobalMIDICommand pendingGlobalMIDICommand;

namespace diff = deluge::ui::test::differential;
namespace ar = deluge::ui::test::arranger;

namespace {

/// @brief A pad as the board gives it: held in the shell's lowering, which the ports read, and dispatched through
///        legacy's matrix, as this spec's rig drives the views.
void board_pad(uint8_t x, uint8_t y, uint8_t velocity) {
	deluge::app::legacy_app().shell().lowering().note_live_pad(x, y, velocity);
	deluge::ui::test::root_input::pad(x, y, velocity);
}

} // namespace
using deluge::ui::shell::ButtonId;
using deluge::ui::widgets::core::EncoderRole;

namespace {

/// @brief Builds a case's steps as a parity script writes them.
struct Steps {
	std::vector<diff::Step> s;
	Steps& pad(uint8_t x, uint8_t y) { return down(x, y).up(x, y); }
	Steps& down(uint8_t x, uint8_t y) {
		s.push_back(diff::Step::pad(x, y, true));
		return *this;
	}
	Steps& up(uint8_t x, uint8_t y) {
		s.push_back(diff::Step::pad(x, y, false));
		return *this;
	}
	/// @brief A pad pressed and still held @p ms later.
	Steps& wait_down(uint8_t x, uint8_t y, uint16_t ms) {
		s.push_back(diff::Step::pad(x, y, true).then_wait(ms));
		return *this;
	}
	Steps& turn(EncoderRole role, int8_t detents) {
		s.push_back(diff::Step::turn(role, detents));
		return *this;
	}
};

/// @brief The pad columns: the status pads and the audition pads.
constexpr uint8_t kStatus = 16;
constexpr uint8_t kAudition = 17;

/// @return The topology's track ids, in the song's order.
std::vector<uint32_t> track_ids() {
	std::vector<uint32_t> out;
	for (const deluge::project::Track& track : currentSong->project.topology.tracks()) {
		out.push_back(std::to_underlying(track.id));
	}
	return out;
}

/// @brief The presets a new track or a type change reads (`card-preset-load.card`'s SYNTHS, KITS and MIDI), written
///        once.
void write_presets_once() {
	static bool written = false;
	if (!written) {
		deluge::ui::scenes::spec::write_load_presets();
		written = true;
	}
}

} // namespace

// clang-format off
describe arranger_differential("scenes/arranger: the arranger hosted as the root", $ {
	write_presets_once();

	it("claims the status column for the same-moment path, and no main or audition pad", _ {
		const auto& scene = deluge::ui::scenes::arranger::arranger_scene();
		for (uint8_t y = 0; y < 8; ++y) {
			expect(scene.claims_live_pad(kStatus, y)).to_equal(true);
			expect(scene.claims_live_pad(kAudition, y)).to_equal(false);
			expect(scene.claims_live_pad(0, y)).to_equal(false);
			expect(scene.claims_live_pad(15, y)).to_equal(false);
		}
	});

	it("makes a held track's moves one undo step, and a second hold of it a step of its own", _ {
		ar::Rig rig;
		ar::ShimSide side{rig};
		side.enter();
		const deluge::project::TrackId held = ar::track(1);
		uint32_t at = diff::kFirstFrameMs;
		const auto hold_and_turn = [&](int8_t detents) {
			for (const diff::Step& step : Steps{}.down(kAudition, 1).turn(EncoderRole::Vertical, detents).s) {
				side.feed(step, ++at);
				(void)side.frame(at += 10);
			}
			// The rows scrolled with the track, so it is still under the finger: the pad let go is the one pressed
			for (const diff::Step& step : Steps{}.up(kAudition, 1).s) {
				side.feed(step, ++at);
				(void)side.frame(at += 10);
			}
		};
		hold_and_turn(2);
		const std::vector<uint32_t> first = track_ids();
		hold_and_turn(1);
		expect(std::to_underlying(ar::track(4))).to_equal(std::to_underlying(held)); // moved two places, then one
		expect(ar::undo_depth()).to_equal(2);
		pendingGlobalMIDICommand = GlobalMIDICommand::UNDO;
		playbackHandler.slowRoutine();
		(void)side.frame(at += 10);
		expect(ar::undo_depth()).to_equal(1);
		expect(track_ids()).to_equal(first);
	});

	it("closes a held track's moves when the view ends the hold, so its next hold is a step of its own", _ {
		ar::Rig rig;
		ar::ShimSide side{rig};
		side.enter();
		uint32_t at = diff::kFirstFrameMs;
		const auto feed = [&](const Steps& steps) {
			for (const diff::Step& step : steps.s) {
				side.feed(step, ++at);
				(void)side.frame(at += 10);
			}
		};
		feed(Steps{}.down(kAudition, 1).turn(EncoderRole::Vertical, 1));
		const std::vector<uint32_t> first = track_ids();
		// What leaving the view does to the hold, the view staying the root: the press it ended is let go after
		deluge::ui::scenes::arranger::arranger_scene().on_exit();
		feed(Steps{}.up(kAudition, 1).down(kAudition, 1).turn(EncoderRole::Vertical, 1).up(kAudition, 1));
		expect(ar::undo_depth()).to_equal(2);
		pendingGlobalMIDICommand = GlobalMIDICommand::UNDO;
		playbackHandler.slowRoutine();
		(void)side.frame(at += 10);
		expect(track_ids()).to_equal(first);
	});

	it("refuses a MIDI undo while an instance is held, and takes one once let go", _ {
		ar::Rig rig;
		ar::ShimSide side{rig};
		side.enter();
		uint32_t at = diff::kFirstFrameMs;
		for (const diff::Step& step : Steps{}.pad(6, 1).pad(3, 1).wait_down(6, 1, 600).s) {
			side.feed(step, ++at);
		}
		(void)side.frame(at += 600);
		const size_t made = ar::instances(1).size();
		const int32_t steps = ar::undo_depth();
		pendingGlobalMIDICommand = GlobalMIDICommand::UNDO;
		playbackHandler.slowRoutine();
		(void)side.frame(++at);
		expect(ar::instances(1).size()).to_equal(made);
		expect(ar::undo_depth()).to_equal(steps);
		side.feed(diff::Step::pad(6, 1, false), ++at);
		pendingGlobalMIDICommand = GlobalMIDICommand::UNDO;
		playbackHandler.slowRoutine();
		(void)side.frame(++at);
		expect(ar::undo_depth()).to_equal(steps - 1);
	});

	it("mutes a track from its status pad at the press, and makes a main pad's instance at the press", _ {
		ar::Rig rig;
		ar::ShimSide scene{rig};
		scene.enter();
		deluge::ui::test::root_input::pad(kStatus, 1, 64);
		expect(currentSong->getOutputFromIndex(1)->mutedInArrangementMode).to_be_true("muted at the press");
		deluge::ui::test::root_input::pad(kStatus, 1, 0);
		expect(ar::instances(1).size()).to_equal(size_t{1});
		deluge::ui::test::root_input::pad(5, 1, 64);
		expect(ar::instances(1).size()).to_equal(size_t{2});
		deluge::ui::test::root_input::pad(5, 1, 0);
		deluge::ui::test::root_input::tick();
	});

	it("ends a held track's audition when the view is left", _ {
		ar::Rig rig;
		ar::ShimSide scene{rig};
		scene.song = ar::SongKind::ARRANGED;
		scene.enter();
		(void)scene.frame(diff::kFirstFrameMs);
		// The kit's row: its audition drum's flag shows the note.
		scene.feed(diff::Step::pad(kAudition, 1, true), diff::kFirstFrameMs + 1);
		(void)scene.frame(diff::kFirstFrameMs + 2);
		const auto auditioning = [] {
			const auto* const kit = static_cast<const Kit*>(currentSong->getOutputFromIndex(1));
			bool any = false;
			for (int32_t i = 0; const Drum* drum = kit->drum_at(i); ++i) {
				any = any || drum->auditioned;
			}
			return std::format("{}", any);
		};
		expect("held: " + auditioning()).to_equal(std::string{"held: true"});
		// Left with the pad still down, as a song load or another root opened from outside the view leaves it.
		change_root(deluge::ui::scenes::root_kind::kSession);
		ar::ShimSide::drain();
		expect("left: " + auditioning()).to_equal(std::string{"left: false"});
	});

	it("gives a new instance its clip from the last touched instance's own track after a track made below that track "
	   "takes its place",
	   _ {
		   ar::Rig rig;
		   ar::ShimSide scene{rig};
		   scene.song = ar::SongKind::ARRANGED;
		   scene.enter();
		   uint32_t at = diff::kFirstFrameMs;
		   (void)scene.frame(at);
		   Output* const kit = currentSong->getOutputFromIndex(1);
		   const auto row_of = [](Output* output) {
			   return static_cast<uint8_t>(currentSong->getOutputIndex(output)
			                               - currentSong->persistentView.arrangementYScroll);
		   };
		   const auto tap = [&](uint8_t x, uint8_t y, uint32_t hold_ms) {
			   scene.feed(diff::Step::pad(x, y, true), ++at);
			   (void)scene.frame(++at);
			   at += hold_ms;
			   scene.feed(diff::Step::pad(x, y, false), ++at);
			   (void)scene.frame(++at);
		   };
		   // The kit's empty time at square 8, where the synth holds an arrangement-only instance, held past a tap:
		   // the kit's new instance there, with its own clip, is the last touched.
		   tap(8, row_of(kit), 600);
		   // A track made at the first place: the synth now holds the place the kit held.
		   scene.feed(diff::Step::turn(EncoderRole::Vertical, -1), ++at);
		   (void)scene.frame(++at);
		   tap(kAudition, 0, 400);
		   ar::settle_loads();
		   (void)scene.frame(++at);
		   expect(currentSong->getOutputIndex(kit)).to_equal(2);
		   // The kit's empty time at square 10: its clip comes from the kit's touched instance, not from the synth's
		   // arrangement-only one (which would leave it empty, given an arrangement-only clip of its own).
		   tap(10, row_of(kit), 0);
		   const std::string tracks = ar::model_digest();
		   const size_t from = tracks.find("[2 t2 ");
		   const std::string kit_entry = tracks.substr(from, tracks.find(']', from) - from);
		   expect(kit_entry.find("@3840+384c3s") != std::string::npos ? std::string{}
		                                                               : kit_entry)
		       .to_equal(std::string{});
	   });

	it("moves a held track as many places as a vertical turn's detents, under the finger: SELECT, a type button, "
	   "its status pad and its pad's release act on it, and the track it passed is left alone",
	   _ {
		   enum class Then : uint8_t { RELEASE, SELECT, TYPE };
		   for (const Then then : {Then::RELEASE, Then::SELECT, Then::TYPE}) {
			   ar::Rig rig;
			   ar::ShimSide scene{rig};
			   scene.song = ar::SongKind::ARRANGED;
			   scene.enter();
			   uint32_t at = diff::kFirstFrameMs;
			   (void)scene.frame(at);
			   const auto& arranger = deluge::ui::scenes::arranger::arranger_scene();
			   auto* const midi = static_cast<NonAudioInstrument*>(currentSong->getOutputFromIndex(2));
			   auto* const cv = static_cast<NonAudioInstrument*>(currentSong->getOutputFromIndex(3));
			   auto* const audio = static_cast<AudioOutput*>(currentSong->getOutputFromIndex(4));
			   const deluge::project::TrackId midi_id{*midi->id()};
			   const int32_t cv_channel = cv->getChannel();
			   const auto audio_input = audio->inputChannel;
			   // The tracks the MIDI track passes, the CV and the audio track: neither auditioned, nor changed.
			   const auto passed = [&] {
				   return std::format("cv {} ch {}, audio input {}", cv->isAnyAuditioningHappening(),
				                      cv->getChannel() == cv_channel, audio->inputChannel == audio_input);
			   };
			   const std::string untouched = "cv false ch true, audio input true";
			   const int32_t channel = midi->getChannel();
			   const auto screen_text = [] {
				   const deluge::ui::views::oled::SessionMain screen =
				       deluge::ui::scenes::arranger::arranger_scene().present_oled();
				   const auto* const names = std::get_if<deluge::ui::views::oled::ClipNameScreen>(&screen);
				   return names == nullptr ? std::string{"not the names"}
				                           : std::format("{} / {} / {}", names->type_text, names->name, names->info);
			   };
			   const auto hold = [&] {
				   const auto& held = arranger.held_track();
				   if (!held) {
					   return std::string{"none"};
				   }
				   const std::optional<uint8_t> row = held->y;
				   return std::format("{} row {}", held->track == midi_id ? "midi" : "other", row ? int{*row} : -1);
			   };
			   scene.feed(diff::Step::pad(kAudition, 2, true), ++at);
			   (void)scene.frame(++at);
			   // Two detents: the MIDI track moves two places, past the CV and the audio track, and the rows scroll
			   // two, so it stays on the pressed row, the audio track on the row below.
			   scene.feed(diff::Step::turn(EncoderRole::Vertical, 2), ++at);
			   (void)scene.frame(++at);
			   const int32_t scroll = currentSong->persistentView.arrangementYScroll;
			   expect(std::format("{}; midi at {} on row {}, audio on row {}", hold(), currentSong->getOutputIndex(midi),
			                      currentSong->getOutputIndex(midi) - scroll, currentSong->getOutputIndex(audio) - scroll))
			       .to_equal(std::string{"midi row 2; midi at 4 on row 2, audio on row 1"});
			   expect(passed()).to_equal(untouched);
			   switch (then) {
			   case Then::RELEASE: {
				   expect(midi->isAnyAuditioningHappening()).to_equal(true);
				   // The held row's own status pad does nothing; the row below's mutes the audio track there.
				   for (const uint8_t y : {uint8_t{2}, uint8_t{1}}) {
					   scene.feed(diff::Step::pad(kStatus, y, true), ++at);
					   scene.feed(diff::Step::pad(kStatus, y, false), ++at);
					   (void)scene.frame(++at);
				   }
				   expect(std::format("midi {} audio {}", midi->mutedInArrangementMode, audio->mutedInArrangementMode))
				       .to_equal(std::string{"midi false audio true"});
				   break;
			   }
			   case Then::SELECT:
				   scene.feed(diff::Step::turn(EncoderRole::Select, 1), ++at);
				   (void)scene.frame(++at);
				   expect(midi->getChannel()).not_().to_equal(channel);
				   expect(passed()).to_equal(untouched);
				   // The held MIDI track's names with its new channel, the second: the screen walk 8's frames 194-196
				   // leave out, where SELECT steps the held MIDI track's channel.
				   expect(screen_text()).to_equal(std::string{"MIDI / 2 / "});
				   break;
			   case Then::TYPE:
				   scene.feed(diff::Step::press(ButtonId::Cv, true), ++at);
				   scene.feed(diff::Step::press(ButtonId::Cv, false), ++at);
				   (void)scene.frame(++at);
				   expect(std::format("{} at 4", static_cast<int>(currentSong->getOutputFromIndex(4)->type)))
				       .to_equal(std::format("{} at 4", static_cast<int>(OutputType::CV)));
				   break;
			   }
			   // The audio track the MIDI track passed: still audio, still at the place below it.
			   expect(std::format("{} {}", static_cast<int>(audio->type), currentSong->getOutputIndex(audio)))
			       .to_equal(std::format("{} 3", static_cast<int>(OutputType::AUDIO)));
			   scene.feed(diff::Step::pad(kAudition, 2, false), ++at);
			   (void)scene.frame(++at);
			   expect(arranger.held_track().has_value()).to_equal(false);
			   if (then != Then::TYPE) {
				   expect(midi->isAnyAuditioningHappening()).to_equal(false);
			   }
			   expect(passed()).to_equal(untouched);
		   }
	   });

	it("keeps a converted track's place and row, so a vertical turn after the conversion moves the audio track under "
	   "the finger",
	   _ {
		   ar::Rig rig;
		   ar::ShimSide scene{rig};
		   scene.song = ar::SongKind::ARRANGED;
		   scene.enter();
		   uint32_t at = diff::kFirstFrameMs;
		   (void)scene.frame(at);
		   const auto& arranger = deluge::ui::scenes::arranger::arranger_scene();
		   // The CV track, with its empty session clip, held on row 3 and converted.
		   scene.feed(diff::Step::pad(kAudition, 3, true), ++at);
		   (void)scene.frame(++at);
		   scene.feed(diff::Step::press(ButtonId::SelectEnc, true), ++at);
		   scene.feed(diff::Step::press(ButtonId::SelectEnc, false), ++at);
		   (void)scene.frame(++at);
		   Output* const audio = currentSong->getOutputFromIndex(3);
		   const auto where = [&] {
			   const int32_t place = currentSong->getOutputIndex(audio);
			   const auto& held = arranger.held_track();
			   const bool on_it = held && held->track == deluge::project::TrackId{*audio->id()};
			   return std::format("{} at {} on row {}, held {} row {}", static_cast<int>(audio->type), place,
			                      place - currentSong->persistentView.arrangementYScroll, on_it,
			                      held ? int{held->y} : -1);
		   };
		   const int kAudio = static_cast<int>(OutputType::AUDIO);
		   expect(where()).to_equal(std::format("{} at 3 on row 3, held true row 3", kAudio));
		   // One detent: the audio track moves a place, the rows scroll one, and it stays on the held row.
		   scene.feed(diff::Step::turn(EncoderRole::Vertical, 1), ++at);
		   (void)scene.frame(++at);
		   expect(where()).to_equal(std::format("{} at 4 on row 3, held true row 3", kAudio));
		   scene.feed(diff::Step::pad(kAudition, 3, false), ++at);
		   (void)scene.frame(++at);
		   expect(arranger.held_track().has_value()).to_equal(false);
	   });

	it("ends a track held under the performance view when another root opens from outside the view", _ {
		ar::Rig rig;
		ar::ShimSide scene{rig};
		scene.song = ar::SongKind::ARRANGED;
		scene.enter();
		uint32_t at = diff::kFirstFrameMs;
		(void)scene.frame(at);
		const auto auditioning = [] {
			const auto* const kit = static_cast<const Kit*>(currentSong->getOutputFromIndex(1));
			bool any = false;
			for (int32_t i = 0; const Drum* drum = kit->drum_at(i); ++i) {
				any = any || drum->auditioned;
			}
			return std::format("{}", any);
		};
		const auto& arranger = deluge::ui::scenes::arranger::arranger_scene();
		scene.feed(diff::Step::press(ButtonId::Keyboard, true), ++at);
		scene.feed(diff::Step::press(ButtonId::Keyboard, false), ++at);
		(void)scene.frame(at += 300);
		expect(static_cast<int>(deluge::gui::ui::shellRuntime().rootHost()->getUIType())).to_equal(static_cast<int>(UIType::PERFORMANCE));
		scene.feed(diff::Step::pad(kAudition, 1, true), ++at);
		(void)scene.frame(++at);
		expect("held: " + auditioning()).to_equal(std::string{"held: true"});
		// Not the view's LEAVE (a song load, say): nothing carries the hold, so the view's exit ends it.
		change_root(deluge::ui::scenes::root_kind::kSession);
		ar::ShimSide::drain();
		expect("left: " + auditioning()).to_equal(std::string{"left: false"});
		expect(arranger.held_track().has_value()).to_equal(false);
	});

	it("lands a track made from an empty row's audition pad with no hold once its pad was let go under the song's "
	   "menu, the track landing under the menu or after it closed", _ {
		for (const bool lands_under_menu : {true, false}) {
			ar::Rig rig;
			ar::ShimSide side{rig};
			side.song = ar::SongKind::ARRANGED;
			side.enter();
			uint32_t at = diff::kFirstFrameMs;
			(void)side.frame(at);
			const auto& arranger = deluge::ui::scenes::arranger::arranger_scene();
			const int32_t tracks = currentSong->getNumOutputs();
			const auto row = static_cast<uint8_t>(tracks - currentSong->persistentView.arrangementYScroll);
			side.feed(diff::Step::pad(kAudition, row, true), ++at);
			// SELECT while the track acquires its preset: nothing is held yet, so the song's menu opens.
			side.feed(diff::Step::press(ButtonId::SelectEnc, true), ++at);
			side.feed(diff::Step::press(ButtonId::SelectEnc, false), ++at);
			(void)side.frame(++at);
			expect(deluge::gui::ui::shellRuntime().currentHost()).not_().to_equal(static_cast<UI*>(deluge::gui::ui::shellRuntime().rootHost()));
			side.feed(diff::Step::pad(kAudition, row, false), ++at);
			if (!lands_under_menu) {
				side.feed(diff::Step::press(ButtonId::Back, true), ++at);
				side.feed(diff::Step::press(ButtonId::Back, false), ++at);
				(void)side.frame(++at);
			}
			ar::settle_loads();
			(void)side.frame(++at);
			if (lands_under_menu) {
				side.feed(diff::Step::press(ButtonId::Back, true), ++at);
				side.feed(diff::Step::press(ButtonId::Back, false), ++at);
				(void)side.frame(++at);
			}
			expect(deluge::gui::ui::shellRuntime().currentHost()).to_equal(static_cast<UI*>(deluge::gui::ui::shellRuntime().rootHost()));
			expect(currentSong->getNumOutputs()).to_equal(tracks + 1);
			expect(std::format("held {} idle {}", arranger.held_track().has_value(), deluge::ports::view::none_held()))
			    .to_equal(std::string{"held false idle true"});
		}
	});

	it("begins no hold on a track that lands after a new track's landing was read with the rows, its pad still down", _ {
		ar::Rig rig;
		ar::ShimSide side{rig};
		side.song = ar::SongKind::ARRANGED;
		side.enter();
		uint32_t at = diff::kFirstFrameMs;
		(void)side.frame(at);
		const auto& arranger = deluge::ui::scenes::arranger::arranger_scene();
		const int32_t tracks = currentSong->getNumOutputs();
		const auto row = static_cast<uint8_t>(tracks - currentSong->persistentView.arrangementYScroll);
		side.feed(diff::Step::pad(kAudition, row, true), ++at);
		// The track lands and the rows are read again from outside the scene (an undo's, a linear take's) before the
		// scene hears of the change: the landing is over, unheld.
		ar::settle_loads();
		arrangerRefreshRows(false);
		(void)side.frame(++at);
		expect(currentSong->getNumOutputs()).to_equal(tracks + 1);
		const bool held_after_refresh = arranger.held_track().has_value();
		// Another track, made by no pad, lands while that pad is still down.
		(void)deluge::ports::track_edits().create_track(currentSong->getNumOutputs());
		ar::settle_loads();
		(void)side.frame(++at);
		expect(currentSong->getNumOutputs()).to_equal(tracks + 2);
		expect(std::format("held {} then {}", held_after_refresh, arranger.held_track().has_value()))
		    .to_equal(std::string{"held false then false"});
		side.feed(diff::Step::pad(kAudition, row, false), ++at);
		(void)side.frame(++at);
	});

	it("lands a track made from an empty row's audition pad under the automation view's arranger context: held, its "
	   "names shown, while its pad is down, and not held once let go before it landed", _ {
		ar::Rig rig;
		ar::ShimSide side{rig};
		side.song = ar::SongKind::ARRANGED;
		side.settle = true;
		side.enter();
		uint32_t at = diff::kFirstFrameMs;
		(void)side.frame(at);
		const auto& arranger = deluge::ui::scenes::arranger::arranger_scene();
		for (const bool let_go_first : {false, true}) {
			side.feed(diff::Step::press(ButtonId::Clip, true), ++at);
			side.feed(diff::Step::press(ButtonId::Clip, false), ++at);
			expect(static_cast<int>(deluge::gui::ui::shellRuntime().rootHost()->getUIType())).to_equal(static_cast<int>(UIType::AUTOMATION));
			expect(automation_on_arranger_view()).to_be_true("the arranger context");
			const int32_t tracks = currentSong->getNumOutputs();
			const auto screen = [] {
				deluge::ui::scenes::spec::tick_shell();
				const std::span<const uint8_t> bytes = deluge::ui::scenes::spec::shell_oled();
				return std::vector<uint8_t>(bytes.begin(), bytes.end());
			};
			const std::vector<uint8_t> before = screen();
			// The row past the last track: a new track at the song's end.
			const auto row = static_cast<uint8_t>(tracks - currentSong->persistentView.arrangementYScroll);
			board_pad(kAudition, row, 64); // the automation view hands it to the arranger
			if (let_go_first) {
				board_pad(kAudition, row, 0);
			}
			expect(arranger.held_track().has_value()).to_be_false("nothing held before it lands");
			ar::settle_loads();
			expect(currentSong->getNumOutputs()).to_equal(tracks + 1);
			const std::string held = arranger.held_track() ? std::format("held t{}", std::to_underlying(arranger.held_track()->track))
			                                               : std::string{"not held"};
			expect(held).to_equal(let_go_first ? std::string{"not held"}
			                                   : std::format("held t{}", std::to_underlying(ar::track(tracks))));
			expect(deluge::ports::view::held(deluge::ui::shell::Gesture::ArrangementRowHeld)).to_equal(!let_go_first);
			(void)side.frame(++at); // the held track's names, drawn at the shell's tick
			expect(screen() != before).to_equal(!let_go_first);
			if (!let_go_first) {
				board_pad(kAudition, row, 0);
				expect(arranger.held_track().has_value()).to_be_false("let go");
				expect(deluge::ports::view::none_held()).to_be_true();
				// The automation view draws its own screen again on the shell's next frame.
				(void)side.frame(++at);
				expect(screen()).to_equal(before);
			}
			side.feed(diff::Step::press(ButtonId::Session, true), ++at);
			side.feed(diff::Step::press(ButtonId::Session, false), ++at);
			ar::ShimSide::back_to_arranger();
		}
	});

	// A press the arranger took on an empty row ended under the arranger: the automation view's next open does not take
	// that row's release as its own, so the audition the row's track now gets from the view is let go with it.
	it("drops a row press the arranger took under the automation view and ended elsewhere, as the view opens", _ {
		ar::Rig rig;
		ar::ShimSide side{rig};
		side.song = ar::SongKind::ARRANGED;
		side.settle = true;
		side.enter();
		uint32_t at = diff::kFirstFrameMs;
		(void)side.frame(at);
		const auto tap = [&](ButtonId b) {
			side.feed(diff::Step::press(b, true), ++at);
			side.feed(diff::Step::press(b, false), ++at);
		};
		tap(ButtonId::Clip);
		expect(automation_on_arranger_view()).to_be_true("the arranger context");
		const auto row = static_cast<uint8_t>(currentSong->getNumOutputs() - currentSong->persistentView.arrangementYScroll);
		board_pad(kAudition, row, 64); // the automation view hands it to the arranger
		ar::settle_loads();
		expect(deluge::ports::view::held(deluge::ui::shell::Gesture::ArrangementRowHeld)).to_be_true("the arranger holds the track it made");
		// The hold ends as the view is left with the pad down: the release lands under the arranger.
		deluge::ui::scenes::spec::stage({});
		tap(ButtonId::Session);
		ar::ShimSide::back_to_arranger();
		board_pad(kAudition, row, 0);
		tap(ButtonId::Clip);
		expect(automation_on_arranger_view()).to_be_true("the view again");
		// The row is a track's now: its press is the view's own audition, and its release must reach the view, which
		// then lets the view be left.
		board_pad(kAudition, row, 64);
		board_pad(kAudition, row, 0);
		tap(ButtonId::Session);
		expect(static_cast<int>(deluge::gui::ui::shellRuntime().rootHost()->getUIType())).not_().to_equal(static_cast<int>(UIType::AUTOMATION));
	});

	it("learns a track's input from a note while LEARN and its audition pad are held, the note reaching the learn "
	   "through the root view", _ {
		ar::Rig rig;
		ar::ShimSide side{rig};
		side.song = ar::SongKind::ARRANGED;
		side.enter();
		uint32_t at = diff::kFirstFrameMs;
		(void)side.frame(at);
		const auto learned = [] { return deluge::ports::arrangement_rows().tracks()[0].input_learned; };
		expect(learned()).to_be_false("nothing learned yet");
		side.feed(diff::Step::press(ButtonId::Learn, true), ++at);
		side.feed(diff::Step::pad(kAudition, 0, true), ++at);
		(void)side.frame(at += 100);
		expect(deluge::gui::ui::offerMidiLearn(deluge::test::group_of(deluge::ui::test::learn_cable()), deluge::midi::Kind::NoteOn, 1, 60, 100)).to_be_true("the learn took it");
		expect(learned()).to_be_true("the synth's input learned");
		side.feed(diff::Step::pad(kAudition, 0, false), ++at);
		side.feed(diff::Step::press(ButtonId::Learn, false), ++at);
		(void)side.frame(at += 100);
	});

	it("draws the render a UI's closing brings after a track changed under that UI", _ {
		ar::Rig rig;
		ar::ShimSide scene{rig};
		scene.song = ar::SongKind::ARRANGED;
		scene.enter();
		(void)scene.frame(diff::kFirstFrameMs);
		auto& arranger = deluge::ui::scenes::arranger::arranger_scene();
		(void)arranger.take_song_screen_rendered();
		// A track changed while a UI is open over the view (the MIDI track converted to audio): the scene redraws for
		// it, asking for a render of its own, which the UI over it takes.
		expect(deluge::ports::track_edits().convert_track_to_audio(ar::track(2)).has_value()).to_be_true();
		arranger.on_model_changed({});
		// The UI closes: the view's input is back, and the render its closing brings is the root's own.
		arranger.on_resume();
		(void)arranger.whole_screen_rendered(0);
		expect(arranger.take_song_screen_rendered()).to_be_true();
	});

});
// clang-format on

DELUGE_SPEC(arranger_differential_spec, arranger_differential)
