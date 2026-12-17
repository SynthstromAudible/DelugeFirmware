#pragma once

/// @file
/// @brief A param element (`soundParams`, `defaultParams`, `kitParams`, `songParams`, an audio clip's `params`, a MIDI
/// clip's `midiParams`, `expressionData`) read into a store, with the names its owner's plugin publishes.

#include "arp/params.h"
#include "plugin/types/param.h"
#include "plugin/types/param_naming.h"
#include "project/automation_codec.h"
#include "project/baseline_names.h"
#include "project/baselines.h"
#include "project/controller_mapping.h" // CodecPlugins
#include "project/param_automation.h"
#include "serialization/firmware_version.h"
#include "serialization/value.h"

#include <cstdint>
#include <expected>
#include <optional>
#include <string_view>
#include <vector>

namespace deluge::project {

/// @brief What a param element is read as.
struct ParamRead {
	/// The plugin whose names the element's engine params have; null: none (a MIDI or CV clip's store).
	const plugin::ParamNaming* naming{nullptr};
	/// The arp the element's arp attributes belong to; none: they are dropped.
	std::optional<arp::Owner> arp;
	/// The automation bound in ticks: no node at or past it is read (0: none at all).
	int32_t up_to{0};
	/// The plugins, whose instrument codec reads a sound's cable depths; null: its cables are passed over.
	const CodecPlugins* plugins{nullptr};
};

/// @brief A store holding every param @p read names, each at its start: an engine param at its row's default, an arp
/// param at the arp's default for its owner.
/// @param read What the store is read as.
/// @return The store.
[[nodiscard]] DocParamManager new_store(const ParamRead& read);

/// @brief Read @p element's params into @p store: each attribute, or attribute of a group element, the naming names;
/// the arp's attributes when the read has an arp; a sound's `patchCables` as its cables' depths. Other keys are passed
/// over, and an empty value leaves its lane at its start.
/// @param element The param element.
/// @param read    What it is read as.
/// @param store   The store, as new_store made it; read into.
/// @return Nothing, or OUT_OF_MEMORY (the store then holds what was read before).
[[nodiscard]] std::expected<void, AutomationError> decode_params(const serialization::Value& element,
                                                                 const ParamRead& read, DocParamManager& store);

/// @brief Read the MPE dimensions of a clip's or note row's @p element into @p store, in the element's order (a later
/// value of a dimension replaces an earlier one): its `expressionData` child's `pitchBend`, `yExpression`, `pressure`
/// (or the older `channelPressure`) and, with @p flat_too, the clip's older flat `pitchBend`, `yExpression` and
/// `channelPressure`. The store's expression lanes are made at the first.
/// @param element  The clip's or row's element.
/// @param up_to    The automation bound in ticks.
/// @param flat_too Whether the element's own flat names count (a clip's do; a row's do not).
/// @param store    Read into.
/// @return Nothing, or OUT_OF_MEMORY.
[[nodiscard]] std::expected<void, AutomationError> decode_expression(const serialization::Value& element, int32_t up_to,
                                                                     bool flat_too, DocParamManager& store);

/// @brief Read a MIDI clip's `midiParams` into @p store, as the firmware's reader does. In each `<param>`, a `<cc>`
/// names where the next `<value>` goes: a CC lane, made at 0 when the CC is read; or, from an older file, `bend` and
/// `aftertouch` as expression X and Z, and a community < 1.1 file's CC 1 as expression Y. A `<value>` before any
/// `<cc>` names nothing and is dropped; `none` and a CC outside 0..119 leave the target as it was. X's nodes are made
/// to interpolate again; Z's values move to the channel-pressure range.
/// @param midiParams  The `midiParams` element.
/// @param firmware    The firmware that wrote the file.
/// @param up_to       The automation bound in ticks.
/// @param loop_length The clip's loop length, which X's nodes are re-placed within.
/// @param store       Read into.
/// @return Nothing, or OUT_OF_MEMORY.
[[nodiscard]] std::expected<void, AutomationError> decode_midi_params(const serialization::Value& midiParams,
                                                                      const FirmwareVersion& firmware, int32_t up_to,
                                                                      int32_t loop_length, DocParamManager& store);

/// @brief A pre-V2.0 MIDI clip's CC lanes made to interpolate as V2.0 does (CCs interpolated before it): each CC
/// lane of @p ccs below the expression keys (120 on), in CC order, re-placed within @p clip_length.
/// @param ccs         The clip's CC list, sorted by CC.
/// @param clip_length The clip's loop length when its `modKnobs` was read.
/// @return False on running out of memory, the lanes before it fixed.
[[nodiscard]] bool fix_pre_v2_cc_lanes(std::vector<DocMidiParam>& ccs, int32_t clip_length);

/// @brief One track element's baseline tables as a layered song file holds them, and what they name.
struct DecodedBaselines {
	DocBaselines table;    ///< the values the tables give
	NamedBaselines named;  ///< which tables the element holds, for take_baselines' rules on #5425's songs
	bool any_table{false}; ///< whether the element holds any of its holder's tags
	bool operator==(const DecodedBaselines&) const = default;
};

/// @brief How one element's baseline tags name what they hold.
struct BaselineTagNames {
	const plugin::ParamNaming* naming;                                ///< its params' names; null: none read
	std::optional<plugin::ParamId> (*route_of_key)(std::string_view); ///< its routes' names; null: none read
};

/// @brief Read one baseline tag's map, as the firmware's reader takes it (see decode_baselines).
/// @param tag   The tag (project/baseline_names.h).
/// @param map   Its map.
/// @param names How the element names its params and routes.
/// @param table Where the values go.
/// @param named What the tag names, for take_baselines' rules on #5425's songs.
void read_baseline_tag(std::string_view tag, const serialization::Value& map, const BaselineTagNames& names,
                       DocBaselines& table, NamedBaselines& named);

/// @brief Read the baseline tags (project/baseline_names.h) @p element holds for @p holder, as the firmware's reader
/// takes them: a param by its file name in @p naming, a route by @p route_of_key, a CC by its `p` key. A value that is
/// no whole decimal int32, and a name that names nothing, are passed over; a polarity word other than `unipolar` is
/// bipolar.
/// @param element      The track element (a sound, kit, audio track or MIDI track).
/// @param holder       What the element is.
/// @param naming       The names of the element's params; null: its param tables are passed over.
/// @param route_of_key How the instrument names a route; null: a sound's route tables are passed over.
/// @return The tables.
[[nodiscard]] DecodedBaselines decode_baselines(const serialization::Value& element, BaselineHolder holder,
                                                const plugin::ParamNaming* naming,
                                                std::optional<plugin::ParamId> (*route_of_key)(std::string_view));

/// @brief The first firmware #5425 saves for: every XML song naming it as the earliest that reads it is one of
/// #5425's, whose lanes are layered strings and whose tracks hold their baselines (it writes no flag of its own).
inline constexpr FirmwareVersion kUpstreamLayersFirmware =
    FirmwareVersion::community({.major = 1, .minor = 4, .patch = 0});

/// @brief Whether a song saving our layers lets a clip play the routes it lacks at its owner's baselines: from
/// `paramLayers` 2. A song saved before played such a clip without them, so its load pins them.
/// @param stamp The song's `paramLayers` node, or nullptr for a song saving no layers.
/// @return True for a scalar stamp other than 1.
[[nodiscard]] inline bool lacking_routes_follow(const serialization::Value* stamp) {
	return stamp != nullptr && stamp->is_scalar() && stamp->str() != "1";
}

} // namespace deluge::project
