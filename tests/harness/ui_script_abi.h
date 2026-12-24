#pragma once
#include <stdint.h> // not <cstdint>: the host BSP's C17 includes this header

/// @file
/// @brief The UI script parser's C façade, for the host BSP, which is C: the step as C sees it, and the calls that load
/// a script and hand out its steps. `tests/harness/ui_script.h` is the C++ side, and pins these mirrors to its types.

/// @brief Bytes per `.state` line, NUL included -- shared by `deluge::harness::kStateLineBytes`
/// (`tests/harness/snapshot.h`) and the C snapshot writer (`tests/harness/level3/host_snapshot.h`), so the
/// two widen together rather than as two separately-chosen numbers that could silently drift.
#define UI_SCRIPT_STATE_LINE_BYTES 96

/// @brief C mirror of `deluge::harness::StepKind`, for the host BSP, which is C.
///
/// The `static_assert`s of `tests/harness/ui_script.h` pin it to the C++ enum, so the two cannot drift apart silently
/// -- a drift would otherwise misroute every step in the BSP's dispatch switch with no diagnostic.
typedef enum UiScriptStepKind {
	UI_SCRIPT_BOARD = 0,
	UI_SCRIPT_SNAPSHOT = 1,
	UI_SCRIPT_BUTTON = 2,
	UI_SCRIPT_ENCODER = 3,
	UI_SCRIPT_PAD = 4,
	UI_SCRIPT_RELEASED = 5,
	UI_SCRIPT_MODEL = 6,
	UI_SCRIPT_NOTICE = 7,
	UI_SCRIPT_QUIT = 8,
	UI_SCRIPT_MIDI = 9, ///< DIN MIDI input: `text` holds the bytes as hex
} UiScriptStepKind;

/// @brief C mirror of `deluge::harness::Step`, for the host BSP, which is C.
typedef struct UiScriptStep {
	uint32_t at_ms;
	uint8_t kind; ///< a `StepKind` value
	char name[32];
	int32_t a, b, c;
	uint8_t down;
	char text[64];
} UiScriptStep;

#ifdef __cplusplus
extern "C" {
#endif

/// @brief Load and parse the script at \p path, replacing any previously loaded script.
/// @return 0 on success; -1 if the file could not be opened; the 1-based line number of a
/// parse error otherwise.
int ui_script_load(const char* path);

/// @brief Pop the next not-yet-consumed step whose `at_ms` is `<= now_ms`, if any.
///
/// Consumes at most one step per call (the caller polls once per frame until this returns 0).
/// @param now_ms Current harness clock, in milliseconds.
/// @param out Filled in when a step is due; untouched otherwise.
/// @return 1 if a step was due and `*out` was filled in; 0 if none was (either the queue is
/// exhausted, or the next step's time has not yet arrived).
int ui_script_next_due(uint32_t now_ms, UiScriptStep* out);

/// @brief Put the cursor back at the first step of the currently loaded script.
///
/// `ui_script_next_due` consumes what it hands back, so a caller that wants to *inspect* the whole
/// script before running it -- the host BSP validates every step at load, and needs the last
/// `at_ms` to set its own deadline -- would otherwise have to re-read the file from disk just to
/// rewind. Does not re-parse: the steps already in memory are kept exactly as they are.
void ui_script_rewind(void);

#ifdef __cplusplus
}
#endif
