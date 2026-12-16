#pragma once

/// @file
/// @brief `DocumentJob` -- what one staged document save writes, and what writing it does to the model.
///
/// A save is a request (the file, its folder and name, whether it may overwrite) plus a job. The job names its kind and
/// what it saves; the four steps below are that kind's: build the document, check the save may go ahead, give the
/// saved object its new name once the document is on the card, and the bytes the read-back checks the document ends
/// with.

#include "base/notify/outcome.h"
#include "definitions_cxx.hpp"
#include "model/preset_rebase.h" // save::WrittenValues
#include "storage/save_dispatch.h"

#include <cstdint>
#include <optional>

class Clip;
class Instrument;
class ParamManagerForTimeline;
class SoundDrum;

namespace deluge::storage::save {

/// @brief Which document a staged save writes.
enum class DocumentKind : uint8_t {
	InstrumentPreset, ///< the instrument's preset: a synth, a kit or a MIDI preset
	KitRow,           ///< a kit row's sound, as a synth preset
	Pattern,          ///< the clip's notes: the whole clip or kit, or the selected drum's row alone
	MidiDevice,       ///< a MIDI track's device definition; the track is linked to the file once it is written
};

/// @brief One staged save's document.
struct DocumentJob {
	DocumentKind kind = DocumentKind::InstrumentPreset;
	OutputType output_type = OutputType::NONE; ///< InstrumentPreset, KitRow: the slot's type
	Instrument* instrument = nullptr;          ///< InstrumentPreset, MidiDevice: what is saved
	Clip* clip = nullptr;                      ///< InstrumentPreset: the clip whose settings the preset carries
	SoundDrum* drum = nullptr;                 ///< KitRow: what is saved
	ParamManagerForTimeline* params = nullptr; ///< KitRow: the row's params
	bool selected_drum_only = false;           ///< Pattern: the selected drum's row alone, not the whole clip
	/// InstrumentPreset, KitRow: what serialize() wrote of each owner, which after_write() makes its baselines.
	std::optional<deluge::save::WrittenValues> written;
};

/// @return The kind of document a job of @p kind saves, as its outcomes name it.
[[nodiscard]] constexpr deluge::base::notify::Document document_of(DocumentKind kind) {
	switch (kind) {
	case DocumentKind::Pattern:
		return deluge::base::notify::Document::Pattern;
	case DocumentKind::MidiDevice:
		return deluge::base::notify::Document::MidiDevice;
	case DocumentKind::InstrumentPreset:
	case DocumentKind::KitRow:
		return deluge::base::notify::Document::Instrument;
	}
	return deluge::base::notify::Document::Instrument;
}

/// @brief Build @p job's document in the shared serialiser, which is in memory mode with the prolog written.
/// @return False when there is nothing to write.
[[nodiscard]] bool serialize(DocumentJob& job);

/// @brief Check @p job may be saved as @p request asks, before anything is built; shows why not.
/// @return False to refuse.
[[nodiscard]] bool before_write(const DocumentJob& job, const deluge::storage::SaveRequest& request);

/// @brief What @p job's written document does to the model: the saved object takes its new name and folder.
void after_write(const DocumentJob& job, const deluge::storage::SaveRequest& request);

/// @return The bytes @p job's document must end with, or null for no read-back.
[[nodiscard]] const char* verify_tail(const DocumentJob& job);

} // namespace deluge::storage::save
