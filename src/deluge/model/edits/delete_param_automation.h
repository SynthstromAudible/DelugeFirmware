#pragma once

#include "base/error.h"
#include "model/action/action_logger.h" // ActionAddition
#include "model/edits/edit.h"
#include "model/edits/reversible_edit.h"
#include "model/edits/set_param_value.h"
#include "project/param_address.h"
import std.compat;

namespace deluge::edits {

/// @brief One lane's automation cleared: the lane keeps the value it showed where it does not reveal its clip value,
///        and its players are told. Its step's lane record holds the clear.
class DeleteLaneAutomation final : public Edit {
public:
	/// @param address The param's address.
	/// @param resolve How apply() finds the param.
	DeleteLaneAutomation(project::ParamAddress address, SetParamValue::Resolve resolve)
	    : address_(address), resolve_(resolve) {}

	/// @return Error::UNSPECIFIED where the song holds no such param.
	Error apply(Context& ctx) override;

private:
	project::ParamAddress address_;
	SetParamValue::Resolve resolve_;
};

/// [interaction] Clears the param's automation at @p address, found as @p resolve says, in an AUTOMATION_DELETE step
/// joined as @p addition allows; a cable left with nothing then goes.
/// @param address  The param's address; one that names no param is refused.
/// @param addition The step-joining policy (tempo passes ALLOWED; others NOT_ALLOWED).
/// @param resolve  How the param is found: a knob's delete resolves as a write, the take's while the arrangement
///                 records.
/// @return Error::UNSPECIFIED where the song holds no such param.
[[nodiscard]] Error delete_param_automation(Context& ctx, project::ParamAddress address,
                                            ActionAddition addition = ActionAddition::NOT_ALLOWED,
                                            SetParamValue::Resolve resolve = SetParamValue::Resolve::READ);

} // namespace deluge::edits
