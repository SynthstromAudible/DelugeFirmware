#pragma once
/// @file
/// @brief A song's param managers as text, to compare a store before a gesture, after it, after its undo and after its
/// redo: each entry's key, its cables, CCs and cable depths, and each set's lanes that hold nodes or an offset.

#include "project/backed_params.h"
#include "project/clip_params.h"
#include "project/param_automation.h"
#include "project/song.h"

#include <cstddef>
#include <format>
#include <string>

namespace deluge::ui::scenes::spec {

namespace param_store_digest_detail {

/// @brief @p lane at @p index, where it holds nodes or an offset.
inline void append_lane(std::string& text, std::size_t index, const project::DocAutoParam& lane) {
	if (!lane.nodes().empty() || lane.clip_offset != 0) {
		text += std::format(" {}:{}/{}", index, lane.nodes().size(), lane.clip_offset);
	}
}

/// @brief @p set's lanes, tagged @p tag; nothing where it is absent.
inline void append_set(std::string& text, std::string_view tag, const std::optional<project::DocParamSet>& set) {
	if (!set) {
		return;
	}
	text += std::format(" {}[", tag);
	for (std::size_t i = 0; i < set->params.size(); ++i) {
		append_lane(text, i, set->params[i]);
	}
	text += "]";
}

/// @brief @p manager's cables, CCs, cable depths and sets.
inline void append_manager(std::string& text, const project::DocParamManager& manager) {
	text += std::format(" cables={} ccs={} depths={}", manager.cables.size(), manager.midi_params.size(),
	                    manager.cable_depths.size());
	for (std::size_t block = 0; block < manager.engine_params.size(); ++block) {
		append_set(text, std::format("e{}", block), manager.engine_params[block]);
	}
	append_set(text, "x", manager.expression);
	append_set(text, "a", manager.arp);
	text += ";";
}

} // namespace param_store_digest_detail

/// @return @p song's clip and backed param managers as text, in key order.
[[nodiscard]] inline std::string param_store_digest(const project::Song& song) {
	namespace detail = param_store_digest_detail;
	std::string text;
	for (const auto& [id, manager] : song.clip_params.by_id) {
		text += std::format("clip {}", id);
		detail::append_manager(text, manager);
	}
	for (const auto& [key, manager] : song.backed_params.by_owner) {
		text += std::format("owner {}.{}.{}", static_cast<int>(key.owner.kind), key.owner.id,
		                    key.clip_id ? std::format("{}", *key.clip_id) : std::string{"-"});
		detail::append_manager(text, manager);
	}
	return text;
}

} // namespace deluge::ui::scenes::spec
