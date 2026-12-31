#pragma once

/// @file
/// @brief The host's half of a root view's steps (`RootScene`'s `root_*`): what each view's focus and frames do to
///        the state the host still keeps for it — the knobs' focus, the LEDs the host draws, the song's persistent
///        view, the compressor's LEDs and the VU meter.

namespace deluge::ui::scenes::bind {

/// @brief What the root views' steps ask of the host.
class RootSteps {
public:
	virtual ~RootSteps() = default;

	/// @name The session
	/// @{
	/// @brief Its focus came back: the greyout skips its fade over arrangement playback, the knobs go back to the song
	///        unless a clip is held (@p clip_held), CROSS-SCREEN, SCALE and BACK go out, and the song is no longer
	///        inside an arrangement instance.
	virtual void session_focus(bool clip_held) = 0;
	/// @brief A frame: the compressor's LEDs, the VU meter, and the screen again when the tempo it shows moved.
	virtual void session_frame() = 0;
	/// @}

	/// @name The arranger
	/// @{
	/// @brief Its focus came back: the automation view's arranger context over, the knobs on the song unless an
	///        instance is held (@p instance_held), BACK, SCALE and KEYBOARD out, and the song played from the
	///        arrangement.
	virtual void arranger_focus(bool instance_held) = 0;
	/// @brief A frame begins: after a whole-screen render of the song's screen (@p song_screen_rendered) the screen
	///        again if the tempo moved from the one it showed; the compressor's LEDs and the VU meter.
	virtual void arranger_frame_begin(bool song_screen_rendered) = 0;
	/// @brief A frame ends: the screen again once the tempo moved by more than half a beat a minute from the one shown,
	///        only while the arranger is the current UI, no instance held alone (@p holding_instance_alone) and no
	///        permanent popup up (`SessionView::displayPotentialTempoChange`).
	virtual void arranger_tempo_readout(bool holding_instance_alone) = 0;
	/// @}

	/// @brief The keyboard's focus came back: the knobs on its clip, and a MIDI-transpose clip out of scale mode.
	virtual void keyboard_focus() = 0;

	/// @brief The audio clip view's focus came back: the clip off the automation view, TRIPLETS out, the knobs on the
	///        clip.
	virtual void audio_clip_focus() = 0;
};

} // namespace deluge::ui::scenes::bind
