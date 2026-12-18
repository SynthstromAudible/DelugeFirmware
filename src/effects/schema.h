/*
 * Copyright © 2026 Synthstrom Audible Limited
 *
 * This file is part of The Synthstrom Audible Deluge Firmware.
 *
 * The Synthstrom Audible Deluge Firmware is free software: you can redistribute it and/or modify it under the
 * terms of the GNU General Public License as published by the Free Software Foundation,
 * either version 3 of the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY;
 * without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along with this program.
 * If not, see <https://www.gnu.org/licenses/>.
 */

#pragma once

/// @file
/// @brief An effect chain's node by schema: its effects' settings, each keyed and ruled by its setting row, and the
/// chain's view. Sync levels are written relative to the song's tick magnitude, which the walk's plugin::CodecContext
/// carries; the compressor's knobs as their raw words.

#include "dsp/core/fixed_point.h"
#include "effects/chain.h"
#include "effects/settings.h"
#include "effects/state.h"
#include "plugin/plugin.h"
#include "plugin/setting_fields.h"
#include "plugin/sync_codec.h"
#include "plugin/types/setting.h"
#include "plugin/types/sync.h"
#include "serialization/schema/descriptor.h"
#include "serialization/schema/fields.h"
#include "serialization/schema/raw_word.h"
#include "serialization/schema/reader.h"
#include "serialization/schema/report.h"
#include "serialization/schema/walk_context.h"
#include "serialization/schema/writer.h"

import std.compat;

namespace deluge::effects {
namespace schema_detail {

namespace sch = serialization::schema;
using plugin::binds_each_row;
using plugin::setting;
using plugin::setting_at;
using plugin::setting_with;

[[nodiscard]] consteval const plugin::SettingInfo& row(std::string_view path) {
	return *plugin::find_setting(kEffectSettings, path);
}

inline constexpr sch::ScalarCodec kSyncType = plugin::kSyncTypeCodec<plugin::SyncType>;
inline constexpr sch::ScalarCodec kKnob = sch::kRawWord<dsp::Q<31>>;

inline constexpr std::array kDelayFields{
    setting<&DelayState::ping_pong>(row("delay/pingPong")),
    setting<&DelayState::type>(row("delay/type")),
    setting_with<&DelayState::sync_level>(row("delay/syncLevel"), plugin::kSyncLevelCodec),
    setting_with<&DelayState::sync_type>(row("delay/syncType"), kSyncType),
};
static_assert(binds_each_row(kDelayFields, kEffectSettings, "delay"), "every delay row is one field");
inline constexpr sch::RecordDesc kDelayDesc = sch::closed_record<kDelayFields>("delay");

inline constexpr std::array kSidechainFields{
    setting<&SidechainState::attack>(row("sidechain/attack")),
    setting<&SidechainState::release>(row("sidechain/release")),
    setting_with<&SidechainState::sync_level>(row("sidechain/syncLevel"), plugin::kSyncLevelCodec),
    setting_with<&SidechainState::sync_type>(row("sidechain/syncType"), kSyncType),
};
static_assert(binds_each_row(kSidechainFields, kEffectSettings, "sidechain"), "every sidechain row is one field");
inline constexpr sch::RecordDesc kSidechainDesc = sch::closed_record<kSidechainFields>("sidechain");

inline constexpr std::array kCompressorFields{
    setting_with<&CompressorState::attack>(row("audioCompressor/attack"), kKnob),
    setting_with<&CompressorState::release>(row("audioCompressor/release"), kKnob),
    setting_with<&CompressorState::threshold>(row("audioCompressor/thresh"), kKnob),
    setting_with<&CompressorState::ratio>(row("audioCompressor/ratio"), kKnob),
    setting_with<&CompressorState::sidechain_hpf>(row("audioCompressor/compHPF"), kKnob),
    setting_with<&CompressorState::blend>(row("audioCompressor/compBlend"), kKnob),
};
static_assert(binds_each_row(kCompressorFields, kEffectSettings, "audioCompressor"),
              "every compressor row is one field");
inline constexpr sch::RecordDesc kCompressorDesc = sch::closed_record<kCompressorFields>("audioCompressor");

inline constexpr std::array kStutterFields{
    setting<&StutterState::quantized>(row("stutter/quantized")),
    setting<&StutterState::reversed>(row("stutter/reverse")),
    setting<&StutterState::ping_pong>(row("stutter/pingPong")),
    setting<&StutterState::use_song_stutter>(row("stutter/useSongStutter")),
};
static_assert(binds_each_row(kStutterFields, kEffectSettings, "stutter"), "every stutter row is one field");
inline constexpr sch::RecordDesc kStutterDesc = sch::closed_record<kStutterFields>("stutter");

inline constexpr std::array kEffectFields{
    setting_at<EffectStates, [](auto& s) -> auto& { return s.mod_fx.type; }>(row("modFXType")),
    setting_at<EffectStates, [](auto& s) -> auto& { return s.filter.lpf_mode; }>(row("lpfMode")),
    setting_at<EffectStates, [](auto& s) -> auto& { return s.filter.hpf_mode; }>(row("hpfMode")),
    setting_at<EffectStates, [](auto& s) -> auto& { return s.filter.route; }>(row("filterRoute")),
    setting_at<EffectStates, [](auto& s) -> auto& { return s.saturation.clipping_amount; }>(row("clippingAmount")),
    sch::record<&EffectStates::delay>("delay", kDelayDesc),
    sch::record<&EffectStates::sidechain>("sidechain", kSidechainDesc),
    sch::record<&EffectStates::compressor>("audioCompressor", kCompressorDesc),
    sch::record<&EffectStates::stutter>("stutter", kStutterDesc),
};
static_assert(binds_each_row(kEffectFields, kEffectSettings, ""), "every effect row with no prefix is one field");

} // namespace schema_detail

/// @brief An owner's effects' settings: every kEffectSettings row, under its path.
inline constexpr serialization::schema::RecordDesc kEffectStatesDesc =
    serialization::schema::closed_record<schema_detail::kEffectFields>("effects");

namespace schema_detail {

inline constexpr std::array kChainNodeFields{
    sch::record<&ChainNode::states>("effects", kEffectStatesDesc),
    sch::scalar_at<ChainNode, ChainNode, [](auto& node) -> auto& { return node.view.mod_fx_param; }>(
        "modFXCurrentParam", {.words = kModFxParamWords}),
    sch::scalar_at<ChainNode, ChainNode, [](auto& node) -> auto& { return node.view.filter_type; }>(
        "currentFilterType", {.words = kFilterTypeWords}),
};

} // namespace schema_detail

/// @brief A host chain's node entries: its effects, then its view.
inline constexpr serialization::schema::RecordDesc kChainNodeDesc =
    serialization::schema::closed_record<schema_detail::kChainNodeFields>("chainNode");
inline constexpr serialization::schema::Schema<ChainNode> kChainNodeSchema{&kChainNodeDesc};

/// @brief Write @p node's entries.
/// @param node    The node.
/// @param out     Where to write them: a record.
/// @param context The song's codec context: sync levels are written relative to its tick magnitude.
void write_chain_node(const ChainNode& node, serialization::schema::Writer& out, const plugin::CodecContext& context);

/// @brief Read a node's entries onto @p onto: an entry the node does not hold keeps @p onto's value.
/// @param in      The reader, on the entries' record.
/// @param onto    The node read onto (an owner's song defaults, for one).
/// @param context The song's codec context, which the read's sync levels are relative to.
/// @param walk    The walk, at the entries.
/// @return The node, or why the entries could not be read and where.
[[nodiscard]] std::expected<ChainNode, serialization::schema::LoadError>
read_chain_node(serialization::schema::Reader& in, ChainNode onto, const plugin::CodecContext& context,
                serialization::schema::WalkContext& walk);

} // namespace deluge::effects
