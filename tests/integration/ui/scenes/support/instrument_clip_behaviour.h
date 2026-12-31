#pragma once
/// @file
/// @brief What the instrument clip behaviour specs share: a song of one kind with the clip scene open on it, fed one
///        step at a time, and readers of the clip's rows, notes and undo log.

#include "definitions_cxx.hpp"
#include "model/action/action_logger.h"
#include "model/clip/instrument_clip.h"
#include "model/drum/drum.h"
#include "model/note/note_row.h"
#include "model/song/song.h"
#include "support/clip_note_rig.h"
#include "support/instrument_clip_rig.h"
#include "support/note_edit_rig.h"
#include "support/scene_steps.h"

#include <cstddef>
#include <cstdint>
#include <vector>

namespace deluge::ui::test::ic_behaviour {

namespace script = deluge::ui::test::scene_steps;
namespace ne = deluge::ui::test::note_edit;
namespace cn = deluge::ui::test::clip_note;
namespace ic = deluge::ui::test::instrument_clip;

/// @brief The audition and mute columns of the sidebar.
inline constexpr uint8_t kAuditionColumn = 17;
inline constexpr uint8_t kMuteColumn = 16;

/// @brief A song of kind @p kind with the instrument clip scene open on it, fed one step at a time.
struct Run {
	ne::Rig rig;
	cn::AppSide live;
	cn::Rows rows;
	uint32_t at = script::kFirstFrameMs;

	explicit Run(ic::SongKind kind)
	    : rig{ne::SongKind::SYNTH}, live{(ic::configure(rig, kind, false), rig)},
	      rows{cn::rows_of(ic::clip_note_kind(kind))} {
		live.enter();
	}

	/// @brief Every step of @p steps, then a frame.
	void play(const cn::Steps& steps) {
		for (const script::Step& step : steps.s) {
			at += 1;
			live.feed(step, at);
			at += step.wait_ms;
		}
		(void)live.frame(at);
	}

	[[nodiscard]] static InstrumentClip& clip() { return *getCurrentInstrumentClip(); }
	[[nodiscard]] static int32_t zoom() {
		return static_cast<int32_t>(currentSong->persistentView.xZoom[NAVIGATION_CLIP]);
	}
	[[nodiscard]] static std::vector<ic::NoteKey> notes() { return ic::clip_notes(); }
	[[nodiscard]] static int32_t undo_depth() { return ne::undo_steps(); }
	[[nodiscard]] static int32_t redo_depth() { return cn::redo_steps(); }

	/// @brief The id of each row's drum in the clip's row order, -1 for a row with none.
	[[nodiscard]] static std::vector<int64_t> drum_order() {
		std::vector<int64_t> out;
		for (NoteRow& row : clip().noteRows) {
			out.push_back(row.drum != nullptr && row.drum->id() ? static_cast<int64_t>(*row.drum->id()) : -1);
		}
		return out;
	}
	/// @brief The kit row the pad row @p y shows, or null when it shows none.
	[[nodiscard]] static NoteRow* row_on_pad(uint8_t y) {
		const int32_t index = static_cast<int32_t>(y) + static_cast<int32_t>(clip().yScroll);
		if (index < 0 || index >= static_cast<int32_t>(clip().noteRows.size())) {
			return nullptr;
		}
		return &clip().noteRows[static_cast<size_t>(index)];
	}
};

/// @brief Undo every step in the log, then redo them all, reading the clip each time.
struct UndoRedo {
	std::vector<ic::NoteKey> after_undo;
	std::vector<int64_t> drums_after_undo;
	std::vector<ic::NoteKey> after_redo;
	std::vector<int64_t> drums_after_redo;
};

inline UndoRedo undo_all_then_redo_all() {
	const int32_t depth = ne::undo_steps();
	for (int32_t i = 0; i < depth; ++i) {
		actionLogger.undo();
	}
	UndoRedo out;
	out.after_undo = ic::clip_notes();
	out.drums_after_undo = Run::drum_order();
	for (int32_t i = 0; i < depth; ++i) {
		actionLogger.redo();
	}
	out.after_redo = ic::clip_notes();
	out.drums_after_redo = Run::drum_order();
	return out;
}

} // namespace deluge::ui::test::ic_behaviour
