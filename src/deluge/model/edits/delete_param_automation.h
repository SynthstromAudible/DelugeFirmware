#pragma once

#include "base/error.h"
#include "model/action/action_logger.h" // ActionAddition
#include "model/edits/edit.h"
#include "model/edits/reversible_edit.h"
#include "model/edits/set_param_value.h"
#include "project/param_address.h"
import std.compat;

namespace deluge::edits {

/// @brief One lane's automation cleared, as an inverse-making edit: the lane keeps the value it showed where it does
///        not reveal its clip value, and its players are told.
class DeleteLaneAutomation final : public ReversibleEdit {
public:
	/// @param address The param's address.
	/// @param resolve How apply() finds the param.
	DeleteLaneAutomation(project::ParamAddress address, SetParamValue::Resolve resolve)
	    : address_(address), resolve_(resolve) {}

	/// @return LaneRecords of the lane's clear (none recorded where it held nothing to clear); Error::UNSPECIFIED
	///         where the song holds no such param.
	[[nodiscard]] std::expected<Inverse, Error> apply(Context& ctx) override;
	/// Its lanes are held by the step's lane record, as pairs of what they were and are.
	[[nodiscard]] bool versioned() const noexcept override { return true; }
	/// @return Its own bytes.
	[[nodiscard]] std::size_t memory_bytes() const noexcept override { return sizeof(*this); }

private:
	project::ParamAddress address_;
	SetParamValue::Resolve resolve_;
};

/// @brief [interaction] Clear a param's automation in an AUTOMATION_DELETE step of its own (DeleteLaneAutomation).
class DeleteParamAutomation final : public Edit {
public:
	/// @brief The param at @p address, which apply() finds in the song itself as @p resolve says (an address that
	/// names no param is refused); a knob's delete resolves as a write, the take's while the arrangement records.
	/// @param address  The param's address.
	/// @param addition The step-joining policy (tempo passes ALLOWED; others NOT_ALLOWED).
	/// @param resolve  How apply() finds the param.
	explicit DeleteParamAutomation(project::ParamAddress address, ActionAddition addition = ActionAddition::NOT_ALLOWED,
	                               SetParamValue::Resolve resolve = SetParamValue::Resolve::READ)
	    : address_(address), addition_(addition), resolve_(resolve) {}

	/// @copydoc Edit::apply
	Error apply(Context& ctx) override;

private:
	project::ParamAddress address_;
	ActionAddition addition_;
	SetParamValue::Resolve resolve_;
};

} // namespace deluge::edits
