/// @file
/// @brief The transitions into a clip's view and back, frame by frame, as the pads show them every 5 ms from the press
///        until the view has landed: the session rows layout's expand and collapse and the grid's explode and implode,
///        into an instrument clip's view, the keyboard or the automation view on the synth, kit and MIDI songs, and
///        into the audio clip's waveform (and straight there and back, its sample gone) or its automation view; and the
///        arranger's explode and implode into each of those views, on the CV song too.
///
/// Each record ends with where the transition landed: the root it left the UI on, the UI mode, and whether the shell is
/// still playing it.

#include "board_layout.hpp"
#include "definitions_cxx.hpp"
#include "gui/ui/shell_guest_follow.h"
#include "gui/ui/shell_runtime.h"
#include "ports/view.h"
#include "support/held_gestures.h"
#include "support/root_view_is.h"
#include "ui/scenes/bind/ports/arrangement_rows.h"
#include "ui/scenes/services/clip_transition.h"

#include "gui/ui/root_ui.h"
#include "gui/ui/ui.h"
#include "gui/views/automation_root.h"
#include "gui/views/instrument_clip_root.h"
#include "gui/views/session_root.h"
#include "model/clip/audio_clip.h"
#include "model/song/song.h"
#include "processing/engines/audio_engine.h"

#include "support/note_edit_rig.h"
#include "support/scene_steps.h"
#include "ui/shell/profile.h"

#include <cstddef>
#include <cstdint>
#include <format>
#include <string>
#include <vector>

#include "cppspec.hpp"
#include "support/spec_main.h"
#include "unit/ui/gfx/support/golden.h"

import deluge.ui.gfx.color;

using deluge::ui::gfx::Color;

namespace diff = deluge::ui::test::differential;
namespace ne = deluge::ui::test::note_edit;
using deluge::ui::shell::ButtonId;

namespace {

using K = ne::SongKind;
using S = ne::Start;
using O = ne::ClipOpensIn;

/// @brief How long a case is watched after its press, and how often.
constexpr uint32_t kWatchMs = 700;
constexpr uint32_t kSampleMs = 5;
constexpr uint32_t kSamplesPerMs = 44;

/// @brief A case's steps: the clip's pad (the grid's section pad first), its animation run out, then SESSION tapped.
///        In the session the audio clip is the instrument clip's neighbour: the row above it, the track right of it;
///        the arranger has the one clip arranged at its start, its track on the bottom row.
std::vector<diff::Step> case_steps(S start, bool audio) {
	std::vector<diff::Step> s;
	const auto pad = [&](uint8_t x, uint8_t y) {
		s.push_back(diff::Step::pad(x, y, true));
		s.push_back(diff::Step::pad(x, y, false));
	};
	if (start == S::ARRANGER || start == S::ARRANGER_AUDIO) {
		pad(4, 0);
	}
	else if (start == S::SESSION_GRID) {
		pad(17, 6);
		pad(audio ? 1 : 0, 7);
	}
	else {
		pad(3, audio ? 7 : 6);
	}
	s.push_back(diff::Step::turn(ne::kIdle, 0).then_wait(kWatchMs + 100));
	s.push_back(diff::Step::press(ButtonId::Session, true));
	s.push_back(diff::Step::press(ButtonId::Session, false));
	return s;
}

/// @brief The steps that start the open and the back: the pad's release, and SESSION's release from the instrument
///        clip view and the audio clip view, its press from the automation view and the keyboard.
struct Triggers {
	size_t open;
	size_t back;
};
Triggers triggers(S start, bool back_on_release) {
	const size_t release = back_on_release ? 1 : 0;
	return start == S::SESSION_GRID ? Triggers{3, 5 + release} : Triggers{1, 3 + release};
}

/// @brief What the pads show: the shell's grid while it plays a transition, else the root's frame as it renders it.
std::string pads_text() {
	Color pads[kDisplayHeight][kDisplayWidth + kSideBarWidth]{};
	if (deluge::ui::scenes::services::clip_transition().running()) {
		deluge::gui::ui::shellRuntime().copyGrid(0xFFFFFFFFu, pads, 0, kDisplayWidth + kSideBarWidth);
	}
	else if (::UI* const root = deluge::gui::ui::shellRuntime().rootHost(); root != nullptr) {
		uint8_t occupancy[kDisplayHeight][kDisplayWidth + kSideBarWidth]{};
		(void)root->renderMainPads(0xFFFFFFFFu, pads, occupancy, true);
		(void)root->renderSidebar(0xFFFFFFFFu, pads, occupancy);
	}
	std::string s;
	for (int32_t y = kDisplayHeight - 1; y >= 0; --y) {
		for (int32_t x = 0; x < kDisplayWidth + kSideBarWidth; ++x) {
			const Color c = pads[y][x];
			s += std::format("{:02x}{:02x}{:02x} ", c.r, c.g, c.b);
		}
		s += '\n';
	}
	return s;
}

/// @brief A case walked from its start: the steps before @p trigger fed with their waits, then the trigger fed and the
///        pads watched as they change.
struct Walk {
	ne::Rig rig{K::SYNTH};
	ne::LiveSide live{rig};

	/// @return The frames the pads show from the trigger on, each with the ms it first showed at; @p during, if given,
	///         runs once the watch reaches @p during_ms.
	std::string watch(const std::vector<diff::Step>& steps, size_t trigger, uint32_t during_ms = 0,
	                  void (*during)() = nullptr) {
		live.enter();
		uint32_t at = diff::kFirstFrameMs;
		(void)live.frame(at);
		for (size_t i = 0; i < trigger; ++i) {
			at += 1;
			live.feed(steps[i], at);
			at += steps[i].wait_ms;
			(void)live.frame(at);
		}
		live.feed(steps[trigger], at + 1);
		const uint32_t base = AudioEngine::audioSampleTimer;
		std::string out;
		std::string last;
		for (uint32_t ms = 0; ms <= kWatchMs; ms += kSampleMs) {
			ne::run_timers_until(base + (ms * kSamplesPerMs));
			if (during != nullptr && ms == during_ms) {
				during();
			}
			const std::string now = pads_text();
			if (now != last) {
				out += std::format("@{} ms\n{}", ms, now);
				last = now;
			}
		}
		const UI* const root = deluge::gui::ui::shellRuntime().rootHost();
		const char* const root_name =
		    deluge::ui::scenes::spec::root_view_is(root, deluge::ui::scenes::root_kind::kSession)    ? "session"
			: deluge::ui::scenes::spec::root_view_is(root, deluge::ui::scenes::root_kind::kKeyboard) ? "keyboard"
			: deluge::ui::scenes::spec::root_view_is(root, deluge::ui::scenes::root_kind::kInstrumentClip)
		        ? "instrument clip"
		    : deluge::ui::scenes::spec::root_view_is(root, deluge::ui::scenes::root_kind::kAudioClip)  ? "audio clip"
		    : deluge::ui::scenes::spec::root_view_is(root, deluge::ui::scenes::root_kind::kAutomation) ? "automation"
		    : deluge::ui::scenes::spec::root_view_is(root, deluge::ui::scenes::root_kind::kArranger)   ? "arranger"
		                                                                                               : "other";
		out += std::format("landed on {}, mode {}, {}\n", root_name, deluge::ports::view::gestures().bits(),
		                   deluge::ui::scenes::services::clip_transition().running() ? "still playing" : "done");
		return out;
	}
};

const char* song_name(K k) {
	return k == K::KIT ? "kit" : k == K::MIDI ? "midi" : k == K::CV ? "cv" : "synth";
}

const char* view_name(O o) {
	return o == O::KEYBOARD ? "keyboard" : o == O::AUTOMATION ? "automation" : "clip";
}

/// @return The last line of @p walked: where the transition landed.
std::string landing(const std::string& walked) {
	const size_t start = walked.rfind('\n', walked.size() - 2);
	return walked.substr(start == std::string::npos ? 0 : start + 1);
}

/// @return How many frames @p walked shows.
size_t frames(const std::string& walked) {
	size_t n = 0;
	for (size_t at = walked.find('@'); at != std::string::npos; at = walked.find('@', at + 1)) {
		++n;
	}
	return n;
}

/// @brief The arrangement's follow on, its cursor at the screen's start: as playback starts following it mid-way.
void start_following() {
	deluge::gui::shared_arrangement_follow().reassess(
	    true, 0, deluge::ui::scenes::bind::ArrangementNavigation{.x_scroll = 0, .x_zoom = 48});
}

/// @brief Opens the audio clip in its automation view.
void audio_in_automation() {
	for (Clip* clip : currentSong->live.clips.session_clips) {
		if (clip->type == ClipType::AUDIO) {
			clip->onAutomationClipView = true;
		}
	}
	for (Clip* clip : currentSong->live.clips.arrangement_only_clips) {
		if (clip->type == ClipType::AUDIO) {
			clip->onAutomationClipView = true;
		}
	}
}

/// @brief Takes the audio clip's sample away: the session goes straight into its view and back.
void without_sample() {
	for (Clip* clip : currentSong->live.clips.session_clips) {
		if (clip->type == ClipType::AUDIO) {
			static_cast<AudioClip*>(clip)->sampleHolder.audioFile = nullptr;
		}
	}
}

} // namespace

// clang-format off
describe clip_view_transition("the transitions into a clip's view and back", $ {
	it("plays each of the session's transitions on the shell and lands on its view", _ {
		Walk w;
		for (const K k : {K::SYNTH, K::KIT, K::MIDI}) {
			for (const O o : {O::INSTRUMENT_CLIP, O::KEYBOARD, O::AUTOMATION}) {
				for (const S start : {S::SESSION_ROWS, S::SESSION_GRID}) {
					const std::string name = std::format("{}_{}_{}", start == S::SESSION_GRID ? "grid" : "rows",
					                                     song_name(k), view_name(o));
					w.rig.kind = k;
					w.rig.start = start;
					w.rig.opens_in = o;
					w.rig.playing = false;
					w.rig.prepare = nullptr;
					const std::vector<diff::Step> steps = case_steps(start, false);
					const Triggers t = triggers(start, o == O::INSTRUMENT_CLIP);
					const std::string open = w.watch(steps, t.open);
					const std::string back = w.watch(steps, t.back);
					expect_golden(self, std::format("ui/scenes/clip_transition/{}_open.state", name), open);
					expect_golden(self, std::format("ui/scenes/clip_transition/{}_back.state", name), back);
				}
			}
		}
		for (const bool sample : {true, false}) {
			for (const S start : {S::SESSION_ROWS, S::SESSION_GRID}) {
				const std::string name = std::format("{}_audio{}", start == S::SESSION_GRID ? "grid" : "rows",
				                                     sample ? "" : "_no_sample");
				w.rig.kind = K::SYNTH;
				w.rig.start = start;
				w.rig.opens_in = O::INSTRUMENT_CLIP;
				w.rig.playing = false;
				w.rig.prepare = sample ? nullptr : &without_sample;
				const std::vector<diff::Step> steps = case_steps(start, true);
				const Triggers t = triggers(start, true);
				const std::string open = w.watch(steps, t.open);
				const std::string back = w.watch(steps, t.back);
				expect_golden(self, std::format("ui/scenes/clip_transition/{}_open.state", name), open);
				expect_golden(self, std::format("ui/scenes/clip_transition/{}_back.state", name), back);
			}
		}
		for (const S start : {S::SESSION_ROWS, S::SESSION_GRID}) {
			const std::string name = std::format("{}_audio_automation", start == S::SESSION_GRID ? "grid" : "rows");
			w.rig.kind = K::SYNTH;
			w.rig.start = start;
			w.rig.opens_in = O::INSTRUMENT_CLIP;
			w.rig.playing = false;
			w.rig.prepare = &audio_in_automation;
			const std::vector<diff::Step> steps = case_steps(start, true);
			const Triggers t = triggers(start, false);
			const std::string open = w.watch(steps, t.open);
			const std::string back = w.watch(steps, t.back);
			expect_golden(self, std::format("ui/scenes/clip_transition/{}_open.state", name), open);
			expect_golden(self, std::format("ui/scenes/clip_transition/{}_back.state", name), back);
		}
		w.rig.prepare = nullptr;
	});

	it("plays each of the arranger's transitions on the shell and lands on its view", _ {
		Walk w;
		for (const K k : {K::SYNTH, K::KIT, K::MIDI, K::CV}) {
			for (const O o : {O::INSTRUMENT_CLIP, O::KEYBOARD, O::AUTOMATION}) {
				const std::string name = std::format("arranger_{}_{}", song_name(k), view_name(o));
				w.rig.kind = k;
				w.rig.start = S::ARRANGER;
				w.rig.opens_in = o;
				w.rig.playing = false;
				w.rig.prepare = nullptr;
				const std::vector<diff::Step> steps = case_steps(S::ARRANGER, false);
				const Triggers t = triggers(S::ARRANGER, o == O::INSTRUMENT_CLIP);
				const std::string open = w.watch(steps, t.open);
				const std::string back = w.watch(steps, t.back);
				expect_golden(self, std::format("ui/scenes/clip_transition/{}_open.state", name), open);
				expect_golden(self, std::format("ui/scenes/clip_transition/{}_back.state", name), back);
			}
		}
		for (const bool automation : {false, true}) {
			const std::string name = automation ? "arranger_audio_automation" : "arranger_audio";
			w.rig.kind = K::SYNTH;
			w.rig.start = S::ARRANGER_AUDIO;
			w.rig.opens_in = O::INSTRUMENT_CLIP;
			w.rig.playing = false;
			w.rig.prepare = automation ? &audio_in_automation : nullptr;
			const std::vector<diff::Step> steps = case_steps(S::ARRANGER_AUDIO, true);
			const Triggers t = triggers(S::ARRANGER_AUDIO, !automation);
			const std::string open = w.watch(steps, t.open);
			const std::string back = w.watch(steps, t.back);
			expect_golden(self, std::format("ui/scenes/clip_transition/{}_open.state", name), open);
			expect_golden(self, std::format("ui/scenes/clip_transition/{}_back.state", name), back);
		}
		w.rig.prepare = nullptr;
	});

	it("drops a transition whose UI mode is cleared before it arrives: the view it went to never arrives", _ {
		Walk w;
		w.rig.kind = K::SYNTH;
		w.rig.start = S::SESSION_ROWS;
		w.rig.opens_in = O::INSTRUMENT_CLIP;
		w.rig.playing = false;
		const std::vector<diff::Step> steps = case_steps(S::SESSION_ROWS, false);
		const std::string walked = w.watch(steps, triggers(S::SESSION_ROWS, true).open, 50,
		                                   [] { deluge::ui::scenes::spec::stage({}); });
		expect(landing(walked)).to_equal(std::string{"landed on session, mode 0, done\n"});
	});

	it("lands the arranger's implode with no fade when the arrangement starts following under it", _ {
		Walk w;
		w.rig.kind = K::SYNTH;
		w.rig.start = S::ARRANGER;
		w.rig.opens_in = O::INSTRUMENT_CLIP;
		w.rig.playing = false;
		const std::vector<diff::Step> steps = case_steps(S::ARRANGER, false);
		const Triggers t = triggers(S::ARRANGER, true);
		(void)w.watch(steps, t.open);
		const std::string faded = w.watch(steps, t.back);
		(void)w.watch(steps, t.open);
		const std::string followed = w.watch(steps, t.back, 50, &start_following);
		deluge::gui::shared_arrangement_follow().stop();
		expect(landing(followed)).to_equal(std::string{"landed on arranger, mode 0, done\n"});
		expect(frames(followed)).to_be_less_than(frames(faded));
	});
});
// clang-format on

DELUGE_SPEC(clip_view_transition_spec, clip_view_transition)
