#pragma once

#include "base/error.h"
#include "model/edits/edit.h"
#include "model/project_bridge/lane_target.h"
#include "project/interpolation.h"
#include "project/param_address.h"
#include "project/while_recording.h"
import std.compat;

class Song;

namespace deluge::edits {

/// @brief Set a param's value from a user knob-turn.
///
/// `pos`/`length` select the region: length 0 is a plain scalar turn; nonzero is a held-pad region edit in
/// automation view. apply() finds the param at the address itself, below the Edit, as `Resolve` says.
class SetParamValue final : public Edit {
public:
	/// @brief How apply() finds its param.
	enum class Resolve : uint8_t {
		READ,    ///< as it stands (bridge::lane_at): an address that names no param is refused
		WRITE,   ///< as a knob writes it (bridge::lane_for_write): what it turns is made, the take written while
		         ///< the arrangement records, and an INSTRUMENT or DRUM owner marked edited
		EXACT,   ///< the param the address names exactly (bridge::lane_exact): the lane a caller's own engine stack
		         ///< names, whose address it passes
		LEARNED, ///< as WRITE (bridge::lane_for_write): the take written while the arrangement records and a
		         ///< missing cable made; no INSTRUMENT or DRUM owner marked edited, as a learned MIDI knob writes
	};

	/// @brief How the value is written.
	enum class Write : uint8_t {
		USER,  ///< a knob turn: undone and recorded as automation as the engine's setter does
		SETUP, ///< a default set up for the user: the value alone, as automation::set_current_value_no_reversion() sets
		       ///< it (no undo step, no automation); found as EXACT
		HOLD,  ///< a region holding the value the lane has at its start, whole, as the automation editor pins a pad's
		       ///< neighbours (project::hold_value_for_region()); the clip value kept and the value given not used
	};

	/// @param address                   The param's address.
	/// @param newValue                  The value, as the engine stores it.
	/// @param whileRecording            What the write does while the lane records: the sender's SHIFT held deletes the
	///                                  lane's automation instead. A SETUP write never records, nor does a region.
	/// @param pos                       The region's start, in ticks (a scalar turn: 0).
	/// @param length                    The region's length, in ticks (a scalar turn: 0).
	/// @param resolve                   How apply() finds the param.
	/// @param mayDeleteNodesInLinearRun Whether the engine may prune a node the write leaves in a straight line; MIDI
	///                                  and MPE writes pass false, as the value may be sent on as MIDI.
	/// @param write                     How the value is written.
	/// @param interpolation             How a region joins the lane around it: the param editor's own writes pass
	///                                  theirs, every other write steps.
	SetParamValue(project::ParamAddress address, int32_t newValue, project::WhileRecording whileRecording,
	              int32_t pos = 0, int32_t length = 0, Resolve resolve = Resolve::READ,
	              bool mayDeleteNodesInLinearRun = true, Write write = Write::USER,
	              project::Interpolation interpolation = project::Interpolation::step())
	    : address_(address), newValue_(newValue), pos_(pos), length_(length),
	      mayDeleteNodesInLinearRun_(mayDeleteNodesInLinearRun), resolve_(resolve), write_(write),
	      whileRecording_(whileRecording), interpolation_(interpolation) {}

	/// @brief Write the value, then raise the reverb's recompute for a param the reverb's sidechain copies (a
	/// sidechain's shape, the song's sidechain volume).
	Error apply(Context& ctx) override;

	/// @brief Check that `address_` still resolves to a live DOM param (alpha/beta builds); publishes nothing.
	/// @param ctx Edit context.
	void emitEvent(Context& ctx) override;

private:
	/// @brief The write itself, on @p lane, the param apply() found.
	Error write(Context& ctx, const bridge::LaneTarget& lane);

	/// The lane's address. apply() writes model-first through it where it resolves in the project tree; emitEvent
	/// keys on it.
	project::ParamAddress address_;
	int32_t newValue_;
	int32_t pos_;
	int32_t length_;
	/// Engine-only node-pruning hint (not domain intent): forwarded to automation::set_value_possibly_for_region.
	bool mayDeleteNodesInLinearRun_;
	Resolve resolve_;
	Write write_;
	project::WhileRecording whileRecording_;
	/// How a region write joins its neighbours; a scalar write ignores it.
	project::Interpolation interpolation_;
};

/// @brief The lane of the param at @p address, found as @p resolve says; with WRITE or LEARNED, @p address moves to
/// the take the write lands in. Use it at once.
/// @param song    The song holding the owner.
/// @param address The param's address.
/// @param resolve How it is found.
/// @return The lane, or none where the song holds no such param.
std::optional<bridge::LaneTarget> lane_for(::Song& song, project::ParamAddress& address,
                                           SetParamValue::Resolve resolve);

/// Whether the reverb's sidechain copies the param @p lane names: any owner's sidechain shape, the song's or a global
/// effectable's sidechain volume, or a sound's cable from the sidechain to its reverb send.
[[nodiscard]] bool copiedByReverbSidechain(const bridge::LaneTarget& lane);

/// @brief Mark the instrument that owns @p address edited, as a gold knob's write does: an INSTRUMENT owner, or the
/// kit holding a DRUM owner (an audio track is no instrument).
void mark_owner_edited(::Song& song, const project::ParamAddress& address);

} // namespace deluge::edits
