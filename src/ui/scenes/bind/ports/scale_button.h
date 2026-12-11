#pragma once

/// @file
/// @brief What a clip screen's SCALE button does to the app: the held button's mode and the default root note's flash,
///        scale mode entered and left, the root taken from a row, and the user scale learned. The scene decides which
///        arm a press or release takes; the host runs that arm's body over the current instrument clip.

#include "project/clip_address.h"

#include <cstdint>
#include <optional>

namespace deluge::ui::scenes::bind {

/// @brief The SCALE button's bodies. Each acts on @p clip only while it is the current instrument clip.
class ScaleButton {
public:
	virtual ~ScaleButton() = default;
	/// @brief SCALE pressed with no other arm taking it: the UI's scale-button mode, which the sidebar's audition pads
	///        draw under, and the default root note (the song's key root) taken now and flashing on them, toggled by
	///        its timer from here on.
	virtual void hold(project::ClipAddress clip) = 0;
	/// @brief SCALE let go: the scale-button mode ended. The flash's timer runs on; the sidebar draws it only under the
	///        mode.
	virtual void release() = 0;
	/// @brief @p clip into scale mode: on the default root note, or on pad row @p y's pitch with that row kept where it
	///        is. The key is shown. A MIDI clip on the transpose channel under chromatic control refuses it with
	///        CAN'T ENTER SCALE.
	virtual void enter_scale_mode(project::ClipAddress clip, std::optional<uint8_t> y) = 0;
	/// @brief @p clip out of scale mode, its scroll kept on the root note when one is on screen.
	virtual void exit_scale_mode(project::ClipAddress clip) = 0;
	/// @brief Pad row @p y's pitch the song's root, that row kept where it is; the key shown. One undo step.
	virtual void root_from_row(project::ClipAddress clip, uint8_t y) = 0;
	/// @brief The song's scale learned from the notes of the clips in scale mode, @p clip put in scale mode first when
	///        it is out of it; "USER" shown. One undo step.
	virtual void learn_user_scale(project::ClipAddress clip) = 0;
};

} // namespace deluge::ui::scenes::bind
