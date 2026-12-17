#pragma once

/// @file
/// @brief A param target's schema: its space as a word and its id as the number its owner's plugin pins it to.

#include "project/param_address.h"
#include "serialization/schema/descriptor.h"
#include "serialization/schema/fields.h"

#include <array>
#include <string_view>
#include <utility>

namespace deluge::project::schema {

namespace sch = deluge::serialization::schema;

/// The words of a param target's space, by ParamSpace.
inline constexpr std::array<std::string_view, 4> kParamSpaceWords{"engine", "expression", "midiCc", "arp"};
static_assert(kParamSpaceWords.size() == std::to_underlying(ParamSpace::ARP) + 1);

namespace param_target_detail {

inline constexpr std::array kParamTargetFields{
    sch::scalar<&ParamTarget::space>("space", {.words = kParamSpaceWords}),
    sch::scalar_at<ParamTarget, ParamTarget, [](auto& target) -> auto& { return target.id.value; }>("id"),
};
static_assert(sch::keys_unique(kParamTargetFields));

} // namespace param_target_detail

/// @brief A param target: an identity, so its record is closed.
inline constexpr sch::RecordDesc kParamTargetDesc =
    sch::closed_record<param_target_detail::kParamTargetFields>("paramTarget");

} // namespace deluge::project::schema
