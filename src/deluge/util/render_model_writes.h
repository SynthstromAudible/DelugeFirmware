#pragma once

// A probe for model-record writes the render makes. The render should only read the model: the one write it may make
// until the engine's running length is apart from the model's (P5-4) is a recording take's length, and the pending
// overdub's basics copied at a launch. A note-row write is a fault that fails the scene run and the harness; a clip's
// fields stay counted, the pending overdub's basics their one known writer.
//
// Compiled in only with ALPHA_OR_BETA_VERSION (definitions.h); otherwise note_model_write() counts nothing.

import std.compat;

namespace deluge {

/// Where a model record is written.
enum class ModelWriteSite : uint8_t {
	CLIP_LENGTH,   ///< a clip record's loop length (Clip::setLoopLength)
	CLIP_BASICS,   ///< a clip record's basics copied from another (Clip::copyBasicsFrom)
	ROW_RECORD,    ///< a note-row record made (InstrumentClip::bindNoteRowStructure, a clone's rows)
	TOPOLOGY_MINT, ///< a clip id minted with its record (the Clip constructor)
	NOTE_ROW,      ///< a bound note row's notes (NoteRow::write_notes)
	CLIP_FIELDS,   ///< a clip's own fields (Clip::write_fields)
	ROW_LENGTH,    ///< an arrangement take row's own length grown at its loop end (NoteRow::grow_take_length)
	COUNT_,
};

/// @brief [task] [audio] Counts a model record write @p site makes, when the caller is on the render tier.
/// @param site The site writing.
void note_model_write(ModelWriteSite site);

/// @brief [task] The render's model writes at @p site since boot.
/// @param site The site to report.
/// @return The count.
uint32_t render_model_writes(ModelWriteSite site);

/// @brief [task] The render's writes of a note row's notes or a clip's fields since boot: a session take's writes are
///        the drain's, so the render makes none but a launch's copy of the take's basics into its pending overdub,
///        which no step holds, and an arrangement take's finish, which records no undo.
/// @return The count.
uint32_t render_record_writes();

/// @brief [task] The render's writes of a bound note row's notes since boot outside any RenderWriteProbe: each is a
///        fault, since a take's notes are the drain's (model/channel/recording_changes.h).
/// @return The count.
uint32_t render_note_row_faults();

/// @brief [task] Marks the render's note-row writes made in its lifetime as deliberate: a spec probing the counter
///        writes on the render on purpose. They count in render_model_writes(), not in render_note_row_faults().
class RenderWriteProbe {
public:
	RenderWriteProbe();
	~RenderWriteProbe();
	RenderWriteProbe(const RenderWriteProbe&) = delete;
	RenderWriteProbe& operator=(const RenderWriteProbe&) = delete;

private:
	uint32_t note_rows_at_;
};

/// @brief [task] [audio] Counts a model allocation (deluge_model_alloc) when the caller is on the render tier: a write
///        the render makes to a record a step shares takes a copy, which it must never need.
void note_model_allocation();

/// @brief [task] The model allocations the render made since boot.
/// @return The count.
uint32_t render_model_allocations();

} // namespace deluge

/// @brief [task] The render's writes of a bound note row's notes since boot (render_model_writes() at
///        ModelWriteSite::NOTE_ROW).
/// @return The count.
extern "C" uint32_t deluge_render_note_row_writes(void);

/// @brief [task] render_note_row_faults(), for the harness and the scene audit: any fails the run.
/// @return The count.
extern "C" uint32_t deluge_render_note_row_faults(void);
