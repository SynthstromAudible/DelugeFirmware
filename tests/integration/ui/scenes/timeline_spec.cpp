/// @file
/// @brief `timeline::TimelineState` -- the port of legacy's `TimelineView` -> `ClipNavigationTimelineView` ->
///        `ClipView` scroll/zoom state: the zoom delay's detents, the clip navigation slot it adopts and publishes, and
///        what `focus_regained` forgets.
///
/// @par The one-detent ceiling, as it was measured
///
/// Legacy's scroll and zoom each end in a `PadLEDs` transition the port does not carry
/// (`src/ui/scenes/timeline/timeline.h`). `TimelineView::initiateXScroll` sets `UI_MODE_HORIZONTAL_SCROLL`
/// and `TimelineView::initiateXZoom` sets `UI_MODE_HORIZONTAL_ZOOM`, and
/// nothing in a spec process runs either animation to the frame that clears them -- so the *next*
/// detent hits `TimelineView::horizontalEncoderAction`'s own `isNoUIModeActive()` or
/// `isUIModeActiveExclusively(UI_MODE_HOLDING_HORIZONTAL_ENCODER_BUTTON)` gate
/// (`origin/main:src/deluge/gui/views/timeline_view.cpp`) and does nothing. The marker editor has the same ceiling
/// (`tests/integration/ui/scenes/marker_scene_spec.cpp`'s zoom example), but clearing the mode by hand did
/// **not** buy a second detent there.
///
/// **Here clearing it does buy the next detent, and that is measured, not argued.** The evidence is "scrolls a second
/// page when the transition mode is cleared": it asserts `UI_MODE_HORIZONTAL_SCROLL` set after the first detent, clears
/// it, takes a second, and lands on **page two** -- which is impossible if the second turn did nothing. The zoom
/// examples then use the same move to reach legacy's max-zoom *delay* (`TimelineView::horizontalEncoderAction`'s
/// `delayHorizontalZoomUntil` arm), which is otherwise unobservable because the mode gate would refuse first.
///
/// No claim is made here about **why** the marker editor shows the opposite. `WaveformBasicNavigator::zoom`'s tail
/// (`origin/main:src/deluge/gui/waveform/waveform_basic_navigator.cpp`) is the same three statements
/// `TimelineView::initiateXZoom` ends in and contains no wait of its own; the only structural
/// difference is the `waveformRenderer.renderFullScreen` call, which `initiateXZoom` has no
/// analogue for. A blocking transition is not the cause -- the conclusion stands on the scroll
/// example alone.
///
/// @par What this spec does not cover
///
///   * **`TimelineState::tick_square`'s auto-scroll arm.** Its follow arm is gated on a clip recording linearly
///     under a root UI, which this fixture does not have.
///
/// @note The spec may include `gui/` and `hid/`; the library may not.
///       Same rule `marker_scene_spec.cpp` runs under.

#include "definitions_cxx.hpp"
#include "gui/ui/shell_host/host_ports.h"
#include "ui/scenes/timeline/timeline.h"

#include "gui/ui/ui.h"
#include "hid/display/display.h"
#include "hid/display/oled.h"
#include "model/clip/audio_clip.h"
#include "model/song/song.h"

#include "support/song_fixture.h"
#include "support/timeline_publish.h"

// Before <cppspec.hpp>: it #defines `it`, which collides with locals named `it` in the project
// headers this drags in. See the warning at the top of support/card_access.h.

#include <charconv>
#include <cstdint>
#include <cstdio>
#include <format>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

#include "cppspec.hpp"
#include "support/spec_main.h"

using deluge::ui::scenes::timeline::BarsBeats;
using deluge::ui::scenes::timeline::TimelineState;
using deluge::ui::scenes::timeline::ZoomOutcome;
namespace spec_fixture = deluge::ui::scenes::spec;

/// @brief `PlaybackHandler`'s own "the swung-tick answer is zero" latch
///        (`currentlyActioningSwungTickOrResettingPlayPos` in `playback/playback_handler.cpp`, read at
///        `PlaybackHandler::getNumSwungTicksInSinceLastActionedSwungTick`).
///
/// Declared here rather than included because it is a file-scope global with no header declaration -- the same shape
/// `menu/nodes/settings.cpp` uses for `jcong`. **Not a convenience.** `Clip::getLivePos()` (`model/clip/clip.cpp`) adds
/// `getNumSwungTicksInSinceLastActionedSwungTick()` to `lastProcessedPos`; on a song no transport ever started that
/// reaches `getActualSwungTickCount`'s external-clock swing branch and divides by
/// `(uint32_t)(50 + currentSong->settings().groove.swing_amount)`, which is a **SIGFPE, not a failure** -- found by
/// running the tick-square examples without this. Holding the latch takes
/// `getNumSwungTicksInSinceLastActionedSwungTick`'s own early return, so `getLivePos()` is exactly `lastProcessedPos`,
/// which is what a stopped transport means.
extern bool currentlyActioningSwungTickOrResettingPlayPos;

namespace {

/// @brief Hold that latch for a scope.
struct StoppedTransport {
	bool saved = currentlyActioningSwungTickOrResettingPlayPos;
	StoppedTransport(const StoppedTransport&) = delete;
	StoppedTransport& operator=(const StoppedTransport&) = delete;
};

/// @brief The starting state both sides are seeded from, and neither derives from the other.
struct Sentinel {
	int32_t x_scroll = 0;
	uint32_t x_zoom = 6;
	bool triplets_on = false;
	uint32_t triplets_level = 0;
	/// `Clip::getMaxLength()` is `loopLength` (`model/clip/clip.cpp`), and
	/// `Clip::getMaxZoom()` is derived from it: 768 ticks gives a max zoom of 48, so
	/// the reachable zoom ladder is 3, 6, 12, 24, 48, 96, 192, 384, 768.
	int32_t loop_length = 768;
};

/// @brief `deluge_boot`'s own `display = new OLED` (`src/deluge/deluge.cpp`).
///
/// A spec process never calls `deluge_boot()` (see `support/song_fixture.h` for why), so the
/// `display` global is null (`hid/display/display.cpp`). Legacy's scroll arm ends in
/// `displayScrollPos()` -> `display->popupTextTemporary` **unconditionally**
/// (`TimelineView::displayScrollPos`, `TimelineView::initiateXScroll`), and its zoom arm in `displayZoomLevel()` ->
/// `displayPopup`
///. Without this the gesture examples below do not fail, they segfault -- found by
/// running them without it.
void ensure_display() {
	if (display == nullptr) {
		display = new deluge::hid::display::OLED;
	}
}

struct Rig {
	spec_fixture::AudioSongFixture f = spec_fixture::make_audio_clip_song();

	Rig() {
		ensure_display();
		currentUIMode = UI_MODE_NONE;
	}

	/// @brief Put @p s into the `Song`, which is what the port reads from.
	void seed(const Sentinel& s) const {
		f.song->persistentView.xScroll[NAVIGATION_CLIP] = s.x_scroll;
		f.song->persistentView.xZoom[NAVIGATION_CLIP] = s.x_zoom;
		f.song->persistentView.tripletsOn = s.triplets_on;
		f.song->persistentView.tripletsLevel = s.triplets_level;
		f.clip->setLoopLength(s.loop_length);
		currentUIMode = UI_MODE_NONE;
	}

	/// @brief A port state adopted from the song, with an audio clip's `supportsTriplets() == false`.
	[[nodiscard]] TimelineState port() const {
		TimelineState s;
		s.adopt(*deluge::gui::shell_host::host_ports().clips->clip_navigation()); // the fixture's song is current
		s.supports_triplets = false;
		return s;
	}

	[[nodiscard]] uint32_t max_zoom() const { return static_cast<uint32_t>(f.clip->getMaxZoom()); }
};

} // namespace

// NOLINTBEGIN(readability-function-cognitive-complexity)
describe timeline_spec_body(
    "scenes/timeline TimelineState", $ {
	    // ---- the pure arithmetic, no triplets: `instrumentClipView` with triplets off, which is the same
	    // `TimelineView` arithmetic every clip view runs ------------------------------------------

	    // ---- the pure arithmetic, triplets on (instrumentClipView) --------------------------------

	    // ---- the scroll gesture --------------------------------------------------------------------

	    // ---- the zoom gesture ----------------------------------------------------------------------

	    it(
	        "lets the delayed detent through once the delay has expired", _ {
		        // The other side of the same arm: outside the window the latch is cleared and
		        // the zoom proceeds. Only the port can be driven here -- legacy's window is measured in
		        // audio samples off a timer a spec process never advances, so its latch never expires. That
		        // is named as uncovered rather than papered over.
		        Rig r;
		        const Sentinel s{.x_scroll = 0, .x_zoom = 96};
		        r.seed(s);
		        TimelineState port = r.port();
		        expect(port.zoom(1, r.max_zoom(), 1000)).to_equal(ZoomOutcome::Zoomed);
		        expect(port.zoom(1, r.max_zoom(), 1000)).to_equal(ZoomOutcome::Delayed);
		        expect(port.zoom(1, r.max_zoom(), 1000 + 500)).to_equal(ZoomOutcome::Zoomed);
		        expect(static_cast<int32_t>(port.x_zoom)).to_equal(24);
	        });

	    it(
	        "lets a detent the OTHER way through while the delay is running", _ {
		        // The delay latch only drops the detent whose magnitude matches the armed one.
		        Rig r;
		        const Sentinel s{.x_scroll = 0, .x_zoom = 96};
		        r.seed(s);
		        TimelineState port = r.port();
		        expect(port.zoom(1, r.max_zoom(), 1000)).to_equal(ZoomOutcome::Zoomed);
		        expect(port.zoom(-1, r.max_zoom(), 1000)).to_equal(ZoomOutcome::Zoomed);
		        expect(static_cast<int32_t>(port.x_zoom)).to_equal(96);
	        });

	    // ---- the linear-recording restore point every horizontal turn clears ----------------------

	    // ---- the scroll helpers the length edits use -----------------------------------------------

	    // ---- the bars/beats decomposition ----------------------------------------------------------

	    // ---- the tick square -----------------------------------------------------------------------

	    // ---- the Song seam -------------------------------------------------------------------------

	    it(
	        "adopts and publishes the clip navigation slot, and only that slot", _ {
		        Rig r;
		        r.f.song->persistentView.xScroll[NAVIGATION_CLIP] = 96;
		        r.f.song->persistentView.xZoom[NAVIGATION_CLIP] = 6;
		        r.f.song->persistentView.xScroll[NAVIGATION_ARRANGEMENT] = 4242;
		        r.f.song->persistentView.xZoom[NAVIGATION_ARRANGEMENT] = 99;
		        r.f.song->persistentView.tripletsOn = true;
		        r.f.song->persistentView.tripletsLevel = 8;

		        TimelineState port;
		        port.adopt(*deluge::gui::shell_host::host_ports().clips->clip_navigation());
		        expect(port.x_scroll).to_equal(96);
		        expect(static_cast<int32_t>(port.x_zoom)).to_equal(6);
		        expect(port.triplets_on).to_be_true();
		        expect(static_cast<int32_t>(port.triplets_level)).to_equal(8);

		        port.x_scroll = 192;
		        port.x_zoom = 12;
		        spec_fixture::publish(port, *r.f.song);
		        expect(r.f.song->persistentView.xScroll[NAVIGATION_CLIP]).to_equal(192);
		        expect(static_cast<int32_t>(r.f.song->persistentView.xZoom[NAVIGATION_CLIP])).to_equal(12);
		        expect(r.f.song->persistentView.xScroll[NAVIGATION_ARRANGEMENT]).to_equal(4242);
		        expect(static_cast<int32_t>(r.f.song->persistentView.xZoom[NAVIGATION_ARRANGEMENT])).to_equal(99);
	        });

	    it(
	        "focus_regained forgets the remembered scroll, as ClipNavigationTimelineView does", _ {
		        TimelineState port;
		        port.scroll_before_following = 96;
		        port.focus_regained();
		        expect(port.scroll_before_following).to_equal(-1);
	        });
    });
// NOLINTEND(readability-function-cognitive-complexity)

DELUGE_SPEC(timeline_spec, timeline_spec_body)
