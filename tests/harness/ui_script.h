#pragma once
#include "harness/ui_script_abi.h"

#include <memory>
#include <optional>
#include <string_view>
import deluge.base.containers.fixed_vector;

namespace deluge::harness {

/// @brief Which field of `Step` a parsed line filled in.
enum class StepKind : uint8_t { Board, Snapshot, Button, Encoder, Pad, Released, Model, Notice, Quit, Midi };

/// @brief One parsed line of a UI test script.
///
/// `name`/`text` are silently truncated (not rejected) if a script's token doesn't fit --
/// scripts are hand-written fixtures the author controls, so a truncation is a copy/paste
/// mistake to notice in a golden diff, not a value worth spending a `ParseError` on. A script
/// relying on more than 31/63 significant characters would collide silently; keep names and
/// notice args shorter than that.
struct Step {
	uint32_t at_ms = 0;
	StepKind kind = StepKind::Board;
	char name[32] = {}; ///< snapshot name / button name / role name / dirty name / notice kind
	int32_t a = 0, b = 0, c = 0;
	bool down = false;
	char text[64] = {}; ///< board spec, notice arg, midi bytes as hex
};

/// @brief A parse failure, with the 1-based source line it occurred on.
struct ParseError {
	uint16_t line = 0;
	char message[64] = {};
};

/// @brief Result of `parse_script`: either every step, or the first error.
struct ScriptResult {
	/// Every parsed step. About 500 KB at this capacity, so a result lives on the heap (`parse_script`).
	base::containers::FixedVector<Step, 4096> steps;
	std::optional<ParseError> error;
};

/// @brief Parse a UI test script (`<at_ms> <command> <args...>`, `#` comments, one
/// step per line) into its steps.
///
/// Unknown commands are errors, not warnings. Times must be non-decreasing. Stops at the first
/// error and reports its (1-based) line number.
/// @param text Full script text.
/// @return The steps or the first error, on the heap: a script of 4096 steps is too large for a stack.
[[nodiscard]] std::unique_ptr<ScriptResult> parse_script(std::string_view text);

} // namespace deluge::harness

static_assert(static_cast<uint8_t>(deluge::harness::StepKind::Board) == UI_SCRIPT_BOARD);
static_assert(static_cast<uint8_t>(deluge::harness::StepKind::Snapshot) == UI_SCRIPT_SNAPSHOT);
static_assert(static_cast<uint8_t>(deluge::harness::StepKind::Button) == UI_SCRIPT_BUTTON);
static_assert(static_cast<uint8_t>(deluge::harness::StepKind::Encoder) == UI_SCRIPT_ENCODER);
static_assert(static_cast<uint8_t>(deluge::harness::StepKind::Pad) == UI_SCRIPT_PAD);
static_assert(static_cast<uint8_t>(deluge::harness::StepKind::Released) == UI_SCRIPT_RELEASED);
static_assert(static_cast<uint8_t>(deluge::harness::StepKind::Model) == UI_SCRIPT_MODEL);
static_assert(static_cast<uint8_t>(deluge::harness::StepKind::Notice) == UI_SCRIPT_NOTICE);
static_assert(static_cast<uint8_t>(deluge::harness::StepKind::Quit) == UI_SCRIPT_QUIT);
static_assert(static_cast<uint8_t>(deluge::harness::StepKind::Midi) == UI_SCRIPT_MIDI);
