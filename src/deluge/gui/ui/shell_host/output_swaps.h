#pragma once

/// @file
/// @brief The clip's track swaps: navigating a clip's presets or audio outputs, and changing its track's type, with the
///        output name, the popups and the knobs each one updates.

#include "definitions_cxx.hpp"
#include "project/next_free_channel.h"
#include "storage/preset_acquisition.h"

#include <cstdint>

class AudioClip;
class Output;
class Instrument;
class InstrumentClip;
class ModelStackWithTimelineCounter;

namespace deluge::gui::shell_host {

/// @brief Moves @p clip to the next audio output @p offset away that it may join, and shows the output's name.
/// @param do_blink Whether the name blinks.
void navigate_audio_outputs(int32_t offset, ::AudioClip& clip, bool do_blink = false);

/// @brief Moves @p clip to the next preset @p offset away: a MIDI or CV track to its next free channel at once, a synth
///        or kit once the preset acquisition lands. Clears the undo log.
/// @param do_blink Whether the output name blinks.
void navigate_presets_for_clip(int32_t offset, ::InstrumentClip& clip, bool do_blink = false);

/// @brief navigate_presets_for_clip's completion: inline for MIDI and CV with @p acquired null, from the acquisition
///        for a synth or kit.
/// @param acquired A synth's or kit's acquired preset; null for MIDI and CV.
void complete_navigate_presets_for_clip(int32_t offset, ::InstrumentClip& clip, bool do_blink,
                                        const storage::AcquireResult* acquired = nullptr);

/// @brief Changes @p clip's track to @p type: MIDI and CV at once, a synth or kit once the preset acquisition lands.
///        A change to or from a kit needs the clip and its track empty.
/// @param consumer Whose completion runs once the swap lands; see complete_change_output_type_for.
/// @return Whether the gesture was taken: for a synth or kit that it was dispatched, not that the swap is done.
bool change_output_type(OutputType type, ::InstrumentClip& clip, bool do_blink, storage::PresetConsumer consumer);

/// @brief The swap change_output_type runs, with the knobs and the output name and no caller's tail.
/// @param acquired A synth's or kit's acquired preset; null for MIDI and CV.
/// @return Whether the clip changed track.
bool complete_change_output_type(OutputType type, ::InstrumentClip& clip, bool do_blink,
                                 const storage::AcquireResult* acquired = nullptr);

/// @brief The swap, then @p consumer's own tail: the clip screen's LEDs and redraw, the keyboard's layout, or the
///        session rows' repaint. Both arms of change_output_type end here, so a tail runs once.
/// @return Whether the clip changed track.
bool complete_change_output_type_for(storage::PresetConsumer consumer, OutputType type, ::InstrumentClip& clip,
                                     bool do_blink, const storage::AcquireResult* acquired = nullptr);

/// @brief @p output's channel and suffix: a MIDI track's both, a CV track's channel, nothing for any other.
[[nodiscard]] project::Channel channel_of(const ::Output& output);

/// @brief Tells the clip on @p stack it now plays on @p instrument, and puts the knobs and the keyboard on it.
void instrument_changed(::ModelStackWithTimelineCounter* stack, ::Instrument* instrument);

} // namespace deluge::gui::shell_host
