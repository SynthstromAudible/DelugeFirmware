#pragma once

#include "definitions_cxx.hpp"
#include "instruments/classic/cable_records.h"
#include "instruments/classic/mod_matrix.h"
#include "plugin/types/param.h"
#include "project/param_address.h"
#include "project/param_automation.h"
#include "synth/modulation/cable.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

class Song;

/// @file
/// @brief The mod matrix's cable edits as model edits: each changes the owner's cable list (edit order) and depth
/// lanes in the model, through the host-free `instruments::classic::mod_matrix` decisions, and marks the owner's cables
/// changed; the player rebuilds and compiles them at its next publish (P5-4a2c3b2, decisions 2, 3 and 6). Nothing here
/// builds a ModelStack or reads an engine manager.

/// @brief A topology edit's undo record: the instrument's delta (the lists before and after, in edit order) and the
/// depth lane the edited cable takes with it while it is out of the clip.
struct CableEdit {
	deluge::instruments::classic::CableDelta delta;
	deluge::project::DocAutoParam lane;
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
                                             synth::CableTarget target);

/// @brief Where the cable whose depth id is @p depth (a cable depth address's id) sits in @p cables, or none.
[[nodiscard]] std::optional<size_t> index_of_depth(std::span<const project::DocCable> cables, plugin::ParamId depth);

/// @brief The params whose patching an edit's cable changes, as the player recomputes them once it follows.
struct Affected {
	uint8_t param{};
	std::optional<uint8_t> also;
};

/// @name Edits on a store. Each validates through `mod_matrix`, changes the store, and returns the undo record (the
/// caller records it and marks the owner), or none when refused.
/// @{
[[nodiscard]] std::optional<CableEdit> add(Store store, synth::CableRecord cable);
[[nodiscard]] std::optional<CableEdit> remove(Store store, size_t index);
[[nodiscard]] std::optional<CableEdit> set_polarity(Store store, size_t index, synth::CablePolarity polarity);
[[nodiscard]] std::optional<CableEdit> reroute(Store store, size_t index, synth::CableTarget target);
/// @brief Create-on-edit: the add a depth write to (@p source, @p target) needs, with the source's default polarity.
[[nodiscard]] std::optional<CableEdit> ensure(Store store, PatchSource source, synth::CableTarget target);
/// @brief Delete-at-zero: removes cable @p index when its depth holds nothing and the clip is its output's active one.
[[nodiscard]] std::optional<CableEdit> settle(Store store, size_t index, bool holds_something, bool clip_active);
/// @brief Put the store's cables as @p edit had them at @p time (BEFORE undoes, AFTER redoes), carrying the edited
/// cable's depth lane out with it or back in.
void apply(Store store, CableEdit& edit, TimeType time);
/// @}

/// @brief The params @p edit's cable changes the patching of.
[[nodiscard]] Affected affected(const CableEdit& edit);

/// @name Edits by the owner's address: the store at @p owner, then the owner's cables marked changed for the player.
/// @{
[[nodiscard]] std::optional<CableEdit> add(::Song& song, const project::ParamAddress& owner, synth::CableRecord cable);
[[nodiscard]] std::optional<CableEdit> remove(::Song& song, const project::ParamAddress& owner, size_t index);
[[nodiscard]] std::optional<CableEdit> set_polarity(::Song& song, const project::ParamAddress& owner, size_t index,
                                                    synth::CablePolarity polarity);
[[nodiscard]] std::optional<CableEdit> reroute(::Song& song, const project::ParamAddress& owner, size_t index,
                                               synth::CableTarget target);
[[nodiscard]] std::optional<CableEdit> ensure(::Song& song, const project::ParamAddress& owner, PatchSource source,
                                              synth::CableTarget target);
[[nodiscard]] std::optional<CableEdit> settle(::Song& song, const project::ParamAddress& owner, size_t index,
                                              bool holds_something, bool clip_active);
/// @brief apply() on the owner's store, marked, and followed by the player at once (modulation::followStructureNow):
/// the consequences an undo or redo reverts after it resolve their lanes through the set.
void apply(::Song& song, const project::ParamAddress& owner, CableEdit& edit, TimeType time);
/// @}

/// @brief Mark the cables of the owner @p owner names changed by @p edit: the player rebuilds and compiles them from
/// the model at its next publish, and recomputes the patching of the params @p edit's cable reaches.
void mark_changed(::Song& song, const project::ParamAddress& owner, const CableEdit& edit);

} // namespace deluge::edits::cables
