/// @file
/// @brief The roots' side of the shell's clip transitions: the clip's view, its sources, and the transition held and
///        delivered around the shell's tick.

#include "gui/views/clip_view_transitions.h"
#include "board_layout.hpp"
#include "definitions_cxx.hpp"
#include "gui/ui/root_ui.h"
#include "gui/ui/shell_guest_follow.h"
#include "gui/ui/shell_runtime.h"
#include "gui/ui/ui.h"
#include "gui/views/automation_root.h"
#include "gui/views/clip_transition_running.h"
#include "gui/views/instrument_clip_root.h"
#include "gui/views/keyboard_root.h"
#include "model/clip/clip.h"
#include "model/clip/instrument_clip.h"
#include "model/song/song.h"
#include "ports/host_ports.h"
#include "ports/song_clip_timeline.h"
#include "ports/view.h"
#include "project/clip_address.h"
#include "ui/scenes/automation/automation_scene.h"
#include "ui/scenes/bind/ports/root_views.h"
#include "ui/scenes/instrument_clip/instrument_clip_scene.h"
#include "ui/scenes/keyboard/keyboard_scene.h"
#include "ui/scenes/root_kinds.h"
#include "ui/scenes/services/clip_transition.h"
#include "ui/scenes/timeline/timeline.h"

import std.compat;
import deluge.ui.gfx.color;
import deluge.ui.gfx.grid.pad_grid;

namespace deluge::gui {

namespace {

namespace services = deluge::ui::scenes::services;
using deluge::ui::gfx::Color;
using deluge::ui::gfx::grid::MarginedImage;

/// @brief The instrument clip view's image of @p clip for a transition, the parts @p parts asks for.
[[nodiscard]] MarginedImage instrument_clip_image(project::ClipAddress clip, services::SourceParts parts) {
	return services::instrument_clip_source(
	    deluge::ui::scenes::instrument_clip::instrument_clip_scene().transition_image_on(
	        deluge::ports::host_ports(), currentSong->project, clip, parts.sidebar, parts.off_screen),
	    parts);
}

/// @brief @p from's rows just off the screen (margined rows 0 and 9) into @p into.
void take_off_screen_rows(MarginedImage& into, const MarginedImage& from) {
	into.pads.front() = from.pads.front();
	into.occupancy.front() = from.occupancy.front();
	into.pads.back() = from.pads.back();
	into.occupancy.back() = from.occupancy.back();
}

/// @brief @p from's sidebar columns of the screen's rows into @p into.
void take_sidebar(MarginedImage& into, const MarginedImage& from) {
	for (size_t row = 1; row <= kDisplayHeight; ++row) {
		for (size_t x = kDisplayWidth; x < kDisplayWidth + kSideBarWidth; ++x) {
			into.pads[row][x] = from.pads[row][x];
			into.occupancy[row][x] = from.occupancy[row][x];
		}
	}
}

/// @brief The automation view's source: its pads as it would draw them opened on @p clip (or as it draws them, when it
///        is the root), with no undefined-area grey, as legacy's transitions drew it; an instrument clip's sidebar
///        (@p sidebar) and rows just off the screen (@p off_screen) from the instrument clip view, as the automation
///        view shares them. An audio clip's sidebar is dark, as its view's is with SESSION not held, and it has no rows
///        off the screen.
[[nodiscard]] MarginedImage automation_image(project::ClipAddress clip, bool sidebar, bool off_screen) {
	const deluge::ui::gfx::grid::PadGrid pads = deluge::ui::scenes::automation::automation_scene().transition_pads(
	    {.opening = !deluge::ports::view::root_is(deluge::ui::scenes::root_kind::kAutomation),
		 .clip = clip,
		 .draw_undefined = false});
	MarginedImage m;
	for (size_t y = 0; y < kDisplayHeight; ++y) {
		for (size_t x = 0; x < kDisplayWidth; ++x) {
			const Color c = pads.at(static_cast<uint8_t>(x), static_cast<uint8_t>(y));
			m.pads[y + 1][x] = c;
			m.occupancy[y + 1][x] = c != Color{} ? 64 : 0;
		}
	}
	if (getCurrentClip()->type == ClipType::INSTRUMENT && (sidebar || off_screen)) {
		const MarginedImage parts =
		    instrument_clip_image(clip, {.pads = false, .sidebar = sidebar, .off_screen = off_screen});
		if (sidebar) {
			take_sidebar(m, parts);
		}
		if (off_screen) {
			take_off_screen_rows(m, parts);
		}
	}
	return m;
}

/// @brief The playing transition's arrival, and the UI mode it holds: whoever clears that mode ends the transition, as
///        it ended legacy's.
struct Playing {
	ClipArrival arrival{};
	bool fades = false;
	ClipTransitionHold held_mode = ClipTransitionHold::None;
};
Playing g_playing;

/// The transition's hold on the UI: what it plays (or its fade), until it lands or another gesture ends it
/// (`end_clip_transition_hold`). It holds only while the transition runs (`current_hold`): one the shell abandons
/// leaves nothing held.
ClipTransitionHold g_hold = ClipTransitionHold::None;

/// @return What the transition holds now: `g_hold` while the shell plays it or its fade, none otherwise.
[[nodiscard]] ClipTransitionHold current_hold() {
	return services::clip_transition().running() ? g_hold : ClipTransitionHold::None;
}

[[nodiscard]] bool transition_held() {
	return g_hold != ClipTransitionHold::None && g_hold == g_playing.held_mode;
}

/// @brief The moving part has ended: the mode first, as legacy set it before the root changed (the fade's, or none
///        where the transition ends here), then the view it goes to becomes the root, zoomed in to fit the clip if it
///        is a clip's view. An arranger that has started following has no fade: its mode goes, which drops it.
void transition_arrived() {
	const Playing playing = std::exchange(g_playing, {.held_mode = g_playing.held_mode});
	g_hold = playing.fades ? ClipTransitionHold::Fade : ClipTransitionHold::None;
	if (playing.fades) {
		g_playing.held_mode = ClipTransitionHold::Fade;
	}
	(void)change_root(playing.arrival.root);
	if (playing.arrival.zooms && deluge::ports::clip_arrival_zoom(true)) {
		uiNeedsRendering(getRootUI(), 0, 0xFFFFFFFF);
	}
	if (playing.fades && playing.arrival.no_fade_if_following && shared_arrangement_follow().following()) {
		g_hold = ClipTransitionHold::None;
	}
}

/// @brief The transition and its fade have ended: input is taken again.
void transition_landed() {
	g_hold = ClipTransitionHold::None;
}

} // namespace

ClipView clip_view(project::ClipAddress clip) {
	const ::Clip* const found = currentSong != nullptr ? currentSong->clipForId(clip.clip_id) : nullptr;
	if (found == nullptr) {
		return ClipView::INSTRUMENT_CLIP;
	}
	if (found->type == ClipType::INSTRUMENT && static_cast<const ::InstrumentClip*>(found)->onKeyboardScreen) {
		return ClipView::KEYBOARD;
	}
	if (found->onAutomationClipView) {
		return ClipView::AUTOMATION;
	}
	return found->type == ClipType::AUDIO ? ClipView::AUDIO_CLIP : ClipView::INSTRUMENT_CLIP;
}

deluge::ports::view::RootKind clip_view_root(ClipView view) {
	namespace kinds = deluge::ui::scenes::root_kind;
	switch (view) {
	case ClipView::KEYBOARD:
		return kinds::kKeyboard;
	case ClipView::AUTOMATION:
		return kinds::kAutomation;
	case ClipView::AUDIO_CLIP:
		return kinds::kAudioClip;
	case ClipView::INSTRUMENT_CLIP:
		break;
	}
	return kinds::kInstrumentClip;
}

MarginedImage shown_pads(uint8_t first_row, bool keyboard) {
	Color pads[kDisplayHeight][kDisplayWidth + kSideBarWidth]{};
	deluge::gui::ui::shellRuntime().copyGrid(0xFFFFFFFFu, pads, 0, kDisplayWidth + kSideBarWidth);
	MarginedImage m;
	for (int32_t y = 0; y < kDisplayHeight; ++y) {
		for (int32_t x = 0; x < kDisplayWidth + kSideBarWidth; ++x) {
			m.pads[first_row + y][x] = pads[y][x];
			m.occupancy[first_row + y][x] = (keyboard && x < kDisplayWidth) || pads[y][x] != Color{} ? 64 : 0;
		}
	}
	return m;
}

MarginedImage transition_source(ClipView view, project::ClipAddress clip, SourceUse use) {
	const bool keyboard = view == ClipView::KEYBOARD;
	if (view == ClipView::AUTOMATION) {
		// The off-screen rows of a going back come from the view only while it is the UI the user sees.
		const bool seen = getCurrentClip()->type == ClipType::INSTRUMENT
		                  && deluge::ports::view::current_is(deluge::ui::scenes::root_kind::kAutomation);
		switch (use) {
		case SourceUse::EXPLODE:
			automation_context_from(deluge::ui::scenes::bind::AutomationEntry::From::CLIP);
			return automation_image(clip, false, true);
		case SourceUse::EXPAND:
			automation_context_from(deluge::ui::scenes::bind::AutomationEntry::From::CLIP);
			return automation_image(clip, true, true);
		case SourceUse::COLLAPSE:
			return automation_image(clip, true, true);
		case SourceUse::IMPLODE:
			break;
		}
		MarginedImage m = shown_pads(1, false);
		if (seen) {
			take_off_screen_rows(m, instrument_clip_image(clip, {.pads = false, .sidebar = false, .off_screen = true}));
		}
		return m;
	}
	// The off-screen rows of a going back come from the view only while it is the UI the user sees.
	const bool seen = deluge::ports::view::current_is(deluge::ui::scenes::root_kind::kInstrumentClip);
	switch (use) {
	case SourceUse::EXPLODE:
		return keyboard ? services::keyboard_source(deluge::ui::scenes::keyboard::keyboard_scene().transition_pads(),
		                                            false, 1)
		                : instrument_clip_image(clip, {.pads = true, .sidebar = false, .off_screen = true});
	case SourceUse::EXPAND:
		// The keyboard expands only its visible rows, from margined row 0.
		return keyboard ? services::keyboard_source(deluge::ui::scenes::keyboard::keyboard_scene().transition_pads(),
		                                            true, 0)
		                : instrument_clip_image(clip, {.pads = true, .sidebar = true, .off_screen = true});
	case SourceUse::COLLAPSE:
		// The keyboard collapses the frame it shows, from margined row 0: drawing it again could change a sidebar
		// colour.
		return keyboard ? shown_pads(0, true)
		                : instrument_clip_image(clip, {.pads = true, .sidebar = true, .off_screen = seen});
	case SourceUse::IMPLODE:
		break;
	}
	// An implode moves the frame shown, with the clip view's rows just off the screen while it is seen.
	MarginedImage m = shown_pads(1, keyboard);
	if (!keyboard && seen) {
		take_off_screen_rows(m, instrument_clip_image(clip, {.pads = false, .sidebar = false, .off_screen = true}));
	}
	return m;
}

ClipTimeWindow clip_time_window() {
	// The clip views' columns are the clip navigation's: its scroll and zoom, triplets included.
	const deluge::ui::scenes::timeline::TimelineState timeline = deluge::ports::song_clip_timeline();
	return {.start = timeline.pos_from_square(0), .end = timeline.pos_from_square(kDisplayWidth)};
}

bool clip_arrival_would_zoom() {
	deluge::ui::scenes::timeline::TimelineState timeline = deluge::ports::song_clip_timeline();
	return timeline.zoom_to_max(getCurrentClip()->getMaxZoom(), true);
}

void play_clip_transition(const services::ClipTransitionSpec& spec, ClipTransitionHold mode, ClipArrival arrival) {
	g_hold = mode;
	g_playing = {.arrival = arrival, .fades = spec.then_fade_ms != 0, .held_mode = mode};
	deluge::gui::ui::ShellRuntime& runtime = deluge::gui::ui::shellRuntime();
	services::clip_transition().start(
	    runtime.shell(), spec, runtime.nowMs(),
	    {.arrived = &transition_arrived, .landed = &transition_landed, .held = &transition_held});
	deluge::gui::ui::ShellRuntime::armTickSoon();
}

bool clip_transition_holds() {
	return current_hold() != ClipTransitionHold::None;
}

bool clip_transition_moving() {
	const ClipTransitionHold hold = current_hold();
	return hold != ClipTransitionHold::None && hold != ClipTransitionHold::Fade;
}

bool clip_transition_fading() {
	return current_hold() == ClipTransitionHold::Fade;
}

ClipTransitionHold clip_transition_hold() {
	return current_hold();
}

void end_clip_transition_hold() {
	g_hold = ClipTransitionHold::None;
}

bool clip_transition_running() {
	return services::clip_transition().running();
}

void forget_clip_transitions() {
	deluge::ui::scenes::services::clip_transition().forget(ui::shellRuntime().shell());
	g_playing = {};
	g_hold = ClipTransitionHold::None;
}

void clip_transition_before_tick(uint32_t now_ms) {
	services::clip_transition().before_tick(deluge::gui::ui::shellRuntime().shell(), now_ms);
}

void clip_transition_after_tick() {
	services::clip_transition().deliver();
}

} // namespace deluge::gui
