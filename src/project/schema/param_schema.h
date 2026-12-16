#pragma once

/// @file
/// @brief The param state in the clean format: each owner's baselines and each param set, on the records that own
/// them. A set is written by its plugin's names (its lanes by their params' file names, its cables and their depths
/// by the instrument's route keys) and a baseline table by its owner's.
///
/// A set: `{"plugin", "lanes": {name: lane}, "cables": [{"route", "polarity"}], "cableDepths": {route: lane},
/// "expression": {name: lane}, "arp": {name: lane}, "midi": [{"cc", "lane"}]}`; a lane `{"clipOffset", "nodes":
/// [[pos, interpolated, offset]]}`. An unheld lane, a clip offset of 0 and empty nodes are left out; a cable's depth
/// lane and a CC's lane are written whenever the set holds them, since which it holds is the set's structure. A lane
/// name the plugin does not know is kept in the set's extras and written back.
///
/// A baseline table: `{"params": {name: value}, "routes": {route: {"amount", "polarity"}}, "ccs": [{"cc",
/// "value"}]}`, a closed record. A zero value is left out, and a route's polarity is written only when unipolar.

#include "project/param_automation.h"
#include "project/schema/plugin_nodes.h"
#include "serialization/schema/descriptor.h"

#include <cstdint>

namespace deluge::project {
struct DocBaselines;
}

namespace deluge::project::schema {

/// The form a set's and a baseline table's records are written in.
inline constexpr uint32_t kParamStateVersion = 1;

/// The largest magnitude a clip offset, node offset or baseline is read with: a document's numbers are exact to
/// 2^52. A lane holding one past it is dropped, and the drop noted.
inline constexpr int64_t kMaxExactValue = int64_t{1} << 52;

/// @brief Write @p set as a clean record.
/// @param set     The set.
/// @param plugins The plugins, whose namings and instrument codec name its lanes and cables.
/// @return The record.
[[nodiscard]] serialization::Value encode_param_set(const DocParamManager& set, const CodecPlugins& plugins);

/// @brief Write @p table as a clean record.
/// @param table   The baselines.
/// @param naming  The naming of the owner's params; null: only its CCs are written.
/// @param plugins The plugins, whose instrument codec names its routes.
/// @return The record.
[[nodiscard]] serialization::Value encode_baseline_table(const DocBaselines& table, const plugin::ParamNaming* naming,
                                                         const CodecPlugins& plugins);

/// @name The plugin fields of each record that owns param state; each member is the record's view (or the document).
/// @{
[[nodiscard]] bool song_params_held(const void* member);
void write_song_params(const void* member, sch::Writer& out, const sch::WalkContext& context);
[[nodiscard]] sch::PluginRead read_song_params(void* member, const serialization::Value& node,
                                               sch::WalkContext& context);
[[nodiscard]] bool song_baselines_held(const void* member);
void write_song_baselines(const void* member, sch::Writer& out, const sch::WalkContext& context);
[[nodiscard]] sch::PluginRead read_song_baselines(void* member, const serialization::Value& node,
                                                  sch::WalkContext& context);
[[nodiscard]] bool output_params_held(const void* member);
void write_output_params(const void* member, sch::Writer& out, const sch::WalkContext& context);
[[nodiscard]] sch::PluginRead read_output_params(void* member, const serialization::Value& node,
                                                 sch::WalkContext& context);
[[nodiscard]] bool output_baselines_held(const void* member);
void write_output_baselines(const void* member, sch::Writer& out, const sch::WalkContext& context);
[[nodiscard]] sch::PluginRead read_output_baselines(void* member, const serialization::Value& node,
                                                    sch::WalkContext& context);
[[nodiscard]] bool drum_params_held(const void* member);
void write_drum_params(const void* member, sch::Writer& out, const sch::WalkContext& context);
[[nodiscard]] sch::PluginRead read_drum_params(void* member, const serialization::Value& node,
                                               sch::WalkContext& context);
[[nodiscard]] bool drum_baselines_held(const void* member);
void write_drum_baselines(const void* member, sch::Writer& out, const sch::WalkContext& context);
[[nodiscard]] sch::PluginRead read_drum_baselines(void* member, const serialization::Value& node,
                                                  sch::WalkContext& context);
[[nodiscard]] bool clip_params_held(const void* member);
void write_clip_params(const void* member, sch::Writer& out, const sch::WalkContext& context);
[[nodiscard]] sch::PluginRead read_clip_params(void* member, const serialization::Value& node,
                                               sch::WalkContext& context);
[[nodiscard]] bool row_params_held(const void* member);
void write_row_params(const void* member, sch::Writer& out, const sch::WalkContext& context);
[[nodiscard]] sch::PluginRead read_row_params(void* member, const serialization::Value& node,
                                              sch::WalkContext& context);
/// @}

/// @brief The song's own params: its master chain's set (the member is the SongDocument).
inline constexpr sch::PluginOps kSongParamsOps{.name = "deluge.params/song",
                                               .version = kParamStateVersion,
                                               .has_state = &song_params_held,
                                               .write = &write_song_params,
                                               .read = &read_song_params};
/// @brief The song's baselines (the member is the SongDocument).
inline constexpr sch::PluginOps kSongBaselinesOps{.name = "deluge.baselines/song",
                                                  .version = kParamStateVersion,
                                                  .has_state = &song_baselines_held,
                                                  .write = &write_song_baselines,
                                                  .read = &read_song_baselines};
/// @brief An output's clipless set (the member is its OutputView).
inline constexpr sch::PluginOps kOutputParamsOps{.name = "deluge.params/output",
                                                 .version = kParamStateVersion,
                                                 .has_state = &output_params_held,
                                                 .write = &write_output_params,
                                                 .read = &read_output_params};
/// @brief An output's baselines (the member is its OutputView).
inline constexpr sch::PluginOps kOutputBaselinesOps{.name = "deluge.baselines/output",
                                                    .version = kParamStateVersion,
                                                    .has_state = &output_baselines_held,
                                                    .write = &write_output_baselines,
                                                    .read = &read_output_baselines};
/// @brief A sound drum's clipless set (the member is its DrumView).
inline constexpr sch::PluginOps kDrumParamsOps{.name = "deluge.params/drum",
                                               .version = kParamStateVersion,
                                               .has_state = &drum_params_held,
                                               .write = &write_drum_params,
                                               .read = &read_drum_params};
/// @brief A sound drum's baselines (the member is its DrumView).
inline constexpr sch::PluginOps kDrumBaselinesOps{.name = "deluge.baselines/drum",
                                                  .version = kParamStateVersion,
                                                  .has_state = &drum_baselines_held,
                                                  .write = &write_drum_baselines,
                                                  .read = &read_drum_baselines};
/// @brief A clip's set: an audio or MIDI clip's own, a synth or kit clip's over its track (the member is its
/// ClipView).
inline constexpr sch::PluginOps kClipParamsOps{.name = "deluge.params/clip",
                                               .version = kParamStateVersion,
                                               .has_state = &clip_params_held,
                                               .write = &write_clip_params,
                                               .read = &read_clip_params};
/// @brief A kit row's set, its drum's in the row's clip, on the first row of the drum (the member is its RowView).
inline constexpr sch::PluginOps kRowParamsOps{.name = "deluge.params/row",
                                              .version = kParamStateVersion,
                                              .has_state = &row_params_held,
                                              .write = &write_row_params,
                                              .read = &read_row_params};

} // namespace deluge::project::schema
