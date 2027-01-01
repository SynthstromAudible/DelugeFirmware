#pragma once

// A probe for structural edits to the containers and heaps the audio render walks or edits: an insert, erase, reorder,
// relink, reallocation or heap step that runs while the render could preempt it. Every such edit must run inside an
// AudioExcludedSection (libdeluge/system.h), or on the audio tier itself; the containers call noteStructuralEdit() from
// each mutator, and an edit made outside a section is counted by container kind. The counts are what the
// container-guard gate and the golden harness's exit line report; they must stay 0.
//
// Compiled in only with ALPHA_OR_BETA_VERSION (definitions.h); otherwise noteStructuralEdit() is empty.

import std.compat;

namespace deluge {

enum class StructuralContainer : uint8_t {
	ORDERED_POS_VECTOR, ///< notes, note rows (NoteRowVector delegates to it), clip instances, record stores and parts
	CLIP_ARRAY,         ///< a song's session and arrangement-only clips
	OUTPUT_LIST,        ///< a song's output list and hibernating-instrument list
	DRUM_LIST,          ///< a kit's drum list
	RENDERING_DRUMS,    ///< a kit's drums rendering now (Kit's rendering-drums set)
	VOICES,             ///< a Sound's active voices (Sound::synth_'s voices)
	HEAP,               ///< a heap's TLSF step (src/base/alloc: malloc, free, shrink, size, reclaim guard)
	SLAB,               ///< a cluster-slab slot's claim, clear, pin, unpin or touch
	ALLOC_METADATA,     ///< MEM_GUARD's side table of live allocations (memory/alloc_metadata.cpp)
	PATCH_CABLES,       ///< a patch cable set's cables (PatchCableSet::patchCables)
	MOD_FX_RING,        ///< an owner's mod FX ring hand-over (model::projectEffects)
	GRAIN_BLOCK,        ///< an owner's granular State and ring hand-over (the same projection)
	RENDER_MEMORY,      ///< an owner's render memory given back, or the host's regions, slots or chunks changed
	STUTTER_TAPE,       ///< the song's stutter tape handed to the render or taken back (SongStutter)
	PARAM_STORE,        ///< a store the render resolves automation lanes through: a song's clip and backed-param maps,
	                    ///< a manager's cable-depth and CC lanes, and an owner's store moved into them (relocation)
	NODE_KERNEL,        ///< a compound automation-node edit: a param_edit.h kernel, or the live-record block, whose
	                    ///< node ops and the index arithmetic between them must all run in one section
	LANE_NODES,         ///< an automation lane's node vector, or the version it holds swapped
	ROW_RECORD,         ///< a note row's record or its notes, which the render reads only as published
	SETTINGS_RECORD,    ///< the song's settings record's version swapped, which the render reads only as published
	CLIP_RECORD,        ///< a clip's fields or an audio clip's record, which the render reads only as the clip's view
	                    ///< and still writes (holdsRender() until W4)
	ROW_LIST,           ///< a melodic clip's row list, which the render plays only as its clip published it
	COUNT_,
};

/// @brief [task] [audio] Record a structural edit to a container of @p kind. Counts it if the caller is neither on the
///        audio tier nor inside an AudioExcludedSection.
/// @param kind Which container kind the edit was made to.
void noteStructuralEdit(StructuralContainer kind);

/// @brief [task] Structural edits of @p kind made while the render could preempt them, since boot.
/// @param kind Which container kind to report.
/// @return The unguarded-edit count for @p kind.
uint32_t unguardedStructuralEdits(StructuralContainer kind);

/// @brief [task] Structural edits of @p kind recorded since boot, guarded or not. A harness uses it to tell that an
/// edit site ran at all, which a zero unguarded count cannot.
/// @param kind Which container kind to report.
/// @return The number of noteStructuralEdit() calls for @p kind.
uint32_t notedStructuralEdits(StructuralContainer kind);

/// @brief [task] Structural edits of @p kind the render made itself, since boot: the device's audio context or a host
/// render block. A kind only the interaction tier may edit (PARAM_STORE) must keep this at 0.
/// @param kind Which container kind to report.
/// @return The number of noteStructuralEdit() calls for @p kind made on the render tier.
uint32_t renderStructuralEdits(StructuralContainer kind);

/// @brief [task] Structural edits of @p kind made off the render with the render held off, since boot.
/// @param kind Which container kind to report.
/// @return The number of noteStructuralEdit() calls for @p kind made inside an AudioExcludedSection.
uint32_t heldStructuralEdits(StructuralContainer kind);

/// @brief Whether an edit of @p kind must hold the render off. The render reads lanes, param stores and note rows'
/// records only through what is published to it, so their edits are noted and never unguarded; it walks the rest in
/// the model. A clip's records (CLIP_RECORD) it reads only as the clip's view, but still writes on its tick (a take's
/// length and section, a launch style, an overdub's basics, an audio clip it makes): their edits hold it off until W4
/// moves those writes off the render, which then flips CLIP_RECORD here.
constexpr bool holdsRender(StructuralContainer kind) {
	return kind != StructuralContainer::LANE_NODES && kind != StructuralContainer::PARAM_STORE
	       && kind != StructuralContainer::NODE_KERNEL && kind != StructuralContainer::ROW_RECORD
	       && kind != StructuralContainer::SETTINGS_RECORD && kind != StructuralContainer::ROW_LIST;
}

/// @brief [task] [audio] Record an insert or erase at an index on an automation node vector (its LANE_NODES edit is
/// reported beside it). Counts it if the interaction tier made it outside a compound edit: the index was worked out
/// before the op, so only an edit around both keeps it good.
/// @param editDepth The model edits the caller is inside (deluge_model_edit_depth()), the op's own included.
void noteIndexedNodeEdit(int32_t editDepth);

/// @brief [task] Inserts and erases at an index on automation node vectors the interaction tier made outside a
/// compound edit, since boot.
/// @return The count.
uint32_t loneIndexedNodeEdits();

/// @brief [task] Structural edits of every kind made while the render could preempt them, since boot.
/// @return The unguarded-edit count across every container kind.
uint32_t unguardedStructuralEditsTotal();

} // namespace deluge
