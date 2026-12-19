#pragma once

/// @file
/// @brief What a session clip's and a section's pads ask of the session playback: launch, stop, solo, record-arm,
///        sections and their repeats. Every launch carries the button press's latency, as legacy's pads do. An
///        arrangement row's status pad asks the same of its track: mute, solo and record-arm in the arrangement.

#include "project/clip_address.h"
#include "project/launch_style.h"
#include "project/topology/ids.h"

import std.compat;

namespace deluge::ui::scenes::bind {

/// @brief The session's launch actions. The app runs them on the session playback mode; a spec records them.
class LaunchActions {
public:
	virtual ~LaunchActions() = default;
	/// @brief Launch or stop @p clip at the next launch point, or at once when @p immediate.
	virtual void toggle(project::ClipAddress clip, bool immediate) = 0;
	/// @brief Start or stop @p clip soloing, at once when @p immediate.
	virtual void solo(project::ClipAddress clip, bool immediate) = 0;
	/// @brief Flip @p clip's record arm, as a status pad does with RECORD held.
	virtual void toggle_record_arm(project::ClipAddress clip) = 0;
	/// @brief A status pad pressed in the record-arming view: arm @p clip, or for an armed audio clip whose overdubs
	///        do not clone its track yet, make them clone it, or else disarm it.
	/// @return Whether the arming changed (the greyout follows it); false when only the cloning did.
	virtual bool arming_view_press(project::ClipAddress clip) = 0;
	/// @brief Arm @p section to launch.
	virtual void arm_section(uint8_t section) = 0;
	/// @brief Launch @p section, at once when @p immediate (the grid's section column).
	virtual void start_section(uint8_t section, bool immediate) = 0;
	/// @brief Move @p clip to the next section in use, or the first unused one after the last in use.
	/// @return False, moving nothing, while the song records to the arrangement.
	virtual bool cycle_clip_section(project::ClipAddress clip) = 0;
	/// @brief Set @p section's repeats, clamped to legacy's -2 to 9999.
	virtual void set_section_repeats(uint8_t section, int32_t repeats) = 0;
	/// @brief A SELECT turn with nothing held while the session plays: with a launch queued, change its repeats till
	///        launch (1 to 9999); otherwise a positive turn arms the next section.
	virtual void next_section_command(int8_t offset) = 0;
	/// @brief Cancel every arming and scheduled launch, as SELECT does while a launch is queued.
	virtual void cancel_arming() = 0;
	/// @brief Set @p clip's launch style (Clip Mode's cursor).
	virtual void set_launch_style(project::ClipAddress clip, project::LaunchStyle style) = 0;
	/// @brief The grid's loop pads: loop the song's recording, or loop it layering (the community setting's pads).
	virtual void loop_command(bool layering) = 0;
	/// @brief @p clip no longer armed to launch or stop (the grid's empty pad stopping its track).
	virtual void disarm(project::ClipAddress clip) = 0;
	/// @brief Hand playback from the arrangement to the session, as a sidebar pad does while the arrangement plays.
	virtual void switch_to_session() = 0;
	/// @brief @p track's arrangement mute toggled; a soloing track stops soloing instead. While the arrangement plays,
	///        the track's clips stop or resume with it.
	virtual void mute_in_arrangement(project::TrackId track) = 0;
	/// @brief @p track's arrangement solo toggled. While the arrangement plays, the tracks the solo silences or lets
	///        back stop or resume.
	virtual void solo_in_arrangement(project::TrackId track) = 0;
	/// @brief @p track's record arm toggled.
	virtual void arm_track(project::TrackId track) = 0;
};

} // namespace deluge::ui::scenes::bind
