#pragma once
/// @file
/// @brief One entry for a note played live, from a pad or from MIDI input: it sounds the note on the instrument and,
///        while the song records, records it into the clip.
///
/// MIDI input (`MelodicInstrument::receivedNote`, `Kit::receivedNoteForDrum`) and the keyboard's pads used to carry
/// their own copies of this; both call it now. The entry is the note and only the note: what a caller shows or selects
/// around it (incoming-note highlights, the selected drum, the note editor's MPE, UI modes, popups) stays with the
/// caller.
///
/// Recording follows MIDI input's rules: the clip records when it is armed and active in the song; recording the
/// arrangement records into the arrangement-only clip (cloned first); during the count-in, or just before a linear
/// recording launches, the note is kept as an early note for the recording's first tick.

#include "definitions_cxx.hpp"

#include <array>
#include <cstdint>

class Drum;
class Kit;
class MelodicInstrument;
class ModelStackWithTimelineCounter;

namespace deluge::model::live_note {

/// @brief A live note-on.
struct NoteOn {
	int32_t velocity = 0;
	/// The note's expression values at its start (zero for a pad).
	std::array<int16_t, kNumExpressionDimensions> mpe{};
	/// Whether the expression values are recorded with the note (MPE input's are; a pad's and plain MIDI's are not).
	bool record_mpe = false;
	/// The MIDI channel it came on, for the instrument's per-channel state; `MIDI_CHANNEL_NONE` for a pad.
	int32_t midi_channel = MIDI_CHANNEL_NONE;
	/// Whether it arrives in the count-in's last moment (`UI_MODE_RECORD_COUNT_IN`, which lets notes through only
	/// then), so a recorded note is kept as the recording's first. The caller reads the UI mode; the model does not.
	bool in_count_in = false;
};

/// @brief Sound @p note on @p instrument, and record it while the song records.
/// @param stack  The song and the instrument's active clip (or no clip), as MIDI input builds it; recording may
///               re-point it at the clip's arrangement clone.
/// @param record Whether to record the note into the stack's clip (`shouldRecordNotes`): false for a note that only
///               sounds, such as a pad on a clip that is not its instrument's active one.
/// @return False if the note did not sound: its row is playing its sequence.
bool melodic_on(ModelStackWithTimelineCounter& stack, MelodicInstrument& instrument, int32_t note, const NoteOn& on,
                bool record);
/// @brief End @p note on @p instrument, recording its end as `melodic_on` would have recorded its start. Ends the
///        sound even if the instrument has no record of it, so nothing is left stuck.
void melodic_off(ModelStackWithTimelineCounter& stack, MelodicInstrument& instrument, int32_t note, int32_t velocity,
                 bool record);
/// @brief Sound @p drum of @p kit, and record it while the song records.
/// @return False if the drum did not sound: its row is playing its sequence, or the clip has no row for it.
bool drum_on(ModelStackWithTimelineCounter& stack, Kit& kit, Drum& drum, const NoteOn& on, bool record);
/// @brief End @p drum of @p kit, recording its end as `drum_on` would have recorded its start. Ends the sound even if
///        the drum is not marked auditioned, so two note-ons never leave one stuck.
void drum_off(ModelStackWithTimelineCounter& stack, Kit& kit, Drum& drum, int32_t velocity, bool record);

} // namespace deluge::model::live_note
