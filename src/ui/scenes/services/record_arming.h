#pragma once

/// @file
/// @brief RECORD's record-arming view: RECORD held 500 ms opens it (or a status pad pressed with RECORD held, at
///        once), its blink steps while it is open, and RECORD's release ends it.
///
/// One state per surface that shows it. The arranger and the automation view's arranger context share the shell's one
/// (`gui::shell_host::shared_record_arming()`, handed over as `bind::Ports::record_arming`), so a RECORD hold begun
/// under one is the hold the other sees, and the view open under one is open under the other. The session and the
/// performance view keep their own, inside their `ClipLaunch`. Pure: no model, and the clock is the caller's.

#include <cstdint>
#include <optional>

namespace deluge::ui::scenes::services {

/// @brief The record-arming view and the RECORD hold that opens it.
class RecordArming {
public:
	/// @brief How long RECORD is held before the view shows.
	static constexpr uint32_t kArmingViewMs = 500;
	/// @brief The view's blink half-period (legacy's fast flash).
	static constexpr uint32_t kArmingBlinkMs = 60;

	/// @brief Told each time the view opens (`true`) or ends (`false`).
	using ChangeHook = void (*)(bool arming);
	/// @brief The hook told each time the view opens or ends; none (the default) for a state no host follows.
	void set_change_hook(ChangeHook hook) { hook_ = hook; }

	/// @brief RECORD pressed (@p on) or released at @p now_ms: a press starts the 500 ms, a release ends them and the
	///        view.
	/// @return Whether the view ended.
	bool record_button(bool on, uint32_t now_ms);
	/// @brief Whether RECORD's press was taken and its release not yet.
	[[nodiscard]] bool record_down() const { return record_down_; }

	/// @brief The view opens at once at @p now_ms (a status pad pressed with RECORD held), its blink stepping.
	void open(uint32_t now_ms);
	/// @brief The view ends, and RECORD's 500 ms with it; RECORD is still held.
	void end();
	/// @brief Everything back to its first state: no hold, no 500 ms, no view, the blink off (a view opened next with
	///        no RECORD press seen opens lit).
	void reset();

	/// @brief Advance to @p now_ms: RECORD's 500 ms open the view when @p may_open, and its blink steps.
	/// @return Whether a repaint is due.
	bool tick(uint32_t now_ms, bool may_open);
	/// @brief When the next timer is due, if one runs: RECORD's 500 ms, or the view's next blink step.
	[[nodiscard]] std::optional<uint32_t> next_due_ms() const;

	[[nodiscard]] bool open_now() const { return open_; }
	/// @brief The blink phase: off as the view opens, flipping every `kArmingBlinkMs` the ticks pass.
	[[nodiscard]] bool blink_on() const { return blink_on_; }

private:
	void set_open(bool open);
	ChangeHook hook_ = nullptr;
	std::optional<uint32_t> record_since_ms_;
	uint32_t next_blink_ms_ = 0;
	bool record_down_ = false;
	bool blink_on_ = false;
	bool open_ = false;
};

} // namespace deluge::ui::scenes::services
