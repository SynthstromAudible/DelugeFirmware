#pragma once
/// @file
/// @brief The clip's note edits' differential rig: the note-editing rig's songs plus a scale-mode clip with an
///        accidental row, a CV clip and a clip that wrap-edits, the live side that drives the instrument clip view and
///        the automation view through their legacy hooks, and the digests every side is compared on.
///
/// A frame's model is the note-editing rig's (`note_edit::model_digest`, `note_edit::ui_digest`), then the rows the
/// step asked to repaint and the rows whose pads changed without being asked for (`repaint_digest`), then the lit
/// LEDs. A case's last step is `kUndoWalk`: its frame adds the undo log (`undo_log`), each step undone and redone in
/// turn with the song after each, so a later host's steps are compared with legacy's step by step.

#include "board_layout.hpp"
#include "definitions_cxx.hpp"
#include "gui/ui/shell_runtime.h"
#include "gui/views/automation_root.h"
#include "gui/views/instrument_clip_root.h"
#include "support/differential/differential.h"
#include "support/note_edit_rig.h"
#include "support/session_rig.h"

#include "base/notify/dirty_set.h"
#include "gui/ui/notify_drain.h"
#include "gui/ui/root_ui.h"
#include "gui/ui/ui.h"
#include "model/action/action.h"
#include "model/action/action_logger.h"
#include "model/clip/instrument_clip.h"
#include "model/model_stack.h"
#include "model/note/note_row.h"
#include "model/song/song.h"
#include "ui/shell/profile.h"
#include "ui/widgets/core/input.h"
#include "util/synth_noise.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <format>
#include <initializer_list>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

extern uint32_t whichMainRowsNeedRendering; // `gui/ui/ui.cpp`: the main rows a render is pending for
extern uint32_t whichSideRowsNeedRendering; // `gui/ui/ui.cpp`: the sidebar rows a render is pending for

namespace deluge::ui::test::clip_note {

namespace diff = deluge::ui::test::differential;
namespace ne = deluge::ui::test::note_edit;
using deluge::ui::shell::ButtonId;
using deluge::ui::widgets::core::EncoderRole;

/// @brief Which song a case plays on: the note-editing rig's kinds, plus `SCALE_SYNTH` (the synth clip in scale mode
///        with a note on an accidental pitch behind its first row, scrolled down two rows so its rows sit at 3, 5 and
///        7), `CV`, and `WRAP_EDIT` (the synth clip two screens long, wrap-editing at one screen).
enum class SongKind : uint8_t { SYNTH, KIT, KIT_AFFECT_ENTIRE, MIDI, CV, SCALE_SYNTH, WRAP_EDIT };

/// @brief The rows `SCALE_SYNTH` scrolls its view down by, so its rows show at `kNoteRows` plus this.
inline constexpr int32_t kScaleScroll = 2;
/// @brief The square the accidental's note starts on, in `SCALE_SYNTH`.
inline constexpr int32_t kAccidentalSquare = 7;
/// @brief The noise seed every case starts from, so a humanize draws the same offsets on every run.
inline constexpr uint32_t kNoiseSeed = 0x5eed;

/// @brief The scale-mode clip: an accidental (the semitone above the lowest row, out of the key) with a note at
///        `kAccidentalSquare`, and the view scrolled down `kScaleScroll` rows.
inline void prepare_scale_synth() {
	auto* clip = static_cast<InstrumentClip*>(currentSong->getCurrentClip());
	clip->inScaleMode = true;
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
	ModelStackWithTimelineCounter* stack = setupModelStackWithTimelineCounter(memory, currentSong, clip);
	const int32_t pitch = clip->noteRows[0].y() + 1;
	ModelStackWithNoteRow* row = clip->getOrCreateNoteRowForYNote(pitch, stack);
	if (row != nullptr && row->getNoteRowAllowNull() != nullptr) {
		ne::detail::add_note(row, kAccidentalSquare, 90);
	}
	clip->yScroll -= kScaleScroll;
	actionLogger.deleteAllLogs();
}

/// @brief The wrap-editing clip: two screens long, its edits copied to every screen.
inline void prepare_wrap_edit() {
	auto* clip = static_cast<InstrumentClip*>(currentSong->getCurrentClip());
	clip->setLoopLength(clip->loopLength() * 2);
	clip->wrapEditing = true;
	clip->wrapEditLevel = currentSong->persistentView.xZoom[NAVIGATION_CLIP] * kDisplayWidth;
}

/// @brief The note-editing rig's song kind @p k is made from.
[[nodiscard]] constexpr ne::SongKind base_kind(SongKind k) {
	switch (k) {
	case SongKind::KIT:
		return ne::SongKind::KIT;
	case SongKind::KIT_AFFECT_ENTIRE:
		return ne::SongKind::KIT_AFFECT_ENTIRE;
	case SongKind::MIDI:
		return ne::SongKind::MIDI;
	case SongKind::CV:
		return ne::SongKind::CV;
	case SongKind::SYNTH:
	case SongKind::SCALE_SYNTH:
	case SongKind::WRAP_EDIT:
		return ne::SongKind::SYNTH;
	}
	return ne::SongKind::SYNTH;
}

/// @brief What a rig runs on the fresh song before a case begins.
using Preparation = void (*)();

/// @brief What @p k runs on the fresh song before a case begins, if anything.
[[nodiscard]] constexpr Preparation kind_preparation(SongKind k) {
	switch (k) {
	case SongKind::SCALE_SYNTH:
		return prepare_scale_synth;
	case SongKind::WRAP_EDIT:
		return prepare_wrap_edit;
	default:
		return nullptr;
	}
}

/// @brief The rows a song's three note rows show on, and a row with no notes (a melodic clip's pitch with no row; the
///        kit's row above its drums).
struct Rows {
	uint8_t r0;
	uint8_t r1;
	uint8_t r2;
	uint8_t empty;
};

/// @brief Where @p k's rows show.
[[nodiscard]] constexpr Rows rows_of(SongKind k) {
	if (k == SongKind::KIT || k == SongKind::KIT_AFFECT_ENTIRE) {
		return {ne::kKitRows[0], ne::kKitRows[1], ne::kKitRows[2], 4};
	}
	if (k == SongKind::SCALE_SYNTH) {
		return {static_cast<uint8_t>(ne::kNoteRows[0] + kScaleScroll),
		        static_cast<uint8_t>(ne::kNoteRows[1] + kScaleScroll),
		        static_cast<uint8_t>(ne::kNoteRows[2] + kScaleScroll), 6};
	}
	return {ne::kNoteRows[0], ne::kNoteRows[1], ne::kNoteRows[2], 7};
}

/// @brief The undo walk: an encoder no board has (`EncoderRole::Count`) turned one detent. Every case ends with it;
///        the live side answers it with `undo_log` in the frame's model.
inline const diff::Step kUndoWalk = diff::Step::turn(EncoderRole::Count, 1);

/// @brief How many redo steps the undo log holds.
[[nodiscard]] inline int32_t redo_steps() {
	int32_t n = 0;
	for (const Action* a = actionLogger.firstAction[AFTER]; a != nullptr; a = a->nextAction) {
		n++;
	}
	return n;
}

/// @brief @p digest without where each row shows (`y=`): a redo puts the view's scroll back as its step recorded it,
///        so the walk's own check compares the song alone.
[[nodiscard]] inline std::string without_row_positions(std::string_view digest) {
	std::string out;
	size_t at = 0;
	while (at < digest.size()) {
		const size_t y = digest.find(" y=", at);
		if (y == std::string_view::npos) {
			out += digest.substr(at);
			break;
		}
		out += digest.substr(at, y - at);
		at = digest.find(' ', y + 1);
		if (at == std::string_view::npos) {
			break;
		}
	}
	return out;
}

/// @brief The undo log, walked: the undo and redo depths before the walk, each undo step's `ActionType` newest first,
///        then the song (`note_edit::model_digest`) after undoing each step in turn and after redoing each in turn,
///        then the depths after. The walk ends with the song where it began; when it does not, the log says so
///        (`RIG ERROR`, with the song it began with), and the case fails on it unless the spec names the case.
[[nodiscard]] inline std::string undo_log() {
	const int32_t depth = ne::undo_steps();
	std::string out = std::format("undo log: depth={} redo={} steps=", depth, redo_steps());
	for (const Action* a = actionLogger.firstAction[BEFORE]; a != nullptr; a = a->nextAction) {
		out += std::format("{}{}", a == actionLogger.firstAction[BEFORE] ? "" : ",", static_cast<int32_t>(a->type));
	}
	const std::string start = ne::model_digest();
	for (int32_t i = 0; i < depth; ++i) {
		actionLogger.undo();
		out += std::format("\nundo {}: {}", i + 1, ne::model_digest());
	}
	for (int32_t i = 0; i < depth; ++i) {
		actionLogger.redo();
		out += std::format("\nredo {}: {}", i + 1, ne::model_digest());
	}
	out += std::format("\nafter: depth={} redo={}", ne::undo_steps(), redo_steps());
	if (without_row_positions(ne::model_digest()) != without_row_positions(start)) {
		out += "\nRIG ERROR: the undo walk did not return the song to where it began: " + start;
	}
	return out;
}

/// @brief The device pass's first half: the legacy consumer's dirty facts drained, and what they change applied before
///        anything renders (`apply_drained_facts`), as `drain_notifications` does ahead of the render.
/// @return The facts drained, for `take_repaint_masks`.
[[nodiscard]] inline deluge::base::notify::DirtySet drain_pending_facts() {
	const deluge::base::notify::DirtySet drained =
	    deluge::base::notify::dirty().drain(deluge::base::notify::DirtyConsumer::Legacy);
	apply_drained_facts(drained);
	return drained;
}

/// @brief The rows the views asked to repaint since the last call (`uiNeedsRendering`'s masks, main and sidebar, one
///        bit a row from the bottom), taken as a render pass takes them. The pass first drains the legacy consumer's
///        dirty facts (`drain_notifications`): an undo's or a note write's raise asks for the whole grid there
///        (`legacy_redraw_for`), so those rows are asked for too.
/// @param drained_before Facts the pass drained before it rendered (`drain_pending_facts`), asking for their rows as
///                       well.
[[nodiscard]] inline std::pair<uint32_t, uint32_t>
take_repaint_masks(const deluge::base::notify::DirtySet& drained_before = {}) {
	const LegacyRedraw now =
	    legacy_redraw_for(deluge::base::notify::dirty().drain(deluge::base::notify::DirtyConsumer::Legacy));
	const LegacyRedraw earlier = legacy_redraw_for(drained_before);
	const LegacyRedraw redraw{.main_rows = now.main_rows || earlier.main_rows,
	                          .sidebar_rows = now.sidebar_rows || earlier.sidebar_rows};
	if (RootUI* const root = getRootUI(); root != nullptr && (redraw.main_rows || redraw.sidebar_rows)) {
		uiNeedsRendering(root, redraw.main_rows ? 0xFFFFFFFF : 0, redraw.sidebar_rows ? 0xFFFFFFFF : 0);
	}
	const std::pair<uint32_t, uint32_t> masks{whichMainRowsNeedRendering, whichSideRowsNeedRendering};
	clearPendingUIRendering();
	return masks;
}

/// @brief The repaint digest: the rows the step asked to repaint (@p masks) and, against the frame before (@p before,
///        none for the first), the rows whose pads changed without being asked for, which the device would keep
///        showing as they were until the next render of that row (`stale`).
[[nodiscard]] inline std::string repaint_digest(std::pair<uint32_t, uint32_t> masks, const diff::Frame& now,
                                                const std::optional<diff::Frame>& before) {
	uint32_t stale_main = 0;
	uint32_t stale_side = 0;
	if (before) {
		for (size_t y = 0; y < diff::Mask::kRows; ++y) {
			for (size_t x = 0; x < diff::Mask::kColumns; ++x) {
				if (now.pads[y][x] == before->pads[y][x]) {
					continue;
				}
				if (x < kDisplayWidth) {
					stale_main |= ((masks.first >> y) & 1u) == 0 ? 1u << y : 0;
				}
				else {
					stale_side |= ((masks.second >> y) & 1u) == 0 ? 1u << y : 0;
				}
			}
		}
	}
	return std::format("repaint main={:08x} side={:08x} stale={:02x}/{:02x}", masks.first, masks.second, stale_main,
	                   stale_side);
}

/// @brief Whether @p root is a view the shell draws whole (the automation view, the instrument clip view).
[[nodiscard]] inline bool shell_drawn_root(const RootUI* root) {
	return automation_is(root) || root == &instrumentClipView;
}

/// @brief The repaint digest under a root the shell draws (the automation view, the instrument clip view): the shell
/// draws the whole grid when it
///        draws, so what is checked is the rows whose pads changed in a step the shell drew no grid in (`stale`).
///        @p drew is whether the step drew the grid.
[[nodiscard]] inline std::string shell_repaint_digest(bool drew, const diff::Frame& now,
                                                      const std::optional<diff::Frame>& before) {
	const uint32_t asked = drew ? 0xFFFFFFFF : 0;
	const std::string digest = repaint_digest({asked, asked}, now, before);
	return "repaint shell" + digest.substr(digest.find(" stale="));
}

/// @brief @p frames, legacy's frozen ones, with each repaint digest taken under the automation view or the instrument
///        clip view (`root=t`, `root=i`) read as the shell's (`shell_repaint_digest`): legacy's masks were its own
///        view's mechanism, and its stale rows stay compared. A step that asked for any main row drew all eight, as the
///        automation view's `renderMainPads` draws every row whatever rows are asked for and the pad driver sends every
///        column
///        (`origin/main:src/deluge/gui/views/automation_view.cpp`), so it leaves no main row stale; the digest, which
///        counted the rows not asked for as stale, is read that way.
[[nodiscard]] inline std::vector<diff::Frame> shell_hosted_repaints(std::vector<diff::Frame> frames) {
	constexpr std::string_view kMain = "repaint main=";
	constexpr std::string_view kStale = " stale=";
	for (diff::Frame& f : frames) {
		if (f.model.find(" root=t ") == std::string::npos && f.model.find(" root=i ") == std::string::npos) {
			continue;
		}
		const size_t at = f.model.find(kMain);
		const size_t stale = f.model.find(kStale, at);
		if (at == std::string::npos || stale == std::string::npos) {
			continue;
		}
		const bool asked_main = f.model.compare(at + kMain.size(), 8, "00000000") != 0;
		if (asked_main) {
			f.model.replace(stale + kStale.size(), 2, "00");
		}
		f.model.replace(at, stale - at, "repaint shell");
	}
	return frames;
}

/// @brief The live legacy views as the note-editing rig drives them (`note_edit::LiveSide`), each case from the same
///        noise seed and with no repaint pending, each frame's model carrying the repaint digest and the LEDs, a mod
///        button and a gold knob's push routed as the button routine routes them, and `kUndoWalk` answered with the
///        undo log.
class LiveSide final : public diff::Side {
public:
	explicit LiveSide(ne::Rig& rig) : inner_(rig) {}

	void enter() override {
		inner_.enter();
		deluge_seed_noise(kNoiseSeed);
		(void)take_repaint_masks();
		before_.reset();
		grid_renders_ = deluge::gui::ui::shellRuntime().shell().grid_renders();
		undo_log_.clear();
	}

	void feed(const diff::Step& s, uint32_t at_ms) override {
		if (s.kind == diff::Step::Kind::Encoder && s.encoder == EncoderRole::Count && s.detents != 0) {
			undo_log_ = undo_log();
			return;
		}
		if (s.kind == diff::Step::Kind::Button && s.button >= ButtonId::Mod0 && s.button <= ButtonId::Mod7) {
			// A mod button as the button routine routes it: to the current UI's mod buttons only.
			inner_.feed(diff::Step::turn(ne::kIdle, 0), at_ms);
			deluge::ui::test::session::legacy_hold(s.button, s.down);
			getCurrentUI()->modButtonAction(std::to_underlying(s.button) - std::to_underlying(ButtonId::Mod0), s.down);
			return;
		}
		if (s.kind == diff::Step::Kind::Button && (s.button == ButtonId::ModEnc0 || s.button == ButtonId::ModEnc1)) {
			// A gold knob's push as the button routine routes it: to the current UI's buttons, then, when it does not
			// take it, to its gold knob push.
			inner_.feed(diff::Step::turn(ne::kIdle, 0), at_ms);
			deluge::ui::test::session::legacy_hold(s.button, s.down);
			UI* const ui = getCurrentUI();
			if (ui->buttonAction(deluge::ui::test::session::legacy_button(s.button), s.down)
			    == ActionResult::NOT_DEALT_WITH) {
				ui->modEncoderButtonAction(s.button == ButtonId::ModEnc0 ? 0 : 1, s.down);
			}
			return;
		}
		const auto& view = currentSong->persistentView;
		const std::pair<uint32_t, int32_t> before{view.xZoom[NAVIGATION_CLIP], view.xScroll[NAVIGATION_CLIP]};
		inner_.feed(s, at_ms);
		// The note-editing rig ends a zoom or scroll slide at once; on the device the slide's last frame asks for the
		// whole grid (`PadLEDs::renderZoom`, `TimelineView::scrollFinished`).
		const auto& after = currentSong->persistentView;
		if (before != std::pair<uint32_t, int32_t>{after.xZoom[NAVIGATION_CLIP], after.xScroll[NAVIGATION_CLIP]}
		    && getRootUI() != nullptr) {
			uiNeedsRendering(getRootUI(), 0xFFFFFFFF, 0);
		}
	}

	[[nodiscard]] diff::Frame frame(uint32_t at_ms) override {
		const deluge::base::notify::DirtySet drained = drain_pending_facts();
		diff::Frame out = inner_.frame(at_ms);
		const std::pair<uint32_t, uint32_t> masks = take_repaint_masks(drained);
		const uint32_t renders = deluge::gui::ui::shellRuntime().shell().grid_renders();
		const std::string repaint = shell_drawn_root(getRootUI())
		                                ? shell_repaint_digest(renders != grid_renders_, out, before_)
		                                : repaint_digest(masks, out, before_);
		grid_renders_ = renders;
		before_ = out;
		// Under the automation view the root's blinks are the shell's, which it drives by turning the indicator on and
		// off; the frozen frames hold them as legacy's blinkers. A menu over the view on the shared shell blinks as the
		// guest's menu did, which the frozen frames read as the indicator's state.
		deluge::ui::test::session::g_digest_shell_blinks =
		    getCurrentUI() == getRootUI() && shell_drawn_root(getRootUI())
		    && !deluge::gui::ui::shellRuntime().shell().stack().has_input_scene_above_root();
		out.model += std::format(" | {} | leds={}", repaint, deluge::ui::test::session::legacy_leds());
		deluge::ui::test::session::g_digest_shell_blinks = false;
		if (!undo_log_.empty()) {
			out.model += "\n" + undo_log_;
			undo_log_.clear();
		}
		return out;
	}

private:
	ne::LiveSide inner_;
	std::optional<diff::Frame> before_;
	/// The shell's grid draws as of the last frame.
	uint32_t grid_renders_ = 0;
	std::string undo_log_;
};

/// @brief Builds a case's steps as a parity script writes them.
struct Steps {
	std::vector<diff::Step> s;
	Steps& tap(ButtonId b) { return hold(b).release(b); }
	Steps& hold(ButtonId b) {
		s.push_back(diff::Step::press(b, true));
		return *this;
	}
	Steps& release(ButtonId b) {
		s.push_back(diff::Step::press(b, false));
		return *this;
	}
	/// @brief @p b tapped with @p chord held around it, pressed in order and released in reverse.
	Steps& chord(std::initializer_list<ButtonId> chord, ButtonId b) {
		for (const ButtonId c : chord) {
			hold(c);
		}
		tap(b);
		for (auto it = std::rbegin(chord); it != std::rend(chord); ++it) {
			release(*it);
		}
		return *this;
	}
	Steps& pad(uint8_t x, uint8_t y) { return down(x, y).up(x, y); }
	Steps& down(uint8_t x, uint8_t y) {
		s.push_back(diff::Step::pad(x, y, true));
		return *this;
	}
	Steps& up(uint8_t x, uint8_t y) {
		s.push_back(diff::Step::pad(x, y, false));
		return *this;
	}
	Steps& turn(EncoderRole role, int8_t detents) {
		s.push_back(diff::Step::turn(role, detents));
		return *this;
	}
	/// @brief @p role turned with @p b held.
	Steps& turn_holding(ButtonId b, EncoderRole role, int8_t detents) { return hold(b).turn(role, detents).release(b); }
	/// @brief The last step's frame read @p ms later.
	Steps& wait(uint16_t ms) {
		s.back() = s.back().then_wait(ms);
		return *this;
	}
	/// @brief Time passing with nothing pressed, the frame read @p ms later.
	Steps& idle(uint16_t ms) {
		s.push_back(diff::Step::turn(ne::kIdle, 0).then_wait(ms));
		return *this;
	}
	/// @brief BACK: undo in a clip view, out of a menu or browser.
	Steps& back() { return tap(ButtonId::Back); }
	/// @brief SHIFT + BACK: redo.
	Steps& redo() { return chord({ButtonId::Shift}, ButtonId::Back); }
	/// @brief The undo walk, every case's last step.
	Steps& undo_walk() {
		s.push_back(kUndoWalk);
		return *this;
	}
};

} // namespace deluge::ui::test::clip_note
