#pragma once

/// @file
/// @brief A param element (`soundParams`, `defaultParams`, `kitParams`, `songParams`, an audio clip's `params`, a MIDI
/// clip's `midiParams`, `expressionData`) read into a store, with the names its owner's plugin publishes.

#include "arp/params.h"
#include "project/controller_mapping.h" // CodecPlugins
#include "project/param_automation.h"
#include "serialization/firmware_version.h"
#include "serialization/value.h"

#include <cstdint>
#include <optional>

namespace deluge::project {

/// @brief What a param element is read as: its plugin's naming, the arp its arp attributes belong to, the automation
/// bound in ticks, and the plugins (for a sound's cable depths).
struct ParamRead {
	const plugin::ParamNaming* naming{nullptr}; ///< null: no engine params (a MIDI or CV clip's store)
	std::optional<arp::Owner> arp;              ///< none: the element's arp attributes are dropped
	int32_t up_to{0};
	const CodecPlugins* plugins{nullptr};
};

/// @brief A store holding every param @p read names, each at its start: an engine param at its row's default, an arp
/// param at the arp's default for its owner.
/// @param read What the store is read as.
/// @return The store.
[[nodiscard]] DocParamManager new_store(const ParamRead& read);

/// @brief Read @p element's params into @p store: each attribute, or attribute of a group element, the naming names;
/// the arp's attributes when the read has an arp; a sound's `patchCables` as its cables' depths. Other keys are passed
/// over.
/// @param element The param element.
/// @param read    What it is read as.
/// @param store   The store, as new_store made it; read into.
void decode_params(const serialization::Value& element, const ParamRead& read, DocParamManager& store);

/// @brief Read the MPE dimensions of a clip's or note row's @p element into @p store: its `expressionData` child, and
/// with @p flat_too the older flat attributes of the clip itself. The store's expression lanes are made at the first.
/// @param element  The clip's or row's element.
/// @param up_to    The automation bound in ticks.
/// @param flat_too Whether the element's own flat names count (a clip's do; a row's do not).
/// @param store    Read into.
void decode_expression(const serialization::Value& element, int32_t up_to, bool flat_too, DocParamManager& store);

/// @brief Read a MIDI clip's `midiParams` into @p store, as the firmware's reader does: each `<param>`'s CC lane
/// (its `value` read once its `cc` names it); an older file's `bend` and `aftertouch` into expression X and Z, X's
/// nodes made to interpolate again and Z's values moved to the channel-pressure range; a community < 1.1 file's CC 1
/// into expression Y. A CC outside 0..119, or `none`, has no lane.
/// @param midiParams  The `midiParams` element.
/// @param firmware    The firmware that wrote the file.
/// @param loop_length The clip's loop length (also the automation bound).
/// @param store       Read into.
void decode_midi_params(const serialization::Value& midiParams, const FirmwareVersion& firmware, int32_t loop_length,
                        DocParamManager& store);

} // namespace deluge::project
