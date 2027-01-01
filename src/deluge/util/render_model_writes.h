#pragma once

// A probe for model-record writes the render makes. The render should only read the model: the one write it may make
// until the engine's running length is apart from the model's (P5-4) is a recording take's length, and the pending
// overdub's basics copied at a launch. A note-row write is a fault that fails the scene run and the harness; a clip's
// fields stay counted, the pending overdub's basics their one known writer.
//
// Compiled in only with ALPHA_OR_BETA_VERSION (definitions.h); otherwise note_model_write() counts nothing.

#include "definitions.h"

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
	ROW_LENGTH, ///< a note row's own length (a fault: a take row grows its playback length, NoteRow::extend_playback)
	COUNT_,
};

/// @brief [task] [audio] Counts a model record write @p site makes, when the caller is on the render tier.
/// @param site The site writing.
void note_model_write(ModelWriteSite site);

/// @brief [task] The render's model writes at @p site since boot.
/// @param site The site to report.
/// @return The count.
uint32_t render_model_writes(ModelWriteSite site);

/// @brief [task] The render's writes of a note row's notes or a clip's fields since boot: a take's writes are the
///        drain's, so the render makes none but a launch's copy of the take's basics into its pending overdub, which
///        no step holds.
/// @return The count.
uint32_t render_record_writes();

/// @brief [task] The render's writes of a bound note row's notes or length since boot outside any RenderWriteProbe:
///        each is a fault, since a take's notes are the drain's (model/channel/recording_changes.h) and its rows' grown
///        lengths the render's own until the drain lands them.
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

/// @brief [task] [audio] Notes a read of a note row's model record, faulted when the caller is on the render tier: the
///        render reads a row only as its clip published it (model/note/row_publication.h). Outside a RenderReadProbe
///        the fault runs the row-read hook, and an ALPHA_OR_BETA_VERSION device image fails on it (E485); every image
///        reads the published row instead.
/// @return Whether the read is a fault, so the caller reads the published row instead (none where its clip has
///         published none); a read probed for the model reads the model.
[[nodiscard]] bool note_row_record_read();

/// @brief [task] The render's reads of a note row's model record since boot outside any RenderReadProbe: each is a
///        fault.
/// @return The count.
uint32_t render_row_read_faults();

/// @brief [task] [audio] Notes the render reaching into a clip's row list in the model for a clip whose render no
///        longer walks it (players::render_walks_rows()): a fault outside a RenderReadProbe, which every image counts
///        (none fails on it); the caller finds no row.
void render_row_list_read() noexcept;

/// @brief [audio] While one lives, the render plays a clip's rows from their players: a read of a model row's record
///        (NoteRow::heard()) is a reach into the clip's row list (render_row_list_read()).
class RowListOffLimits {
public:
	RowListOffLimits() noexcept;
	~RowListOffLimits();
	RowListOffLimits(const RowListOffLimits&) = delete;
	RowListOffLimits& operator=(const RowListOffLimits&) = delete;
};

/// @return [audio] Whether a RowListOffLimits lives.
[[nodiscard]] bool row_list_off_limits() noexcept;

/// @brief [task] The render's faulted reaches into a clip's row list since boot.
/// @return The count.
uint32_t render_row_list_read_faults() noexcept;

/// @brief [task] The render's reaches into a clip's row list since boot, probed ones included.
/// @return The count.
uint32_t render_row_list_reads() noexcept;

/// @brief [task] Has @p hook run at each render read of a note row's record outside a RenderReadProbe (the scene audit
///        notes its site); null for none.
void set_row_read_hook(void (*hook)()) noexcept;

/// @brief [task] [audio] Notes a read of the song's settings record, faulted when the caller is on the render tier: the
///        render reads the settings only as the song published them (model/song/settings_publication.h). Outside a
///        RenderReadProbe the fault runs the settings-read hook, and an ALPHA_OR_BETA_VERSION device image fails on it
///        (E492); every image reads the published settings instead.
/// @return Whether the read is a fault, so the caller reads the published settings instead (the record where the song
///         has published none); a read probed for the model reads the model.
[[nodiscard]] bool note_settings_record_read();

/// @brief [task] The render's reads of the song's settings record since boot outside any RenderReadProbe: each is a
///        fault.
/// @return The count.
uint32_t render_settings_read_faults();

/// @brief [task] The render's reads of the song's settings record since boot, probed ones included.
/// @return The count.
uint32_t render_settings_reads();

/// @brief [task] Has @p hook run at each render read of the song's settings record outside a RenderReadProbe (the
///        scene audit notes its site); null for none.
void set_settings_read_hook(void (*hook)()) noexcept;

/// @brief [task] Marks the render's row-record and settings-record reads made in its lifetime as deliberate: a check
///        holding the render's tables to the model, or a spec probing the fault. They count in render_row_reads()
///        (render_settings_reads()), not in render_row_read_faults() (render_settings_read_faults()), and run no hook;
///        a reach into a row list counts in render_row_list_reads(), not in render_row_list_read_faults().
class RenderReadProbe {
public:
	/// What a probed read reads.
	enum class Reads : uint8_t {
		Model,     ///< the model's record, as a check holding the render to the model needs
		Published, ///< what a faulted read reads: the published row, or the published settings
	};
	explicit RenderReadProbe(Reads reads = Reads::Model);
	~RenderReadProbe();
	RenderReadProbe(const RenderReadProbe&) = delete;
	RenderReadProbe& operator=(const RenderReadProbe&) = delete;

private:
	Reads reads_;
};

/// @brief [task] The render's reads of a note row's record since boot, probed ones included.
/// @return The count.
uint32_t render_row_reads();

#ifdef DELUGE_HOST
/// @brief [task] The render's reads of an output's or a drum's plays (Output::played(), Drum::played()) before anything
///        set them: a track the render reached before its seed or any table naming it. The scene audit gates it at 0.
/// @return The count.
uint32_t render_plays_unseeded() noexcept;
#endif

/// @brief [task] [audio] Counts a model allocation (deluge_model_alloc) when the caller is on the render tier: a write
///        the render makes to a record a step shares takes a copy, which it must never need.
void note_model_allocation();

/// @brief [task] The model allocations the render made since boot.
/// @return The count.
uint32_t render_model_allocations();

/// The render's reads of the model that later waves move onto what is published (W2: clip views; W3: the track
/// table's outputs and clip lists), since boot: their starting figures, which those waves gate at zero.
struct RenderReads {
	uint32_t clip_fields; ///< reads of a clip's own fields or an audio clip's record (Clip::fields, AudioClip::doc)
	uint32_t clip_lists;  ///< accesses of a song's clip list: each size, empty, operator[] or begin of a ClipArray
	uint32_t outputs;     ///< reads of the output list's head (bridge::OutputHead): one per walk
};

namespace detail {
void clip_fields_record_read() noexcept;
void count_clip_list_read() noexcept;
void count_output_list_read() noexcept;
} // namespace detail

/// @brief [render] [interaction] Notes a read of a clip's fields or an audio clip's record (Clip::fields(),
///        AudioClip::doc()). On the render tier it is counted, and outside a RenderReadProbe it is a fault, running the
///        clip-field hook: the render reads a clip's view (W2). The harnesses gate it on the host, and an
///        ALPHA_OR_BETA_VERSION device image fails on it (E495). A release image makes no call.
inline void note_clip_fields_record_read() noexcept {
#if defined(DELUGE_HOST) || ALPHA_OR_BETA_VERSION
	detail::clip_fields_record_read();
#endif
}

/// @brief [task] The render's reads of a clip's fields or an audio clip's record since boot outside any
///        RenderReadProbe: each is a fault.
/// @return The count.
uint32_t render_clip_field_read_faults() noexcept;

/// @brief [task] Has @p hook run at each render read of a clip's fields or record outside a RenderReadProbe (the
///        scene audit notes its site); null for none.
/// @return The hook it replaces, for a spec of the fault itself to put back.
void (*set_clip_field_read_hook(void (*hook)()) noexcept)();

/// @brief [task] Takes @p faults off render_clip_field_read_faults(): faults a spec of the fault itself made on
///        purpose, which no audit then judges.
void excuse_clip_field_read_faults(uint32_t faults) noexcept;

/// @brief [render] [interaction] Counts an access of a clip list when the caller is on the render tier (the host only).
inline void note_clip_list_read() noexcept {
#ifdef DELUGE_HOST
	detail::count_clip_list_read();
#endif
}

/// @brief [render] [interaction] Counts a read of the output list's head when the caller is on the render tier (the
///        host only).
inline void note_output_list_read() noexcept {
#ifdef DELUGE_HOST
	detail::count_output_list_read();
#endif
}

/// @brief [task] The render's counted reads since boot: zero on the device, which counts none.
[[nodiscard]] RenderReads render_reads() noexcept;

} // namespace deluge

/// @brief [task] The render's writes of a bound note row's notes since boot (render_model_writes() at
///        ModelWriteSite::NOTE_ROW).
/// @return The count.
extern "C" uint32_t deluge_render_note_row_writes(void);

/// @brief [task] render_row_read_faults(), for the harness and the scene audit: any fails the run.
/// @return The count.
extern "C" uint32_t deluge_render_row_read_faults(void);

/// @brief [task] render_row_list_read_faults(), for the harness and the scene audit: any fails the run.
/// @return The count.
extern "C" uint32_t deluge_render_row_list_read_faults(void);

/// @brief [task] render_reads().clip_fields, for the harness: reported, not judged.
extern "C" uint32_t deluge_render_clip_field_reads(void);

/// @brief [task] render_clip_field_read_faults(), for the harness and the scene audit.
/// @return The count.
extern "C" uint32_t deluge_render_clip_field_read_faults(void);

/// @brief [task] render_reads().clip_lists, for the harness: reported, not judged.
extern "C" uint32_t deluge_render_clip_list_reads(void);

/// @brief [task] render_reads().outputs, for the harness: reported, not judged.
extern "C" uint32_t deluge_render_output_list_reads(void);

/// @brief [task] render_settings_read_faults(), for the harness and the scene audit: any fails the run.
/// @return The count.
extern "C" uint32_t deluge_render_settings_read_faults(void);
#ifdef DELUGE_HOST
/// @brief [task] render_plays_unseeded(), for the harness: any fails the run.
/// @return The count.
extern "C" uint32_t deluge_render_plays_unseeded(void);
#endif

/// @brief [task] render_note_row_faults(), for the harness and the scene audit: any fails the run.
/// @return The count.
extern "C" uint32_t deluge_render_note_row_faults(void);
