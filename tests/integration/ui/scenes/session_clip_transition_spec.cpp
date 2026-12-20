/// @file
/// @brief The session's transitions into a clip's view and back, frame by frame: the rows layout's expand and collapse
///        and the grid's explode and implode, into an instrument clip's view or the keyboard on the synth, kit and MIDI
///        songs, and into the audio clip's waveform (and straight there and back, its sample gone), as the pads show
///        them every 5 ms from the press until the view has landed.
///
/// Each record ends with where the transition landed: the root it left the UI on, the UI mode, and whether the shell is
/// still playing it.

#include "board_layout.hpp"
#include "definitions_cxx.hpp"
#include "gui/ui/shell_runtime.h"
#include "ui/scenes/services/clip_transition.h"

#include "gui/ui/root_ui.h"
#include "gui/ui/ui.h"
#include "gui/views/audio_clip_root.h"
#include "gui/views/instrument_clip_root.h"
#include "gui/views/keyboard_root.h"
#include "gui/views/session_root.h"
#include "model/clip/audio_clip.h"
#include "model/song/song.h"
#include "processing/engines/audio_engine.h"

#include "support/differential/differential.h"
#include "support/note_edit_rig.h"
#include "ui/shell/profile.h"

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
///        The audio clip is the instrument clip's neighbour: the row above it, the track right of it.
std::vector<diff::Step> case_steps(S start, bool audio) {
	std::vector<diff::Step> s;
	const auto pad = [&](uint8_t x, uint8_t y) {
		s.push_back(diff::Step::pad(x, y, true));
		s.push_back(diff::Step::pad(x, y, false));
	};
	if (start == S::SESSION_GRID) {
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

/// @brief The steps that start the open and the back: the pad's release, and SESSION's release from the clip view or
///        its press from the keyboard.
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
	else if (RootUI* const root = getRootUI(); root != nullptr) {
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

	/// @return The frames the pads show from the trigger on, each with the ms it first showed at.
	std::string watch(const std::vector<diff::Step>& steps, size_t trigger) {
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
			const std::string now = pads_text();
			if (now != last) {
				out += std::format("@{} ms\n{}", ms, now);
				last = now;
			}
		}
		const UI* const root = getRootUI();
		const char* const root_name = root == &sessionView          ? "session"
		                              : root == &keyboardScreen     ? "keyboard"
		                              : root == &instrumentClipView ? "instrument clip"
		                              : root == &audioClipView      ? "audio clip"
		                                                            : "other";
		out += std::format("landed on {}, mode {}, {}\n", root_name, currentUIMode,
		                   deluge::ui::scenes::services::clip_transition().running() ? "still playing" : "done");
		return out;
	}
};

const char* song_name(K k) {
	return k == K::KIT ? "kit" : k == K::MIDI ? "midi" : "synth";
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
describe session_clip_transition("the session's transitions into a clip's view and back", $ {
	it("plays each transition's frames on the shell and lands on its view", _ {
		Walk w;
		for (const K k : {K::SYNTH, K::KIT, K::MIDI}) {
			for (const O o : {O::INSTRUMENT_CLIP, O::KEYBOARD}) {
				for (const S start : {S::SESSION_ROWS, S::SESSION_GRID}) {
					const std::string name = std::format("{}_{}_{}", start == S::SESSION_GRID ? "grid" : "rows",
					                                     song_name(k), o == O::KEYBOARD ? "keyboard" : "clip");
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
		w.rig.prepare = nullptr;
	});
});
// clang-format on

DELUGE_SPEC(session_clip_transition_spec, session_clip_transition)
