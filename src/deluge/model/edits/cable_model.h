#pragma once

#include "definitions_cxx.hpp"
#include "instruments/classic/cable_records.h"
#include "instruments/classic/mod_matrix.h"
#include "plugin/types/param.h"
#include "project/param_address.h"
#include "project/param_automation.h"

import std.compat;
import deluge.instruments.classic.patch;

class Song;

/// @file
/// @brief The mod matrix's cable edits as model edits: each changes the owner's cable list (edit order) and depth
/// lanes in the model, through the host-free `instruments::classic::mod_matrix` decisions, and marks the owner's cables
/// changed; the player rebuilds and compiles them at its next publish (P5-4a2c3b2, decisions 2, 3 and 6). Nothing here
/// builds a ModelStack or reads an engine manager.

/// @brief What a topology edit did: the instrument's delta (the lists before and after, in edit order).
struct CableEdit {
	deluge::instruments::classic::CableDelta delta;
};

namespace deluge::edits::cables {

/// @brief The cables and depth lanes an edit changes: an owner's model slot, or a set's own (one with no slot yet).
struct Store {
	std::vector<project::DocCable>& cables;
	std::vector<project::DocCableDepth>& depths;
};

/// @brief The store the set of the sound @p owner names reads: its slot in the song's model once bound, its own list
/// before (which its bind hands to the model). None where @p owner names no sound.
[[nodiscard]] std::optional<Store> store_at(::Song& song, const project::ParamAddress& owner);

/// @brief @p store's cables as records, in edit order.
[[nodiscard]] instruments::classic::CableRecords records_of(std::span<const project::DocCable> cables);

/// @brief The owner's cable list (edit order), or empty where the model holds none.
[[nodiscard]] std::span<const project::DocCable> list_at(::Song& song, const project::ParamAddress& owner);

/// @brief Where the cable from @p source to @p target sits in @p cables, or none.
[[nodiscard]] std::optional<size_t> index_in(std::span<const project::DocCable> cables, PatchSource source,
                                             instruments::classic::patch::CableTarget target);

/// @brief Where the cable whose depth id is @p depth (a cable depth address's id) sits in @p cables, or none.
[[nodiscard]] std::optional<size_t> index_of_depth(std::span<const project::DocCable> cables, plugin::ParamId depth);

/// @brief The params whose patching an edit's cable changes, as the player recomputes them once it follows.
struct Affected {
	uint8_t param{};
	std::optional<uint8_t> also;
};

/// @name Edits on a store. Each validates through `mod_matrix`, changes the store, and returns what it did (the caller
/// marks the owner), or none when refused.
/// @{
[[nodiscard]] std::optional<CableEdit> add(Store store, instruments::classic::patch::CableRecord cable);
[[nodiscard]] std::optional<CableEdit> remove(Store store, size_t index);
[[nodiscard]] std::optional<CableEdit> set_polarity(Store store, size_t index,
                                                    instruments::classic::patch::CablePolarity polarity);
[[nodiscard]] std::optional<CableEdit> reroute(Store store, size_t index,
                                               instruments::classic::patch::CableTarget target);
/// @brief Create-on-edit: the add a depth write to (@p source, @p target) needs, with the source's default polarity.
[[nodiscard]] std::optional<CableEdit> ensure(Store store, PatchSource source,
                                              instruments::classic::patch::CableTarget target);
/// @brief Delete-at-zero: removes cable @p index when its depth holds nothing and the clip is its output's active one.
[[nodiscard]] std::optional<CableEdit> settle(Store store, size_t index, bool holds_something, bool clip_active);
/// @}

/// @brief The params @p edit's cable changes the patching of.
[[nodiscard]] Affected affected(const CableEdit& edit);

/// @name Edits by the owner's address: the store at @p owner, then the owner's cables marked changed for the player.
/// @{
[[nodiscard]] std::optional<CableEdit> add(::Song& song, const project::ParamAddress& owner,
                                           instruments::classic::patch::CableRecord cable);
[[nodiscard]] std::optional<CableEdit> remove(::Song& song, const project::ParamAddress& owner, size_t index);
[[nodiscard]] std::optional<CableEdit> set_polarity(::Song& song, const project::ParamAddress& owner, size_t index,
                                                    instruments::classic::patch::CablePolarity polarity);
[[nodiscard]] std::optional<CableEdit> reroute(::Song& song, const project::ParamAddress& owner, size_t index,
                                               instruments::classic::patch::CableTarget target);
[[nodiscard]] std::optional<CableEdit> ensure(::Song& song, const project::ParamAddress& owner, PatchSource source,
                                              instruments::classic::patch::CableTarget target);
[[nodiscard]] std::optional<CableEdit> settle(::Song& song, const project::ParamAddress& owner, size_t index,
                                              bool holds_something, bool clip_active);
/// @}

/// @brief Mark the cables of the owner @p owner names changed by @p edit: the player rebuilds and compiles them from
/// the model at its next publish, and recomputes the patching of the params @p edit's cable reaches.
void mark_changed(::Song& song, const project::ParamAddress& owner, const CableEdit& edit);

} // namespace deluge::edits::cables
