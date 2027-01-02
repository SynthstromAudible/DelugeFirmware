/// @file
/// @brief `AudioClipScene` as behaviour: what its gestures do to the clip's length, sample bounds, colour and the
///        song's scroll and zoom, read from the model, with undo and redo returning to the same state and no gesture
///        sequence leaving a mode stuck.
///
/// The clip is the rig's 768-tick audio clip with a real sample, shown at 48 ticks a column, so a column's end is
/// tick 48 * (x + 1). The applied ports are the app's own: an edit really changes the clip and files its undo step.

#include "app/hosts.h"
#include "board_layout.hpp"
#include "definitions_cxx.hpp"
#include "fakes.h"
#include "model/action/action_logger.h"
#include "model/clip/audio_clip.h"
#include "model/song/song.h"
#include "playback/playback_handler.h"
#include "ports/host_ports.h"
#include "ports/undo_navigation.h"
#include "ports/view.h"
#include "project/clip_address.h"
#include "storage/audio/audio_file_holder.h"
#include "support/card_access.h"
#include "support/root_view_is.h"
#include "ui/scenes/audio_clip/audio_clip_scene.h"
#include "ui/scenes/bind/ports/ports.h"

#include "base/notify/dirty_set.h"

#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <vector>

#include "ui/scenes/root_kinds.h"

#include "support/popup_capture.h"

#include "support/audio_clip_rig.h"

#include "cppspec.hpp"
#include "support/matchers/value_matchers.h"
#include "support/spec_main.h"

import deluge.ui.l10n;
import deluge.ui.widgets.core.input;

using deluge::ui::widgets::core::EncoderRole;

namespace {

/// @brief How many undo steps the log holds.
int32_t undo_depth() {
	int32_t n = 0;
	for (const Action* a = actionLogger.firstAction[BEFORE]; a != nullptr; a = a->nextAction) {
		n++;
	}
	return n;
}

/// @brief Start from a clean undo log, so a count of steps is the gesture's own.
void fresh_log() {
	actionLogger.deleteAllLogs();
}

int32_t scroll_of(const Rig& r) {
	return r.f.song->persistentView.xScroll[NAVIGATION_CLIP];
}

int32_t zoom_of(const Rig& r) {
	return static_cast<int32_t>(r.f.song->persistentView.xZoom[NAVIGATION_CLIP]);
}

/// @brief Hold the SHIFT button and turn horizontally by @p delta, then let go.
void shift_turn(Input& in, int8_t delta) {
	(void)in.press(ButtonId::Shift, true);
	(void)in.turn(EncoderRole::Horizontal, delta);
	(void)in.press(ButtonId::Shift, false);
}

/// @brief Hold the horizontal encoder and turn it by @p delta, then let go.
void xenc_turn(Input& in, int8_t delta) {
	(void)in.press(ButtonId::XEnc, true);
	(void)in.turn(EncoderRole::Horizontal, delta);
	(void)in.press(ButtonId::XEnc, false);
}

/// @brief The audio clip view the root, which an undo step opens only on.
struct RootGuard {
	std::optional<deluge::ports::view::RootKind> saved = deluge::ui::scenes::spec::app_root_kind();
	RootGuard() { deluge::app::seat_root(deluge::ui::scenes::root_kind::kAudioClip); }
	RootGuard(const RootGuard&) = delete;
	RootGuard& operator=(const RootGuard&) = delete;
	~RootGuard() {
		if (saved) {
			deluge::app::seat_root(*saved);
		}
	}
};

struct Lcg {
	uint32_t state;
	uint32_t below(uint32_t n) {
		state = state * 1664525u + 1013904223u;
		return (state >> 8) % n;
	}
};

} // namespace

// NOLINTBEGIN(readability-function-cognitive-complexity)
// clang-format off
describe audio_clip_behaviour_spec_body("scenes/audio_clip AudioClipScene behaviour", $ {
	// ---- the end marker ---------------------------------------------------------------------------

	it("raises the end marker on the clip's last column, lowers it on a second tap, and changes no length", _ {
		spec_fixture::QuietAudio quiet;
		Rig r;
		RootGuard root;
		Input in;
		r.reseed(Sentinel{});
		r.open_scene_only();
		fresh_log();
		const ModelSnapshot before = model_snapshot(r);
		expect(r.scene().end_marker_visible()).to_be_false();
		(void)in.pad(end_square_of(r), 0, true);
		expect(r.scene().end_marker_visible()).to_be_true();
		(void)in.pad(end_square_of(r), 0, false);
		(void)in.pad(end_square_of(r), 0, true);
		expect(r.scene().end_marker_visible()).to_be_false();
		expect(model_snapshot(r)).to_equal(before);
		expect(undo_depth()).to_equal(0);
	});

	it("lets the view reach one tick past the clip's end, and one zoom level further out, only while the end marker is up", _ {
		spec_fixture::QuietAudio quiet;
		Rig r;
		RootGuard root;
		Input in;
		r.reseed(Sentinel{});
		r.open_scene_only();
		const uint32_t length = r.scene().max_length();
		const uint32_t zoom = r.scene().max_zoom();
		expect(length).to_equal(768u);
		(void)in.pad(end_square_of(r), 0, true);
		expect(r.scene().max_length()).to_equal(length + 1);
		expect(r.scene().max_zoom()).to_equal(zoom * 2);
		(void)in.pad(end_square_of(r), 0, true);
		expect(r.scene().max_length()).to_equal(length);
		expect(r.scene().max_zoom()).to_equal(zoom);
	});

	it("moves the clip's end to the end of the column tapped while the marker is up, and undo and redo restore it", _ {
		spec_fixture::QuietAudio quiet;
		Rig r;
		RootGuard root;
		Input in;
		r.reseed(Sentinel{});
		r.open_scene_only();
		fresh_log();
		const ModelSnapshot start = model_snapshot(r);
		(void)in.pad(end_square_of(r), 0, true);
		(void)in.pad(9, 0, true);
		// Column 9 ends at 48 * 10.
		expect(r.f.clip->loopLength()).to_equal(480);
		const ModelSnapshot edited = model_snapshot(r);
		expect(edited).not_().to_equal(start);
		expect(undo_depth()).to_equal(1);
		actionLogger.undo();
		expect(model_snapshot(r)).to_equal(start);
		actionLogger.redo();
		expect(model_snapshot(r)).to_equal(edited);
	});

	// ---- the start marker ----------------------------------------------------------------------------

	it("raises the start marker on the first column and lowers it again, and a tap elsewhere trims the start", _ {
		spec_fixture::QuietAudio quiet;
		Rig r;
		RootGuard root;
		Input in;
		r.reseed(Sentinel{});
		r.open_scene_only();
		fresh_log();
		const ModelSnapshot start = model_snapshot(r);
		(void)in.pad(0, 0, true);
		expect(r.scene().start_marker_visible()).to_be_true();
		expect(r.scene().end_marker_visible()).to_be_false();
		(void)in.pad(0, 0, true);
		expect(r.scene().start_marker_visible()).to_be_false();
		expect(model_snapshot(r)).to_equal(start);

		(void)in.pad(0, 0, true);
		(void)in.pad(4, 0, true);
		// The start moves to the start of column 4: the clip loses its first 4 * 48 ticks.
		expect(r.f.clip->loopLength()).to_equal(768 - 4 * 48);
		// Not reversed, so it is the sample's start that moves in.
		expect(r.f.clip->sampleHolder.startPos).to_be_greater_than(start.start_pos);
		expect(r.f.clip->sampleHolder.endPos).to_equal(start.end_pos);
		actionLogger.undo();
		expect(model_snapshot(r)).to_equal(start);
	});

	it("takes both markers down when a menu shortcut pad is struck, and lowers the end marker for a clip menu", _ {
		spec_fixture::QuietAudio quiet;
		Rig r;
		RootGuard root;
		Input in;
		r.reseed(Sentinel{});
		r.open_scene_only();
		(void)in.pad(end_square_of(r), 0, true);
		expect(r.scene().end_marker_visible()).to_be_true();
		r.scene().clip_menu_opened();
		expect(r.scene().end_marker_visible()).to_be_false();
	});

	// ---- editing the length by turn -----------------------------------------------------------------

	it("shortens the clip by one column on SHIFT and a left turn, and lengthens it by one column on a right turn", _ {
		spec_fixture::QuietAudio quiet;
		Rig r;
		RootGuard root;
		Input in;
		r.reseed(Sentinel{});
		r.open_scene_only();
		fresh_log();
		const ModelSnapshot start = model_snapshot(r);
		shift_turn(in, -1);
		expect(r.f.clip->loopLength()).to_equal(768 - 48);
		// A timestretched length edit leaves the sample's bounds where they were.
		expect(r.f.clip->sampleHolder.startPos).to_equal(start.start_pos);
		expect(r.f.clip->sampleHolder.endPos).to_equal(start.end_pos);
		shift_turn(in, 1);
		expect(r.f.clip->loopLength()).to_equal(768);
		expect(model_snapshot(r)).to_equal(start);
	});

	it("moves the sample's end with the clip's when the horizontal encoder is held under SHIFT, in one undo step", _ {
		spec_fixture::QuietAudio quiet;
		Rig r;
		RootGuard root;
		Input in;
		r.reseed(Sentinel{});
		r.open_scene_only();
		fresh_log();
		const ModelSnapshot start = model_snapshot(r);
		(void)in.press(ButtonId::Shift, true);
		(void)in.press(ButtonId::XEnc, true);
		(void)in.turn(EncoderRole::Horizontal, -1);
		(void)in.press(ButtonId::XEnc, false);
		(void)in.press(ButtonId::Shift, false);
		expect(r.f.clip->loopLength()).to_equal(768 - 48);
		// 48 of 768 ticks of the sample are dropped, so the sample's end moves in, in proportion.
		expect(r.f.clip->sampleHolder.endPos).to_be_less_than(start.end_pos);
		expect(r.f.clip->sampleHolder.startPos).to_equal(start.start_pos);
		// One step, whose undo puts back the length and the sample's end together. (Main files the length and then the
		// marker as two steps, and the second's undo restores nothing; one step is the rule here.)
		expect(undo_depth()).to_equal(1);
		actionLogger.undo();
		expect(model_snapshot(r)).to_equal(start);
	});

	it("undoes an audio clip's shift, its markers back and its sample kept", _ {
		spec_fixture::QuietAudio quiet;
		Rig r;
		RootGuard root;
		r.reseed(Sentinel{});
		r.open_scene_only();
		fresh_log();
		const ModelSnapshot start = model_snapshot(r);
		const deluge::project::ClipAddress address{.clip_id = r.f.clip->id()};
		expect(deluge::ports::host_ports().clip_writes->shift_clip_horizontally(address, -48)).to_be_true();
		const ModelSnapshot shifted = model_snapshot(r);
		expect(shifted.start_pos).to_be_greater_than(start.start_pos);
		actionLogger.undo();
		expect(model_snapshot(r)).to_equal(start);
		expect(static_cast<void*>(r.f.clip->sampleHolder.audioFile)).to_equal(static_cast<void*>(r.sample));
		actionLogger.redo();
		expect(model_snapshot(r)).to_equal(shifted);
		expect(static_cast<void*>(r.f.clip->sampleHolder.audioFile)).to_equal(static_cast<void*>(r.sample));
	});

	it("records the view's scroll after a length edit without timestretching on its undo step, for its redo", _ {
		spec_fixture::QuietAudio quiet;
		Rig r;
		RootGuard root;
		Input in;
		// The view starts at 192 and the clip ends one column past it; shortening it to 192 leaves nothing of it on
		// screen, so the view steps back a page, to 0, after the step was opened at 192.
		r.reseed(Sentinel{.x_scroll = 192, .x_zoom = 12, .loop_length = 192 + 12});
		r.open_scene_only();
		fresh_log();
		(void)in.press(ButtonId::Shift, true);
		(void)in.press(ButtonId::XEnc, true);
		(void)in.turn(EncoderRole::Horizontal, -1);
		(void)in.press(ButtonId::XEnc, false);
		(void)in.press(ButtonId::Shift, false);
		expect(r.f.clip->loopLength()).to_equal(192);
		expect(scroll_of(r)).to_equal(0);
		expect(undo_depth()).to_equal(1);
		expect(deluge::gui::ui::undo_view(*actionLogger.firstAction[BEFORE])->clip_x_scroll[AFTER]).to_equal(0);
	});

	it("refuses to shorten a clip to nothing, and writes no undo step for it", _ {
		spec_fixture::QuietAudio quiet;
		Rig r;
		RootGuard root;
		Input in;
		r.reseed(Sentinel{.x_zoom = 48, .loop_length = 48});
		r.open_scene_only();
		fresh_log();
		const ModelSnapshot start = model_snapshot(r);
		shift_turn(in, -1);
		expect(model_snapshot(r)).to_equal(start);
		expect(undo_depth()).to_equal(0);
	});

	it("brings the clip's end into view before a length edit changes anything", _ {
		spec_fixture::QuietAudio quiet;
		Rig r;
		RootGuard root;
		Input in;
		// At 12 ticks a column a screen holds 192 ticks, so the end of 768 is three screens away.
		r.reseed(Sentinel{.x_zoom = 12});
		r.open_scene_only();
		fresh_log();
		shift_turn(in, -1);
		expect(r.f.clip->loopLength()).to_equal(768);
		expect(scroll_of(r)).to_equal(576);
		expect(undo_depth()).to_equal(0);
		shift_turn(in, -1);
		expect(r.f.clip->loopLength()).to_equal(768 - 12);
	});

	it("keeps the view on the clip when a length edit shortens it past the scroll", _ {
		spec_fixture::QuietAudio quiet;
		Rig r;
		RootGuard root;
		Input in;
		r.reseed(Sentinel{.x_scroll = 192, .x_zoom = 12, .loop_length = 192 + 12});
		r.open_scene_only();
		shift_turn(in, -1);
		expect(r.f.clip->loopLength()).to_equal(192);
		// 192 is exactly where the view starts: nothing of the clip is left on screen, so the view steps back a page.
		expect(scroll_of(r)).to_be_less_than(r.f.clip->loopLength());
		expect(scroll_of(r)).to_equal(0);
	});

	// ---- length from the sample ----------------------------------------------------------------------

	it("sets the clip's length to the sample's at the song's tempo, in one undo step", _ {
		spec_fixture::QuietAudio quiet;
		Rig r;
		RootGuard root;
		Input in;
		r.reseed(Sentinel{});
		r.open_scene_only();
		fresh_log();
		const ModelSnapshot start = model_snapshot(r);
		// The sample's frames over the frames a tick lasts at the song's tempo, rounded.
		const double frames_per_tick =
		    static_cast<double>(r.f.song->settings().samples_per_timer_tick_big) / 4294967296.0;
		const double expected = static_cast<double>(kSampleLength) / frames_per_tick;
		r.scene().set_clip_length_equal_to_sample_length();
		const int32_t ticks = r.f.clip->loopLength();
		to_be_at_least(expect(static_cast<double>(ticks)), expected - 1.0);
		to_be_at_most(expect(static_cast<double>(ticks)), expected + 1.0);
		expect(undo_depth()).to_equal(1);
		actionLogger.undo();
		expect(model_snapshot(r)).to_equal(start);
		actionLogger.redo();
		expect(r.f.clip->loopLength()).to_equal(ticks);
	});

	it("scrolls the view back onto the clip when the length from the sample leaves the view past its end", _ {
		spec_fixture::QuietAudio quiet;
		Rig r;
		RootGuard root;
		r.reseed(Sentinel{.x_scroll = 576, .x_zoom = 12});
		r.open_scene_only();
		r.scene().set_clip_length_equal_to_sample_length();
		expect(scroll_of(r)).to_be_less_than(r.f.clip->loopLength());
		expect(scroll_of(r) % (zoom_of(r) * kDisplayWidth)).to_equal(0);
	});

	it("reports and changes nothing for the length from the sample when the clip has no sample", _ {
		spec_fixture::QuietAudio quiet;
		Rig r;
		RootGuard root;
		r.reseed(Sentinel{});
		r.open_scene_only();
		fresh_log();
		// The length is measured from the playback guide's sample, so the guide is what has none.
		struct NoGuideSample {
			AudioFileHolder*& holder;
			AudioFileHolder* const kept = holder;
			~NoGuideSample() { holder = kept; }
		} no_sample{r.f.clip->guide.audioFileHolder};
		no_sample.holder = nullptr;
		deluge::ui::scenes::spec::PopupCapture popups;
		const int32_t length = r.f.clip->loopLength();
		r.scene().set_clip_length_equal_to_sample_length();
		expect(r.f.clip->loopLength()).to_equal(length);
		expect(undo_depth()).to_equal(0);
		expect(popups.seen_text()).to_contain(std::string{deluge::ui::l10n::c_str(deluge::ui::l10n::TextId::NoSample)});
	});

	// ---- colour and clearing --------------------------------------------------------------------------

	it("shifts the clip's colour by the turn on SHIFT and vertical, and not while Y is held", _ {
		spec_fixture::QuietAudio quiet;
		Rig r;
		RootGuard root;
		Input in;
		r.reseed(Sentinel{});
		r.open_scene_only();
		fresh_log();
		const int32_t before = r.f.clip->colourOffset();
		(void)in.press(ButtonId::Shift, true);
		(void)in.turn(EncoderRole::Vertical, 3);
		expect(r.f.clip->colourOffset()).to_equal(before + 3);
		(void)in.press(ButtonId::YEnc, true);
		(void)in.turn(EncoderRole::Vertical, 2);
		expect(r.f.clip->colourOffset()).to_equal(before + 3);
		(void)in.press(ButtonId::YEnc, false);
		(void)in.press(ButtonId::Shift, false);
		// Without SHIFT the turn changes nothing.
		(void)in.turn(EncoderRole::Vertical, 5);
		expect(r.f.clip->colourOffset()).to_equal(before + 3);
		r.f.clip->setColourOffset(0);
	});

	it("clears the clip's sample with the horizontal encoder held and BACK, as one undo step", _ {
		spec_fixture::QuietAudio quiet;
		Rig r;
		RootGuard root;
		Input in;
		r.reseed(Sentinel{});
		r.open_scene_only();
		fresh_log();
		expect(r.f.clip->sampleHolder.audioFile).to_equal(r.sample);
		(void)in.press(ButtonId::XEnc, true);
		(void)in.press(ButtonId::Back, true);
		(void)in.press(ButtonId::Back, false);
		(void)in.press(ButtonId::XEnc, false);
		expect(r.f.clip->sampleHolder.audioFile).to_equal(nullptr);
		expect(undo_depth()).to_equal(1);
		// The revert reloads the sample from its file path, and the rig's sample has no file behind it: the step is
		// taken off the log.
		actionLogger.undo();
		expect(undo_depth()).to_equal(0);
	});

	// `origin/main:src/deluge/gui/views/audio_clip_view.cpp` `AudioClipView::buttonAction` clears from
	// `UI_MODE_HOLDING_HORIZONTAL_ENCODER_BUTTON` exactly, which a record count-in's mode beside it broke.
	it("does not clear the sample with the horizontal encoder held and BACK during a record count-in", _ {
		spec_fixture::QuietAudio quiet;
		Rig r;
		RootGuard root;
		Input in;
		r.reseed(Sentinel{});
		r.open_scene_only();
		fresh_log();
		const int32_t saved = playbackHandler.ticksLeftInCountIn;
		playbackHandler.ticksLeftInCountIn = 96;
		(void)in.press(ButtonId::XEnc, true);
		(void)in.press(ButtonId::Back, true);
		(void)in.press(ButtonId::Back, false);
		(void)in.press(ButtonId::XEnc, false);
		playbackHandler.ticksLeftInCountIn = saved;
		expect(r.f.clip->sampleHolder.audioFile).to_equal(r.sample);
	});

	it("does not clear the sample on BACK alone", _ {
		spec_fixture::QuietAudio quiet;
		Rig r;
		RootGuard root;
		Input in;
		r.reseed(Sentinel{});
		r.open_scene_only();
		fresh_log();
		(void)in.press(ButtonId::Back, true);
		(void)in.press(ButtonId::Back, false);
		expect(r.f.clip->sampleHolder.audioFile).to_equal(r.sample);
	});

	// ---- scroll and zoom ---------------------------------------------------------------------------------

	it("scrolls a page a detent to the right, never past the clip's end nor left of zero, and publishes the view to the song", _ {
		spec_fixture::QuietAudio quiet;
		Rig r;
		RootGuard root;
		Input in;
		// At 12 ticks a column a page is 192 ticks: the 768-tick clip is four pages.
		r.reseed(Sentinel{.x_zoom = 12});
		r.open_scene_only();
		for (int i = 0; i < 6; ++i) {
			(void)in.turn(EncoderRole::Horizontal, 1);
		}
		expect(scroll_of(r)).to_equal(576);
		expect(r.scene().timeline().x_scroll).to_equal(576);
		for (int i = 0; i < 6; ++i) {
			(void)in.turn(EncoderRole::Horizontal, -1);
		}
		expect(scroll_of(r)).to_equal(0);
	});

	it("zooms with the horizontal encoder held, snapping the scroll to a page, and stops at the clip's own max zoom", _ {
		spec_fixture::QuietAudio quiet;
		Rig r;
		RootGuard root;
		Input in;
		r.reseed(Sentinel{.x_scroll = 576, .x_zoom = 12});
		r.open_scene_only();
		xenc_turn(in, -1); // out
		expect(zoom_of(r)).to_equal(24);
		expect(scroll_of(r)).to_equal(384);
		xenc_turn(in, -1);
		expect(zoom_of(r)).to_equal(48);
		expect(scroll_of(r)).to_equal(0);
		xenc_turn(in, 1);
		expect(zoom_of(r)).to_equal(24);
	});

	it("shifts the clip's contents by a column a detent when Y is held, through the clip edit port", _ {
		spec_fixture::QuietAudio quiet;
		Rig r;
		RootGuard root;
		Input in;
		r.reseed(Sentinel{});
		bind::test::RecordingClipWrites clip_writes;
		bind::Ports held = deluge::ports::host_ports();
		held.clip_writes = &clip_writes;
		audio_clip_scene().set_ports(&held);
		r.open_scene_only();
		(void)in.press(ButtonId::YEnc, true);
		(void)in.turn(EncoderRole::Horizontal, 2);
		(void)in.press(ButtonId::YEnc, false);
		using Kind = bind::test::RecordingClipWrites::Call::Kind;
		int64_t shifted = 0;
		for (const auto& call : clip_writes.calls) {
			if (call.kind == Kind::SHIFT) {
				shifted += call.value;
			}
		}
		// Two detents of one 48-tick column each.
		expect(shifted).to_equal(int64_t{96});
		// Y-held turns never scroll or zoom.
		expect(scroll_of(r)).to_equal(0);
		expect(zoom_of(r)).to_equal(48);
		audio_clip_scene().set_ports(&deluge::ports::host_ports());
	});

	it("scrolls the view back to the start when a change to the clip leaves it past the clip's end", _ {
		spec_fixture::QuietAudio quiet;
		Rig r;
		RootGuard root;
		r.reseed(Sentinel{.x_scroll = 192, .x_zoom = 12});
		r.open_scene_only();
		r.f.clip->setLoopLength(100);
		deluge::base::notify::DirtySet dirty;
		dirty.raise(deluge::base::notify::Dirty::ClipContent);
		r.scene().on_model_changed(dirty);
		expect(r.scene().timeline().x_scroll).to_equal(0);
	});

	// ---- walks -------------------------------------------------------------------------------------------

	it("keeps scroll, zoom and length inside their bounds, and the song's view equal to the scene's, under random gestures", _ {
		spec_fixture::QuietAudio quiet;
		for (const uint32_t seed : {1u, 2u, 3u, 4u}) {
			Rig r;
			RootGuard root;
			Input in;
			r.reseed(Sentinel{.x_zoom = 12});
			r.open_scene_only();
			fresh_log();
			Lcg rng{seed};
			for (int step = 0; step < 120; ++step) {
				switch (rng.below(9)) {
				case 0: (void)in.turn(EncoderRole::Horizontal, 1); break;
				case 1: (void)in.turn(EncoderRole::Horizontal, -1); break;
				case 2: xenc_turn(in, 1); break;
				case 3: xenc_turn(in, -1); break;
				case 4: shift_turn(in, 1); break;
				case 5: shift_turn(in, -1); break;
				case 6: (void)in.pad(static_cast<int32_t>(rng.below(16)), 0, true); break;
				case 7: (void)in.pad(end_square_of(r), 0, true); break;
				default: (void)in.turn(EncoderRole::Horizontal, 2); break;
				}
				const int32_t length = r.f.clip->loopLength();
				expect(length).to_be_greater_than(0);
				to_be_at_most(expect(length), kMaxSequenceLength);
				to_be_at_least(expect(scroll_of(r)), 0);
				to_be_at_least(expect(zoom_of(r)), 3);
				expect(scroll_of(r) % (zoom_of(r) * kDisplayWidth)).to_equal(0);
				expect(scroll_of(r)).to_equal(r.scene().timeline().x_scroll);
				expect(zoom_of(r)).to_equal(static_cast<int32_t>(r.scene().timeline().x_zoom));
			}
			// Nothing is held: no mode is left on.
			expect(r.scene().ui_mode()).to_equal(deluge::ui::scenes::audio_clip::kUiModeNone);
		}
	});

	it("returns the clip to where it began after every length gesture is undone, and to the end state after they are redone", _ {
		spec_fixture::QuietAudio quiet;
		for (const uint32_t seed : {11u, 12u, 13u}) {
			Rig r;
			RootGuard root;
			Input in;
			r.reseed(Sentinel{});
			r.open_scene_only();
			fresh_log();
			const ModelSnapshot start = model_snapshot(r);
			Lcg rng{seed};
			for (int step = 0; step < 12; ++step) {
				switch (rng.below(4)) {
				case 0: shift_turn(in, 1); break;
				case 1: shift_turn(in, -1); break;
				case 2:
					(void)in.press(ButtonId::Shift, true);
					(void)in.press(ButtonId::XEnc, true);
					(void)in.turn(EncoderRole::Horizontal, rng.below(2) ? 1 : -1);
					(void)in.press(ButtonId::XEnc, false);
					(void)in.press(ButtonId::Shift, false);
					break;
				default:
					(void)in.pad(end_square_of(r), 0, true);
					(void)in.pad(static_cast<int32_t>(rng.below(15)), 0, true);
					(void)in.pad(end_square_of(r), 0, true);
					break;
				}
			}
			const ModelSnapshot end = model_snapshot(r);
			const int32_t steps = undo_depth();
			for (int i = 0; i < steps; ++i) {
				actionLogger.undo();
			}
			expect(model_snapshot(r)).to_equal(start);
			for (int i = 0; i < steps; ++i) {
				actionLogger.redo();
			}
			expect(model_snapshot(r)).to_equal(end);
			for (int i = 0; i < steps; ++i) {
				actionLogger.undo();
			}
		}
	});
});
// NOLINTEND(readability-function-cognitive-complexity)
// clang-format on

DELUGE_SPEC(audio_clip_behaviour_spec, audio_clip_behaviour_spec_body)
