#pragma once

/// @file
/// @brief The clip-screen edits a scene asks for: scale mode, the key, the instrument, a new kit row, the knobs' reach
///        and the keyboard's state. Named as the model's gestures; the host applies each as legacy's clip screens do,
///        until the P5 Edits for kit rows (P5-2), note editing (P5-3) and devices (P5-5) take them over.

#include "music/preset_scales.h"
#include "project/clip_address.h"
#include "project/keyboard_state.h"
#include "project/track_kind.h"

#include <cstdint>
#include <optional>

namespace deluge::ui::scenes::bind {

/// @brief Applies a scene's clip-screen edits. The app applies each; a spec records them.
class ClipEdits {
public:
	virtual ~ClipEdits() = default;
	/// @brief Put @p clip in scale mode on @p root (the song's root when none), its rows moved onto the scale and its
	///        scroll kept on the same notes: one undo step.
	virtual bool enter_scale_mode(project::ClipAddress clip, std::optional<int8_t> root) = 0;
	/// @brief Take @p clip out of scale mode, its scroll kept on the same notes.
	virtual bool exit_scale_mode(project::ClipAddress clip) = 0;
	/// @brief Move the song's key to @p root, @p clip's scroll kept on the same notes: one undo step.
	virtual bool change_root_note(project::ClipAddress clip, int8_t root) = 0;
	/// @brief Cycle the song's scale to the next: one undo step.
	virtual bool cycle_scale() = 0;
	/// @brief Set the song's scale to @p scale, with the scale's name in a popup (legacy's `setScale`): one undo step.
	virtual bool set_scale(music::Scale scale) = 0;
	/// @brief The instrument button for @p kind on @p clip, as the keyboard's: with SHIFT held a new instrument (an FM
	///        synth with MOD7 held), otherwise the clip's instrument changed to @p kind. A synth or kit completes
	///        later, when the preset acquirer lands it; the keyboard's layout is refreshed then.
	virtual bool change_device(project::ClipAddress clip, project::TrackKind kind) = 0;
	/// @brief Start a new kit row on @p clip from its selected drum: the drum creator (the caller ends its audition
	///        first).
	virtual bool add_kit_row(project::ClipAddress clip) = 0;
	/// @brief Whether @p clip's knobs reach its whole kit rather than its selected drum.
	virtual void set_affect_entire(project::ClipAddress clip, bool on) = 0;
	/// @brief Mark @p clip as shown on the keyboard (saved with the song: a reload opens it there).
	virtual void set_on_keyboard(project::ClipAddress clip, bool on) = 0;
	/// @brief Whether @p clip's own view is its automation view (CLIP on the keyboard toggles it).
	virtual void set_on_automation(project::ClipAddress clip, bool on) = 0;
	/// @brief Move @p clip's colours along the hue wheel by @p offset (SHIFT + a vertical turn); no undo step, as
	/// legacy.
	virtual void shift_colour(project::ClipAddress clip, int32_t offset) = 0;
	/// @brief Keep @p state as @p clip's keyboard state. Saved with the clip; no undo step.
	virtual void set_keyboard_state(project::ClipAddress clip, const project::KeyboardState& state) = 0;
};

} // namespace deluge::ui::scenes::bind
