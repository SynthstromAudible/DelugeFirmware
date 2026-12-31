#pragma once

/// @file
/// @brief The current instrument clip's output, as a clip screen changes it: a new blank instrument, a change of type,
///        and the clip made the active one on its output.

#include "definitions_cxx.hpp"
#include "storage/preset_acquisition.h"

class InstrumentClip;

namespace deluge::ports {

/// @brief Ask the preset acquirer for a new blank instrument of @p type for the current clip: naming a free slot reads
///        the card, so the instrument is made when the acquisition lands (`create_new_instrument`).
///
/// The current clip is read once, here, and the request carries it: the clip current when the acquisition lands may
/// not be the one the gesture was made on, and the acquirer skips the completion once that clip's output is gone.
/// @param type SYNTH or KIT.
/// @param is_dx Whether the new synth is FM (DX7); ignored for KIT.
/// @param consumer The completion that runs when the acquisition lands.
/// @return False when a clip with notes would change to or from a kit, which is refused before any card access;
///         true once dispatched.
bool begin_new_instrument(OutputType type, bool is_dx, storage::PresetConsumer consumer);

/// @brief The new blank instrument on @p clip, once the acquisition found it a slot name: the whole track replaced, or
///        the clip alone moved to the new instrument's track, as one undo step. An FM synth opens the DX7 menu.
/// @param clip The clip the gesture was made on (`begin_new_instrument`'s request).
/// @param type SYNTH or KIT.
/// @param is_dx Whether the new synth is FM; ignored for KIT.
/// @param acquired The free slot name the acquisition's walk found, or why there is none.
/// @return The clip now in @p clip's place, on the new instrument (a copy when a kit on either side swapped it); null
///         when no instrument was made, which a popup says.
InstrumentClip* create_new_instrument(InstrumentClip* clip, OutputType type, bool is_dx,
                                      const storage::AcquireResult& acquired);

/// @brief Change the current clip's output to @p type.
/// @param consumer The completion that runs once the swap, if any, is done.
/// @return Whether the gesture was taken: for SYNTH and KIT that it was dispatched, not that it is done.
bool change_output_type(OutputType type, storage::PresetConsumer consumer = storage::PresetConsumer::ClipChangeType);

/// @brief Make the current clip the active one on its output, when playback leaves that output free.
/// @return Whether the current clip is now active on its output.
bool make_current_clip_active();

} // namespace deluge::ports
