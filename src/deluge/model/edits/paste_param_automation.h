#pragma once

#include "base/error.h"
#include "model/edits/edit.h"
#include "model/edits/set_param_value.h"
#include "project/param_address.h"
#include <cstdint>

class CopiedParamAutomation;
enum class ActionAddition;

namespace deluge::edits {

/// @brief Paste clipboard automation into a param region.
///
/// apply() opens (or, as its addition allows, joins) the AUTOMATION_PASTE Action, pre-snapshots the before-state, then
/// delegates to automation::paste.
class PasteParamAutomation final : public Edit {
public:
	/// @brief The param at @p address, which apply() finds in the song itself as @p resolve says; a knob's paste
	///        resolves as a write: what it pastes into is made (a cable, a lane), the take while the arrangement
	///        records. The paste opens its own step.
	/// @param address     The param's address.
	/// @param startPos    Start of the destination region, in ticks.
	/// @param endPos      End of the destination region, in ticks.
	/// @param scaleFactor Horizontal scale applied to the pasted automation.
	/// @param copied      The clipboard automation (borrowed).
	/// @param resolve     How apply() finds the param.
	PasteParamAutomation(project::ParamAddress address, int32_t startPos, int32_t endPos, float scaleFactor,
	                     CopiedParamAutomation* copied, SetParamValue::Resolve resolve = SetParamValue::Resolve::WRITE);
	/// @brief As above, the paste joining an open paste step as @p addition allows: the one its caller opened for a
	///        cable it made for the paste, so one undo takes back both.
	PasteParamAutomation(project::ParamAddress address, int32_t startPos, int32_t endPos, float scaleFactor,
	                     CopiedParamAutomation* copied, SetParamValue::Resolve resolve, ActionAddition addition)
	    : address_(address), startPos_(startPos), endPos_(endPos), scaleFactor_(scaleFactor), copied_(copied),
	      resolve_(resolve), addition_(addition) {}

	/// @copydoc Edit::apply
	Error apply(Context& ctx) override;

private:
	project::ParamAddress address_;
	int32_t startPos_;
	int32_t endPos_;
	float scaleFactor_;
	CopiedParamAutomation* copied_; ///< Clipboard borrow.
	SetParamValue::Resolve resolve_;
	ActionAddition addition_;
};

} // namespace deluge::edits
