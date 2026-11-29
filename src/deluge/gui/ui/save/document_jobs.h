#pragma once

/// @file
/// @brief `DocumentJob` -- what one staged document save writes, and what writing it does to the model.
///
/// A save is a request (the file, its folder and name, whether it may overwrite) plus a job. The job names its kind and
/// what it saves; the four steps below are that kind's: build the document, check the save may go ahead, give the
/// saved object its new name once the document is on the card, and the bytes the read-back checks the document ends
/// with.

#include "definitions_cxx.hpp"
#include "storage/save_dispatch.h"

#include <cstdint>

class Clip;
class Instrument;
class ParamManagerForTimeline;
class SaveUI;
class SoundDrum;

namespace deluge::gui::save {

/// @brief Which document a staged save writes.
enum class DocumentKind : uint8_t {
	InstrumentPreset, ///< the instrument's preset: a synth, a kit or a MIDI preset
	KitRow,           ///< a kit row's sound, as a synth preset
	Legacy,           ///< a legacy save screen's own document (a pattern, a MIDI device definition)
};

/// @brief One staged save's document.
struct DocumentJob {
	DocumentKind kind = DocumentKind::Legacy;
	OutputType output_type = OutputType::NONE; ///< InstrumentPreset, KitRow: the slot's type
	Instrument* instrument = nullptr;          ///< InstrumentPreset: what is saved
	Clip* clip = nullptr;                      ///< InstrumentPreset: the clip whose settings the preset carries
	SoundDrum* drum = nullptr;                 ///< KitRow: what is saved
	ParamManagerForTimeline* params = nullptr; ///< KitRow: the row's params
	SaveUI* legacy = nullptr;                  ///< Legacy: the screen whose document it is
};

/// @brief Build @p job's document in the shared serialiser, which is in memory mode with the prolog written.
/// @return False when there is nothing to write.
[[nodiscard]] bool serialize(const DocumentJob& job);

/// @brief Check @p job may be saved as @p request asks, before anything is built; shows why not.
/// @return False to refuse.
[[nodiscard]] bool before_write(const DocumentJob& job, const deluge::storage::SaveRequest& request);

/// @brief What @p job's written document does to the model: the saved object takes its new name and folder.
void after_write(const DocumentJob& job, const deluge::storage::SaveRequest& request);

/// @return The bytes @p job's document must end with, or null for no read-back.
[[nodiscard]] const char* verify_tail(const DocumentJob& job);

} // namespace deluge::gui::save
