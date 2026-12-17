#pragma once

/// @file
/// @brief The param state in the clean format: each owner's baselines and each param set, on the records that own
/// them. A set is written by its plugin's names (its lanes by their params' file names, its cables and their depths
/// by the instrument's route keys) and a baseline table by its owner's.
///
/// A set: `{"plugin", "lanes": {name: lane}, "cables": [{"route", "polarity"}], "cableDepths": {route: lane},
/// "expression": {name: lane}, "arp": {name: lane}, "midi": [{"cc", "lane"}]}`; a lane `{"clipOffset", "nodes":
/// [[pos, interpolated, offset from the clip value]]}` (an absolute lane's, tempo's, as the layered JSON writes it). An
/// unheld lane, a clip offset of 0 and empty nodes are left out; a cable's depth lane and a CC's lane are written
/// whenever the set holds them, since which it holds is the set's structure. A lane name the plugin does not know is
/// kept in the set's extras and written back.
///
/// A baseline table: `{"params": {name: value}, "routes": {route: {"amount", "polarity"}}, "ccs": [{"cc",
/// "value"}]}`, a closed record. A param or CC at zero is left out; a held route is written even at amount 0 (as
/// `{}`), and its polarity only when unipolar.

#include "plugin/types/param_naming.h"
#include "project/backed_params.h"
#include "project/controller_mapping.h"
#include "project/param_automation.h"
#include "project/schema/plugin_nodes.h"
#include "project/topology/ids.h"
#include "serialization/schema/descriptor.h"
#include "serialization/schema/typed_ops.h"
#include "serialization/schema/walk_context.h"
#include "serialization/schema/writer.h"
#include "serialization/value.h"

#include <cstdint>
#include <utility>
#include <vector>

namespace deluge::project {
struct DocBaselines;
}

namespace deluge::project {
struct SongDocument;
} // namespace deluge::project

namespace deluge::project::schema {

struct OutputView;
struct ConstOutputView;
struct DrumView;
struct ConstDrumView;
struct ClipView;
struct ConstClipView;
struct RowView;
struct ConstRowView;

/// The form a set's and a baseline table's records are written in.
inline constexpr uint32_t kParamStateVersion = 1;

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

/// @brief The sets a kit clip's rows were read with, by drum: placed once the clip's id is known.
using RowSets = std::vector<std::pair<KitRowId, DocParamManager>>;

/// @brief Place a kit clip's row sets in the document: each its drum's set in the clip.
/// @param sets The document's sets over an owner.
/// @param clip The clip's id.
/// @param rows The sets its rows were read with.
void place_row_sets(BackedParams& sets, uint32_t clip, RowSets rows);

/// @name The plugin fields of each record that owns param state, over the record's view (or the document)
/// @{
/// @brief Whether the song holds a set of its own.
/// @param view The song.
/// @return True when there is one to write.
[[nodiscard]] bool song_params_held(const SongDocument& view);
/// @brief Write the song's set as its node; `null` when it holds none.
/// @param view    The song.
/// @param out     Where to write.
/// @param context The codecs.
void write_song_params(const SongDocument& view, sch::Writer& out, const CleanContext& context);
/// @brief Read the song's set from its node; `null` reads as none.
/// @param view    The song.
/// @param node    The node.
/// @param context The codecs.
/// @param walk    The walk, which takes the read's notes and the path of a failure.
/// @return What the read made of the node: a set naming a plugin not registered is kept.
[[nodiscard]] sch::PluginRead read_song_params(SongDocument& view, const serialization::Value& node,
                                               const CleanContext& context, sch::WalkContext& walk);
/// @brief Whether the output holds a set of its own.
/// @param view The output's view.
/// @return True when there is one to write.
[[nodiscard]] bool output_params_held(const ConstOutputView& view);
/// @brief Write the output's set as its node; `null` when it holds none.
/// @param view    The output's view.
/// @param out     Where to write.
/// @param context The codecs.
void write_output_params(const ConstOutputView& view, sch::Writer& out, const CleanContext& context);
/// @brief Read the output's set from its node; `null` reads as none.
/// @param view    The output's view.
/// @param node    The node.
/// @param context The codecs.
/// @param walk    The walk, which takes the read's notes and the path of a failure.
/// @return What the read made of the node: a set naming a plugin not registered is kept.
[[nodiscard]] sch::PluginRead read_output_params(OutputView& view, const serialization::Value& node,
                                                 const CleanContext& context, sch::WalkContext& walk);
/// @brief Whether the output holds baselines of its own.
/// @param view The output's view.
/// @return True when there is one to write.
[[nodiscard]] bool output_baselines_held(const ConstOutputView& view);
/// @brief Write the output's baselines as its node; `null` when it holds none.
/// @param view    The output's view.
/// @param out     Where to write.
/// @param context The codecs.
void write_output_baselines(const ConstOutputView& view, sch::Writer& out, const CleanContext& context);
/// @brief Read the output's baselines from its node; `null` reads as none.
/// @param view    The output's view.
/// @param node    The node.
/// @param context The codecs.
/// @param walk    The walk, which takes the read's notes and the path of a failure.
/// @return What the read made of the node: decoded, or bad at the failing path.
[[nodiscard]] sch::PluginRead read_output_baselines(OutputView& view, const serialization::Value& node,
                                                    const CleanContext& context, sch::WalkContext& walk);
/// @brief Whether the sound drum holds a set of its own.
/// @param view The sound drum's view.
/// @return True when there is one to write.
[[nodiscard]] bool drum_params_held(const ConstDrumView& view);
/// @brief Write the sound drum's set as its node; `null` when it holds none.
/// @param view    The sound drum's view.
/// @param out     Where to write.
/// @param context The codecs.
void write_drum_params(const ConstDrumView& view, sch::Writer& out, const CleanContext& context);
/// @brief Read the sound drum's set from its node; `null` reads as none.
/// @param view    The sound drum's view.
/// @param node    The node.
/// @param context The codecs.
/// @param walk    The walk, which takes the read's notes and the path of a failure.
/// @return What the read made of the node: a set naming a plugin not registered is kept.
[[nodiscard]] sch::PluginRead read_drum_params(DrumView& view, const serialization::Value& node,
                                               const CleanContext& context, sch::WalkContext& walk);
/// @brief Whether the sound drum holds baselines of its own.
/// @param view The sound drum's view.
/// @return True when there is one to write.
[[nodiscard]] bool drum_baselines_held(const ConstDrumView& view);
/// @brief Write the sound drum's baselines as its node; `null` when it holds none.
/// @param view    The sound drum's view.
/// @param out     Where to write.
/// @param context The codecs.
void write_drum_baselines(const ConstDrumView& view, sch::Writer& out, const CleanContext& context);
/// @brief Read the sound drum's baselines from its node; `null` reads as none.
/// @param view    The sound drum's view.
/// @param node    The node.
/// @param context The codecs.
/// @param walk    The walk, which takes the read's notes and the path of a failure.
/// @return What the read made of the node: decoded, or bad at the failing path.
[[nodiscard]] sch::PluginRead read_drum_baselines(DrumView& view, const serialization::Value& node,
                                                  const CleanContext& context, sch::WalkContext& walk);
/// @brief Whether the clip holds a set of its own.
/// @param view The clip's view.
/// @return True when there is one to write.
[[nodiscard]] bool clip_params_held(const ConstClipView& view);
/// @brief Write the clip's set as its node; `null` when it holds none.
/// @param view    The clip's view.
/// @param out     Where to write.
/// @param context The codecs.
void write_clip_params(const ConstClipView& view, sch::Writer& out, const CleanContext& context);
/// @brief Read the clip's set from its node; `null` reads as none.
/// @param view    The clip's view.
/// @param node    The node.
/// @param context The codecs.
/// @param walk    The walk, which takes the read's notes and the path of a failure.
/// @return What the read made of the node: a set naming a plugin not registered is kept.
[[nodiscard]] sch::PluginRead read_clip_params(ClipView& view, const serialization::Value& node,
                                               const CleanContext& context, sch::WalkContext& walk);
/// @brief Whether the row holds a set of its own.
/// @param view The row's view.
/// @return True when there is one to write.
[[nodiscard]] bool row_params_held(const ConstRowView& view);
/// @brief Write the row's set as its node; `null` when it holds none.
/// @param view    The row's view.
/// @param out     Where to write.
/// @param context The codecs.
void write_row_params(const ConstRowView& view, sch::Writer& out, const CleanContext& context);
/// @brief Read the row's set from its node; `null` reads as none.
/// @param view    The row's view.
/// @param node    The node.
/// @param context The codecs.
/// @param walk    The walk, which takes the read's notes and the path of a failure.
/// @return What the read made of the node: a set naming a plugin not registered is kept.
[[nodiscard]] sch::PluginRead read_row_params(RowView& view, const serialization::Value& node,
                                              const CleanContext& context, sch::WalkContext& walk);
/// @}

/// @brief The song's own params: its master chain's set, each lane at its value (song_param_values); a load takes the
/// song's baselines again, as from any file.
inline constexpr sch::PluginOps kSongParamsOps =
    sch::plugin_ops_of<&song_params_held, &write_song_params, &read_song_params>("deluge.params/song",
                                                                                 kParamStateVersion);
/// @brief An output's clipless set.
inline constexpr sch::PluginOps kOutputParamsOps =
    sch::plugin_ops_of<&output_params_held, &write_output_params, &read_output_params>("deluge.params/output",
                                                                                       kParamStateVersion);
/// @brief An output's baselines.
inline constexpr sch::PluginOps kOutputBaselinesOps =
    sch::plugin_ops_of<&output_baselines_held, &write_output_baselines, &read_output_baselines>(
        "deluge.baselines/output", kParamStateVersion);
/// @brief A sound drum's clipless set.
inline constexpr sch::PluginOps kDrumParamsOps =
    sch::plugin_ops_of<&drum_params_held, &write_drum_params, &read_drum_params>("deluge.params/drum",
                                                                                 kParamStateVersion);
/// @brief A sound drum's baselines.
inline constexpr sch::PluginOps kDrumBaselinesOps =
    sch::plugin_ops_of<&drum_baselines_held, &write_drum_baselines, &read_drum_baselines>("deluge.baselines/drum",
                                                                                          kParamStateVersion);
/// @brief A clip's set: an audio or MIDI clip's own, a synth or kit clip's over its track.
inline constexpr sch::PluginOps kClipParamsOps =
    sch::plugin_ops_of<&clip_params_held, &write_clip_params, &read_clip_params>("deluge.params/clip",
                                                                                 kParamStateVersion);
/// @brief A kit row's set: its drum's in the row's clip, on the first row of the drum.
inline constexpr sch::PluginOps kRowParamsOps =
    sch::plugin_ops_of<&row_params_held, &write_row_params, &read_row_params>("deluge.params/row", kParamStateVersion);

} // namespace deluge::project::schema
