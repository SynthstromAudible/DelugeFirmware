#pragma once
#include "plugin/types/param.h"

import std.compat;

/// @file
/// @brief What the performance scene reads and writes of the song's FX params: a param's knob position at the play
///        position, a write of one as a user edit, and the song's stutter.

namespace deluge::ui::scenes::bind {

/// @brief The song's global-effectable params, by the host chain's plugin id, as the performance view acts on them.
class PerformanceParams {
public:
	virtual ~PerformanceParams() = default;
	/// @brief The song param @p param's knob position (-64..64) at the play position; none when the song has no such
	///        param or its knobs are not on the song.
	[[nodiscard]] virtual std::optional<int32_t> knob_pos(deluge::plugin::ParamId param) const = 0;
	/// @brief Write @p knob_pos to @p param as a user edit (`SetParamValue`, `Write::USER`: its own undo, automation
	///        while recording).
	/// @return Whether the song has the param and took the write.
	virtual bool set_knob_pos(deluge::plugin::ParamId param, int32_t knob_pos) = 0;
	/// @brief End the undo step a column press's writes went into, so the next press starts its own.
	virtual void close_step() = 0;
	/// @brief Fold the writes made while @p on into the history's newest step, as no gesture's: they open no step of
	///        their own, and the newest step's undo takes them back with it. Turned off, the writes since it was turned
	///        on are folded; with no step to fold into, they are held by none.
	virtual void fold_writes(bool on) = 0;
	/// @brief Start or stop the song's stutter.
	virtual void stutter(bool on) = 0;
	/// @brief Whether the song's stutter is running.
	[[nodiscard]] virtual bool stuttering() const = 0;
	/// @brief @p param's name as the song's filter modes name it.
	[[nodiscard]] virtual std::string_view name(deluge::plugin::ParamId param) const = 0;
	/// @brief Whether @p param is the song's stutter rate, quantized, with the knobs on the song.
	[[nodiscard]] virtual bool quantized_stutter(deluge::plugin::ParamId param) const = 0;
	/// @brief The number the FX display shows for @p param at @p knob_pos (main's `View::calculateKnobPosForDisplay`).
	[[nodiscard]] virtual int32_t display_value(deluge::plugin::ParamId param, int32_t knob_pos) const = 0;
	/// @brief How many undos and redos the song has had: a change tells the view's columns to follow the song again.
	[[nodiscard]] virtual uint32_t undo_generation() const = 0;
};

} // namespace deluge::ui::scenes::bind
