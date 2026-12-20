#pragma once
#include "base/notify/dirty_set.h"
#include "base/notify/notice_queue.h"
#include "harness/snapshot.h"
#include "harness/ui_script.h"
#include "libdeluge/board.h"
#include "libdeluge/control_surface.h"
#include "support/mocks/fake_surfaces.h"
#include "ui/shell/notices.h"
#include "ui/shell/profile.h"
#include "ui/shell/profiles/deluge.h"
#include "ui/shell/router.h"
#include "ui/shell/scene.h"
#include "ui/shell/shell.h"

#include "support/golden_update.h"
#include "ui/shell/surfaces.h"
#include "ui/widgets/core/input.h"
#include "ui/widgets/core/led_frame.h"
#include "ui/widgets/core/metrics.h"
#include "ui/widgets/grid/frame.h"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <memory>
#include <optional>
#include <set>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

#include "cppspec.hpp"

import deluge.ui.gfx.grid.pad_grid;

#ifndef UI_SCRIPTS_DIR
#error "UI_SCRIPTS_DIR must be defined by CMake"
#endif
#ifndef GOLDEN_ROOT
#error "GOLDEN_ROOT must be defined by CMake (deluge_golden_root, tests/support/cmake/golden.cmake)"
#endif
#ifndef UI_GOT_DIR
#error "UI_GOT_DIR must be defined by CMake"
#endif

/// Level 2 of the UI test harness: drive the real `Shell` over `FakeSurfaceSet` from a
/// UI script, write `.pbm`/`.state` snapshots, and diff them against the recorded goldens.
namespace uitest {

using deluge::harness::ParseError;
using deluge::harness::StateLines;
using deluge::harness::Step;
using deluge::harness::StepKind;
using deluge::ui::shell::BoardProfile;
using deluge::ui::shell::ButtonId;
using deluge::ui::shell::SceneId;
using deluge::ui::shell::SceneRegistry;
using deluge::ui::shell::Services;
using deluge::ui::shell::Shell;
using deluge::ui::shell::ShellConfig;

/// @brief What one `run_script` call is parameterised by.
///
/// The clock is entirely the script's: `tick_ms` is the step between `Shell::tick` calls and the
/// only unit of time the run knows (there is no wall clock in the UI). `ShellConfig::seed` is
/// left at its 0 default, which is what the harness seeds every random element from.
///
/// @par The three hooks, and why a script alone cannot express them
///
/// A script is a list of board events, and three things this stack's scenes depend on are not
/// board events at all. Each is a `std::function` a caller may leave empty, and an empty one is
/// exactly the behaviour of a script that needs none of them:
///
///   * `config` -- the `ShellConfig` the run's `Shell` is built with. Without it the default would apply,
///   `screensaver_idle_ms` would be 0, and
///     `shell::Screensaver` would be **off in every level-2 script** (`ui/shell/screensaver.h`:
///     "`idle_ms == 0` disables the service outright"). Nothing a script can type turns it on.
///   * `after_construct` -- run once, after the `Shell` exists and before `init()`/`boot()`.
///     `ui::scenes::services::ModKnobs`, `GlobalControls` and `MidiLearn` are each constructed from
///     `SceneStack&` and `InputLowering&`, and the only instances of those two are the ones the
///     `Shell` **owns** (`ui/shell/shell.h`'s `stack_`, `lowering_`) -- so a real service cannot be
///     built until the shell it serves already exists. This hook is where a caller closes that
///     loop: construct the three here over `shell.stack()`/`shell.lowering()` and install them
///     with `Shell::set_services`, which is what an application's own boot does. See
///     `tests/integration/ui/scenes/support/real_services.h`'s `RealServices` for the shape.
///   * `before_tick` -- run immediately before each `Shell::tick`, with that tick's clock. The stand-in for a model
///     that moves on its own: `overlay::CountInScene` is a **poll** of `playbackHandler.count_in_visual()`
///     (`ui/scenes/overlay/count_in_scene.h`), and the only thing that moves that number is
///     `PlaybackHandler::actionSwungTick`'s count-in branch, which needs a running `AudioEngine` a spec process does
///     not have. `tests/integration/ui/scenes/count_in_spec.cpp` writes the field directly for the same reason; this is
///     that, at level 2.
struct RunOptions {
	/// Milliseconds between successive `Shell::tick` calls.
	uint32_t tick_ms = 10;
	/// The board the `FakeSurfaceSet` is sized from; a `board` step in the script overrides it.
	const DelugeBoard* board = &deluge::ui::shell::kDelugeBoard;
	/// The profile whose button matrix, encoder order and LED table the script's names resolve
	/// through, and which the shell is built with.
	const BoardProfile* profile = &deluge::ui::shell::deluge_profile();
	/// What to put on the stack before the first tick: `Shell::init(*initial_scene)` when set,
	/// otherwise `Shell::boot()` -- the default boot path, which pushes nothing and leaves the
	/// panel blank until a script's own steps put something up.
	std::optional<SceneId> initial_scene;
	/// The two-registry run. When set, `expect_script_goldens` runs the script
	/// TWICE -- once against `registry` (its own parameter), once against `*second_registry` --
	/// into sibling `got/` trees, and diffs those two trees against EACH OTHER (byte-for-byte,
	/// with an extra/missing-file check) instead of against the recorded goldens. This checks
	/// that "the same script produces the same snapshots" against two scene tables: one script, nothing to record
	/// ahead of time.
	const SceneRegistry* second_registry = nullptr;
	/// The `ShellConfig` the run's `Shell` is built with; `seed` stays at its 0 default unless a
	/// caller sets it. See the class doc.
	ShellConfig config{};
	/// Called once with the run's `Shell`, after it is constructed and before `init()`/`boot()`.
	/// See the class doc.
	std::function<void(Shell&)> after_construct;
	/// Called with each tick's clock, immediately before that `Shell::tick` and after the steps
	/// due at that clock have been applied. See the class doc.
	std::function<void(uint32_t)> before_tick;
};

/// @brief What one `run_script` call produced.
///
/// `error` carries both parse failures (an unknown *command*) and run failures (an unknown button,
/// encoder role, notice kind or `Dirty` name -- names the parser cannot check, because it has no
/// board profile). Both are `ParseError`s, deliberately: the two are indistinguishable to the
/// person reading the failure -- a script line naming something that does not exist -- and a
/// second error type would only make every caller test two fields to ask one question. The `line`
/// is the script's own 1-based source line in both cases; a line number of 0 means the failure belongs to no
/// script line at all (a bad `tick_ms`, or a snapshot that could not be written).
struct RunResult {
	/// How many `snapshot` steps were written.
	uint32_t snapshots = 0;
	/// The first parse or run failure, if any; the run stops there and writes nothing further.
	std::optional<ParseError> error;
	/// One line per applied step, for a failing spec to print.
	std::string log;
};

namespace detail {

/// @brief The 1-based source line of the step at \p index.
///
/// `Step` does not carry its own line number, and the parser needs none -- it reports the line of
/// the *first* failure and stops. A run failure happens later, so the line is recovered the way
/// the parser assigned it: one step per significant line, a line being significant when anything
/// survives stripping its `#` comment and surrounding whitespace.
/// @note O(script length) per call, so reporting a failure is O(n^2) overall. Deliberate, and not
/// worth "optimising": the parser caps a script at 256 steps, and this runs at most once per step.
/// @param text  The script text the steps were parsed from.
/// @param index The step's index in the parsed vector.
/// @return The 1-based line number, or 0 if the script has fewer significant lines than that.
inline uint16_t line_of_step(std::string_view text, size_t index) {
	size_t significant = 0;
	uint16_t line_no = 0;
	for (size_t pos = 0; pos <= text.size();) {
		const size_t nl = text.find('\n', pos);
		std::string_view line = text.substr(pos, nl == std::string_view::npos ? std::string_view::npos : nl - pos);
		line_no++;
		if (const size_t hash = line.find('#'); hash != std::string_view::npos) {
			line = line.substr(0, hash);
		}
		const size_t first = line.find_first_not_of(" \t\r");
		if (first != std::string_view::npos && significant++ == index) {
			return line_no;
		}
		if (nl == std::string_view::npos) {
			break;
		}
		pos = nl + 1;
	}
	return 0;
}

/// @brief Build a `ParseError` for \p message on \p line.
/// @param line    1-based source line.
/// @param message The failure text; truncated to fit `ParseError::message`.
/// @return The error.
inline ParseError make_error(uint16_t line, std::string_view message) {
	ParseError e;
	e.line = line;
	const size_t n = std::min(message.size(), sizeof(e.message) - 1);
	std::memcpy(e.message, message.data(), n);
	e.message[n] = '\0';
	return e;
}

/// @brief The name of \p kind, for `RunResult::log`.
/// @param kind The step kind.
/// @return A static, NUL-terminated name; the script command that produces the step.
inline const char* step_kind_name(StepKind kind) {
	switch (kind) {
	case StepKind::Board:
		return "board";
	case StepKind::Snapshot:
		return "snapshot";
	case StepKind::Button:
		return "button";
	case StepKind::Encoder:
		return "encoder";
	case StepKind::Pad:
		return "pad";
	case StepKind::Released:
		return "released";
	case StepKind::Model:
		return "model";
	case StepKind::Notice:
		return "notice";
	case StepKind::Midi:
		return "midi";
	case StepKind::Quit:
		return "quit";
	}
	return "?";
}

/// @brief The `ButtonId` whose `button_name()` is \p name.
/// @param name The script's button name.
/// @return The id, or `std::nullopt` when no button is named that.
inline std::optional<ButtonId> button_by_name(std::string_view name) {
	for (uint8_t i = 1; i < static_cast<uint8_t>(ButtonId::Count); i++) {
		const ButtonId b = static_cast<ButtonId>(i);
		if (const char* n = deluge::ui::shell::button_name(b); n != nullptr && name == n) {
			return b;
		}
	}
	return std::nullopt;
}

/// @brief Where \p b sits in \p profile's button matrix.
/// @param profile The board profile.
/// @param b       The button to locate.
/// @param x       Set to the matrix column on success.
/// @param y       Set to the matrix row on success.
/// @return False when the profile's matrix does not carry \p b at all.
inline bool matrix_of(const BoardProfile& profile, ButtonId b, uint8_t& x, uint8_t& y) {
	for (size_t i = 0; i < profile.button_by_matrix.size(); i++) {
		if (profile.button_by_matrix[i] == b) {
			x = static_cast<uint8_t>(i % profile.button_cols);
			y = static_cast<uint8_t>(i / profile.button_cols);
			return true;
		}
	}
	return false;
}

/// @brief The `EncoderRole` named \p name.
///
/// `EncoderRole` has no name table in `src/ui` (nothing in the firmware prints one), so the
/// harness carries its own, in the enum's declaration order.
/// @param name The script's role name.
/// @return The role, or `std::nullopt` when no role is named that.
inline std::optional<deluge::ui::widgets::core::EncoderRole> encoder_role_by_name(std::string_view name) {
	static constexpr const char* kNames[] = {"Select", "Horizontal", "Vertical", "GoldUpper", "GoldLower", "Tempo"};
	static_assert(sizeof(kNames) / sizeof(kNames[0])
	              == static_cast<size_t>(deluge::ui::widgets::core::EncoderRole::Count));
	for (size_t i = 0; i < sizeof(kNames) / sizeof(kNames[0]); i++) {
		if (name == kNames[i]) {
			return static_cast<deluge::ui::widgets::core::EncoderRole>(i);
		}
	}
	return std::nullopt;
}

/// @brief Which board encoder index \p role is wired to in \p profile.
/// @param profile The board profile.
/// @param role    The role to locate.
/// @return The index, or `std::nullopt` when the profile does not wire that role.
inline std::optional<uint8_t> encoder_index_of(const BoardProfile& profile,
                                               deluge::ui::widgets::core::EncoderRole role) {
	for (size_t i = 0; i < profile.encoder_by_index.size(); i++) {
		if (profile.encoder_by_index[i] == role) {
			return static_cast<uint8_t>(i);
		}
	}
	return std::nullopt;
}

/// @brief The `Dirty` fact named \p name.
///
/// The name table lives here rather than in `src/base/notify`: it exists only so a *test script* can
/// spell a fact, and the firmware never prints one.
/// @param name The script's `Dirty` name.
/// @return The fact, or `std::nullopt` when no fact is named that.
inline std::optional<deluge::base::notify::Dirty> dirty_by_name(std::string_view name) {
	using deluge::base::notify::Dirty;
	static constexpr const char* kNames[] = {
	    "GridMain",      "GridSidebar",        "Oled",          "ClipContent",     "NoteRows",       "SampleReady",
	    "PlaybackState", "SongSwapped",        "OutputChanged", "ParamAutomation", "ModTarget",      "SelectedDrum",
	    "MidiLearn",     "StemExportFinished", "RowColours",    "FillMode",        "ClipNavigation", "ClipArming",
	    "ViewLeds",      "PlayedAutomation",   "TickSquares",
	};
	static_assert(sizeof(kNames) / sizeof(kNames[0]) == static_cast<size_t>(Dirty::Count));
	for (size_t i = 0; i < sizeof(kNames) / sizeof(kNames[0]); i++) {
		if (name == kNames[i]) {
			return static_cast<Dirty>(i);
		}
	}
	return std::nullopt;
}

/// @brief The `Notice::Kind` named \p name, matching `shell::notice_kind_name`'s spelling.
/// @param name The script's kind name.
/// @return The kind, or `std::nullopt` when no kind is named that.
inline std::optional<deluge::base::notify::Notice::Kind> notice_kind_by_name(std::string_view name) {
	using Kind = deluge::base::notify::Notice::Kind;
	for (uint8_t i = 0; i <= static_cast<uint8_t>(Kind::CancelNotification); i++) {
		if (name == deluge::ui::shell::notice_kind_name(static_cast<Kind>(i))) {
			return static_cast<Kind>(i);
		}
	}
	return std::nullopt;
}

/// @brief The name of the LED a `LedFrame` entry declares.
///
/// `LedId` values equal `ButtonId` values for every LED under a button (the rule `ui/shell/leds.h` states,
/// which `Shell::derive_leds` relies on to index the board's LED arrays by the id itself), so the
/// declaration keys straight into `button_name()` -- no board-profile table to reverse.
/// @param id The declared LED.
/// @return The button's name, or the id's digits when it names no button.
inline std::string led_name(deluge::ui::widgets::core::LedId id) {
	if (const char* n = deluge::ui::shell::button_name(static_cast<ButtonId>(id)); n != nullptr) {
		return n;
	}
	return std::to_string(static_cast<unsigned>(static_cast<uint8_t>(id)));
}

/// @brief The `.state` text for the current moment: the shell's own lines plus the fake's pads,
///        LEDs, knob indicators and the pad flashes sent since the previous snapshot, all through the harness's
///        builders so the harness's category ordering applies to the whole file rather than to each half separately.
/// @param shell The shell to ask for scene/lock/notice lines.
/// @param fake  The surfaces to read pads, LEDs, indicators and flashes from; its
///              `flashes_reported` advances past the flashes reported here.
/// @param overflowed Set to true when more than 256 lines were produced (a line was dropped
/// entirely, not merely truncated) -- see `StateLines::overflowed`. Left false otherwise.
/// @return The sorted `.state` text.
inline std::string state_text(const Shell& shell, FakeSurfaceSet& fake, bool& overflowed) {
	StateLines lines;
	const std::string shell_lines = shell.state_lines();
	for (size_t pos = 0; pos < shell_lines.size();) {
		const size_t nl = shell_lines.find('\n', pos);
		// The `npos` branch is not dead code guarding an impossible input: `state_lines()`
		// newline-terminates every line today, but nothing asserts that, and without this the
		// `pos = nl + 1` below would wrap to 0 and re-add the whole string until `StateLines`
		// filled -- a future edit to `state_lines()` would surface as a hanging test.
		if (nl == std::string::npos) {
			lines.add(std::string_view{shell_lines}.substr(pos));
			break;
		}
		lines.add(std::string_view{shell_lines}.substr(pos, nl - pos));
		pos = nl + 1;
	}
	if (fake.grid().grid_storage) {
		const deluge::ui::gfx::grid::PadGrid& g = fake.grid().grid();
		for (uint8_t y = 0; y < g.dims().rows; y++) {
			for (uint8_t x = 0; x < g.dims().cols(); x++) {
				const deluge::ui::gfx::Color& c = g.at(x, y);
				deluge::harness::add_pad_line(lines, x, y, c.r, c.g, c.b);
			}
		}
	}
	// Read from `LedSurface::frame` -- this tick's *declarations*, as `Shell::derive_leds` composed
	// them -- rather than from the fake's `set_led` shadow. The shadow only ever holds the boolean
	// `flush` resolved the declaration to against this tick's clock, which cannot tell a lit LED
	// from a blinking one that happens to be in its on phase; the snapshot format asks for
	// `led <Name> blink <period>`, and the period exists only here. Same `LedSurface` object the
	// shell writes (`fake` *is* `shell.surfaces()`), reached through the fake because
	// `SurfaceSet::leds()` is non-const.
	for (const auto& [id, state] : fake.leds().frame.entries()) {
		switch (state.kind) {
		case deluge::ui::widgets::core::LedState::Kind::Off:
			break; // An LED declared off is not shown at all -- only lit/blinking ones are.
		case deluge::ui::widgets::core::LedState::Kind::On:
			deluge::harness::add_led_line(lines, led_name(id), false, 0);
			break;
		case deluge::ui::widgets::core::LedState::Kind::Blink:
			deluge::harness::add_led_line(lines, led_name(id), true, state.period_ms);
			break;
		case deluge::ui::widgets::core::LedState::Kind::Shared:
			// The shared phase's toggle period, so a snapshot names the rate.
			deluge::harness::add_led_line(lines, led_name(id), true,
			                              state.rate == deluge::ui::widgets::core::BlinkRate::Fast
			                                  ? deluge::ui::widgets::core::kFastFlashTime
											  : deluge::ui::widgets::core::kFlashTime);
			break;
		}
	}
	// `i` is an `IndicatorId` value, and that enum is `{Lower = 0, Upper = 1}` (see the ordering
	// note on it) -- so index 1, not 0, is the upper knob. The `.state` name has to be the physical
	// knob, or a level-2 snapshot would disagree with the level-3 one for the same screen.
	for (uint8_t i = 0; i < 2; i++) {
		if (const deluge::ui::widgets::core::KnobIndicator* k = fake.indicator(i); k != nullptr) {
			deluge::harness::add_indicator_line(lines, i == 1, k->levels);
		}
	}
	// A pad flash is an event, not a pixel, so a snapshot reports the set flashed since the previous
	// one -- the level-2 twin of the emulator backend (`tools/ui_flows/backends/emu.py`) keeping the flashes of a
	// window.
	std::set<std::string> flashes;
	for (size_t i = fake.flashes_reported; i < fake.flashes_sent.size(); i++) {
		const deluge::ui::widgets::grid::PadFlash& f = fake.flashes_sent[i];
		flashes.insert("flash " + std::to_string(f.x) + " " + std::to_string(f.y) + " "
		               + std::to_string(static_cast<unsigned>(f.colour)));
	}
	fake.flashes_reported = fake.flashes_sent.size();
	for (const std::string& line : flashes) {
		lines.add(line);
	}
	overflowed = lines.overflowed;
	return lines.sorted_text();
}

/// @brief Somewhere for a `board` step's parsed panel list to live.
///
/// Caller-owned rather than a function-local `static`: two runs in one process would otherwise
/// share one descriptor array, which is exactly the kind of process-global mutable state
/// `run_script` goes out of its way to drain at the top of every run.
struct BoardStorage {
	DelugeDisplayDesc descs[deluge::ui::shell::kMaxOled]{};
	DelugeBoard board{};
};

/// @brief Parse a `board` step's spec (`128x48+5,128x64+0`) into a `DelugeBoard` over caller-owned
///        storage, so a script can size the surfaces for a board whose BSP does not exist.
///
/// Every field but the display list is inherited from \p base: the spec's own words are only ever
/// "which panels", exactly as `DELUGE_HOST_DISPLAYS` is at level 3.
/// @param base The board to start from.
/// @param spec The comma-separated `WxH+top` list.
/// @param out  Filled in on success; untouched otherwise. Caller-owned, and it must outlive the
///             `SurfaceSet::build()` call that reads it (nothing keeps the pointer past that).
/// @return False when the spec is malformed or names no panels.
inline bool board_from_spec(const DelugeBoard& base, std::string_view spec, BoardStorage& out) {
	DelugeDisplayDesc* const descs = out.descs;
	size_t n = 0;
	for (size_t pos = 0; pos <= spec.size() && n < deluge::ui::shell::kMaxOled;) {
		const size_t comma = spec.find(',', pos);
		const std::string one{spec.substr(pos, comma == std::string_view::npos ? std::string_view::npos : comma - pos)};
		unsigned w = 0, h = 0, top = 0;
		if (std::sscanf(one.c_str(), "%ux%u+%u", &w, &h, &top) != 3 || w == 0 || h == 0) {
			return false;
		}
		descs[n++] = DelugeDisplayDesc{static_cast<uint16_t>(w), static_cast<uint16_t>(h), static_cast<uint8_t>(top)};
		if (comma == std::string_view::npos) {
			break;
		}
		pos = comma + 1;
	}
	if (n == 0) {
		return false;
	}
	out.board = base;
	out.board.displays = descs;
	out.board.display_count = static_cast<uint8_t>(n);
	out.board.display_width = descs[0].width;
	out.board.display_height = descs[0].height;
	return true;
}

/// @brief The first file that differs (or is missing on one side) between two snapshot trees, in
///        sorted order over the union of both directories' names.
///
/// The two-registry run: "the same script produces the same snapshots" is checked by
/// running it twice and diffing the two `got/` trees against each other, not against a golden --
/// there is nothing to record ahead of time when the whole point is that two *sources* must agree
/// with each other. Sorted union, not a plain zip, so a file present on only one side is caught
/// the same way a byte-different one is, and the name reported is always the alphabetically first
/// disagreement rather than whichever `directory_iterator` happens to visit first.
/// @param a First snapshot directory.
/// @param b Second snapshot directory.
/// @return The first differing filename, or an empty string when the trees are identical (same
///         file set, byte-identical contents).
inline std::string first_mismatch(const std::filesystem::path& a, const std::filesystem::path& b) {
	namespace fs = std::filesystem;
	std::vector<std::string> names;
	for (const fs::path& dir : {a, b}) {
		if (!fs::is_directory(dir)) {
			continue;
		}
		for (const fs::directory_entry& e : fs::directory_iterator(dir)) {
			names.push_back(e.path().filename().string());
		}
	}
	std::sort(names.begin(), names.end());
	names.erase(std::unique(names.begin(), names.end()), names.end());
	for (const std::string& file : names) {
		std::ifstream ai(a / file);
		std::stringstream at;
		at << ai.rdbuf();
		std::ifstream bi(b / file);
		std::stringstream bt;
		bt << bi.rdbuf();
		if (!ai.good() || !bi.good() || at.str() != bt.str()) {
			return file;
		}
	}
	return {};
}

/// @brief "line <n>: <message>" for a run that stopped on an error; empty for one that ran to completion.
/// @param run The run.
/// @return The error, or an empty string.
inline std::string error_text(const RunResult& run) {
	return run.error ? "line " + std::to_string(run.error->line) + ": " + run.error->message : std::string{};
}

} // namespace detail

/// @brief Run \p script_text against a fresh `Shell` over a fresh `FakeSurfaceSet`, writing every
///        `snapshot` step's files into \p out_dir.
///
/// The clock is the script's: `t` starts at 0 and advances by `opts.tick_ms`; every step whose
/// `at_ms` has been reached is applied *before* `tick(t)`, and a `snapshot` step's files are
/// written *after* it, so a snapshot always shows the frame the steps at or before its own time
/// produced. The run ends after the last step's time, or at a `quit` step.
///
/// The two process-global model channels (`notify::dirty()`, `notify::notices()`) are drained
/// before the first tick: they outlive any one `Shell`, and a fact another spec left behind would
/// otherwise land in this run's first frame.
/// @param script_text The script.
/// @param registry    The application's scene table.
/// @param services    The shell's services.
/// @param out_dir     Directory to write snapshots into; created if missing.
/// @param opts        Clock, board, profile, initial scene, `ShellConfig` and the two hooks.
/// @return What was written, or the first parse/run failure (in which case nothing was written).
inline RunResult run_script(std::string_view script_text, const SceneRegistry& registry, Services services,
                            std::string_view out_dir, RunOptions opts = {}) {
	RunResult result;
	if (opts.tick_ms == 0) {
		// `t += 0` never advances and the `t >= last_ms` break only fires for an empty script, so
		// without this the run hangs rather than saying what is wrong. Line number 0: not a script fault.
		result.error = detail::make_error(0, "tick_ms must be greater than zero");
		return result;
	}
	const std::unique_ptr<deluge::harness::ScriptResult> parsed = deluge::harness::parse_script(script_text);
	if (parsed->error) {
		result.error = *parsed->error;
		return result;
	}

	// A `board` step names the panel set the surfaces are *built* from, so it is read before the
	// `FakeSurfaceSet` exists rather than applied inside the loop -- there is no way to re-size a
	// live surface pool, and a `board` step is only valid "at 0 ms" for exactly that reason.
	// Declared here, not inside the scan: `FakeSurfaceSet`'s constructor reads through it, so it
	// must outlive that call.
	detail::BoardStorage board_storage;
	const DelugeBoard* board = opts.board;
	for (size_t i = 0; i < parsed->steps.size(); i++) {
		const Step& s = parsed->steps[i];
		if (s.kind != StepKind::Board) {
			continue;
		}
		if (s.at_ms != 0) {
			result.error = detail::make_error(detail::line_of_step(script_text, i), "board is only allowed at 0 ms");
			return result;
		}
		if (!detail::board_from_spec(*opts.board, s.text, board_storage)) {
			result.error = detail::make_error(detail::line_of_step(script_text, i), "unparseable board spec");
			return result;
		}
		board = &board_storage.board;
	}

	deluge::base::notify::dirty().drain();
	for (deluge::base::notify::Notice drop; deluge::base::notify::notices().pop(drop);) {}

	FakeSurfaceSet fake{*board, *opts.profile};
	const ShellConfig config = opts.config;
	Shell shell{fake, *opts.profile, registry, services, config};
	// **Every scene this run pushes gets its `on_exit` before the run returns.** A `Shell` is
	// per-call but the scenes it drives are process-wide singletons, so a script that ends
	// mid-navigation -- which every one of them does, that being what a script is -- leaves the top
	// scene believing it is still open. That is harmless while every scriptable scene refuses on
	// `SceneId::arg` or model state alone, but not for `recorder.txt`: `RecorderScene::on_enter`
	// refuses outright on its own leaked `recorder_` and `setup_recording` publishes a live foreground
	// recording that nine other subsystems read (`AudioEngine::setForegroundRecording`), so without
	// this the *next* script in the process opened onto a refusal and every spec after it saw the
	// device as recording.
	//
	// A destructor rather than a line before each `return`: there are eight of those, three of them
	// error paths, and an error path is exactly when the stack is most likely to be somewhere
	// strange. Popping unconditionally, not "if something looks wrong" -- the same
	// assert-then-clear-free teardown `recorder_scene_spec.cpp`'s `~Rig` uses one layer up, for the
	// same reason.
	//
	// @warning **This runs BEFORE the caller's post-run assertions, and `on_exit` is allowed to
	//          clear the very state those assertions read.** Five shipped scenes do:
	//          `MarkerScene::on_exit` drops the held-marker gesture, `BrowserScene::on_exit` zeroes
	//          `ctx_`, resets `searching_`/`pending_` and takes the listing result,
	//          `RecorderScene::on_exit` aborts a live recorder and unpublishes the foreground
	//          recording, and `RenameScene`/`ContextMenuScene` zero their own `ctx_`. What makes
	//          this guard safe is narrower than "nothing clears anything": **every committed script either
	//          ends with nothing but `MenuScene` on the stack -- and `MenuScene` overrides no
	//          `on_exit` at all -- or closes its own scene before `quit`, so that scene's `on_exit`
	//          has already run inside the run and the caller is asserting about a scene it can see
	//          was shut down.** `browser.txt`, `marker.txt` and `recorder.txt` all end on a BACK
	//          that closes the scene, and their goldens show the menu underneath again, which is
	//          the evidence. A future script that ends with a state-clearing scene still up would
	//          have its post-run assertions read the cleared state, not the state the last frame
	//          showed; assert against the golden, or make the script close the scene.
	struct StackTeardown {
		Shell& shell;
		~StackTeardown() {
			while (shell.stack().depth() > 0) {
				shell.stack().pop(deluge::ui::shell::SceneKind::Null);
			}
		}
	} teardown{shell};
	// Before the first push, so a service that reacts to the stack sees it grow from empty exactly
	// as the application's would. Caller-owned: whatever this installs must outlive the run, and
	// nothing here unwires it -- see `RunOptions::after_construct`.
	if (opts.after_construct) {
		opts.after_construct(shell);
	}
	if (opts.initial_scene) {
		shell.init(*opts.initial_scene);
	}
	else {
		shell.boot();
	}

	uint32_t last_ms = 0;
	for (const Step& s : parsed->steps) {
		last_ms = std::max(last_ms, s.at_ms);
	}

	size_t next = 0;
	bool quit = false;
	for (uint32_t t = 0;; t += opts.tick_ms) {
		std::vector<std::string> due_snapshots;
		for (; next < parsed->steps.size() && parsed->steps[next].at_ms <= t; next++) {
			const Step& s = parsed->steps[next];
			const uint16_t line = detail::line_of_step(script_text, next);
			result.log += std::to_string(t) + " " + detail::step_kind_name(s.kind) + " " + s.name + "\n";
			switch (s.kind) {
			case StepKind::Midi:
				result.error = detail::make_error(line, "midi is an app-level step: a level-2 run has no MIDI input");
				return result;
			case StepKind::Board:
				break; // already applied, above
			case StepKind::Snapshot:
				due_snapshots.emplace_back(s.name);
				break;
			case StepKind::Button: {
				const std::optional<ButtonId> b = detail::button_by_name(s.name);
				if (!b) {
					result.error = detail::make_error(line, "unknown button");
					return result;
				}
				uint8_t x = 0, y = 0;
				if (!detail::matrix_of(*opts.profile, *b, x, y)) {
					result.error = detail::make_error(line, "button not in this board's matrix");
					return result;
				}
				shell.on_board_event(
				    DelugeInputEvent{DELUGE_EVENT_BUTTON, x, y, static_cast<int16_t>(s.down ? 255 : 0)}, t);
				break;
			}
			case StepKind::Encoder: {
				const std::optional<deluge::ui::widgets::core::EncoderRole> role = detail::encoder_role_by_name(s.name);
				if (!role) {
					result.error = detail::make_error(line, "unknown encoder role");
					return result;
				}
				const std::optional<uint8_t> index = detail::encoder_index_of(*opts.profile, *role);
				if (!index) {
					result.error = detail::make_error(line, "encoder not on this board");
					return result;
				}
				// Computed wide and range-checked, never narrowed on faith: `on_encoder_edges`
				// takes an `int8_t`, so at the default 2 edges/detent a `+64` would wrap to -128
				// and turn a script asking for 64 detents clockwise into 64 anticlockwise. A
				// script that asks for more than the API can carry is a script to fix, not a
				// direction to silently reverse.
				const int32_t edges = s.a * static_cast<int32_t>(config.lowering.edges_per_detent);
				if (edges < -128 || edges > 127) {
					result.error = detail::make_error(line, "too many detents for one on_encoder_edges call");
					return result;
				}
				shell.on_encoder_edges(*index, static_cast<int8_t>(edges), t);
				break;
			}
			case StepKind::Pad: {
				// A typo'd coordinate should be an error naming the line here, exactly as
				// host_script.c's validate_script rejects the same thing at load: without
				// this, a negative `s.a`/`s.b` narrows to a large positive `uint8_t` and is handed
				// to the shell's matrix handler to do something undefined with, rather than being
				// caught the way `unknown button` etc. already are.
				const bool has_grid = fake.grid().grid_storage.has_value();
				const deluge::ui::gfx::grid::GridDimensions dims =
				    has_grid ? fake.grid().grid().dims() : deluge::ui::gfx::grid::GridDimensions{};
				if (!has_grid || s.a < 0 || s.a >= dims.cols() || s.b < 0 || s.b >= dims.rows) {
					result.error = detail::make_error(line, "pad coordinate off the grid");
					return result;
				}
				// `Step::down` is deliberately unread: the parser already folds `up` into velocity
				// 0 (`tests/harness/ui_script.cpp`'s `pad ... up` parse), which is exactly what `DELUGE_EVENT_PAD`'s
				// `value` means ("0 = release", `control_surface.h`), so the two would say the same thing twice.
				shell.on_board_event(DelugeInputEvent{DELUGE_EVENT_PAD, static_cast<uint8_t>(s.a),
				                                      static_cast<uint8_t>(s.b), static_cast<int16_t>(s.c)},
				                     t);
				break;
			}
			case StepKind::Released:
				shell.on_board_event(DelugeInputEvent{DELUGE_EVENT_NO_PRESSES, 0, 0, 0}, t);
				break;
			case StepKind::Model: {
				const std::optional<deluge::base::notify::Dirty> d = detail::dirty_by_name(s.name);
				if (!d) {
					result.error = detail::make_error(line, "unknown Dirty name");
					return result;
				}
				// `raise_clip` is the per-clip form; every other fact has no clip index to carry,
				// and `DirtySet::raise_clip` would just raise the coarse fact anyway.
				if (*d == deluge::base::notify::Dirty::ClipContent || *d == deluge::base::notify::Dirty::NoteRows) {
					deluge::base::notify::dirty().raise_clip(*d, static_cast<uint16_t>(s.a));
				}
				else {
					deluge::base::notify::dirty().raise(*d);
				}
				break;
			}
			case StepKind::Notice: {
				const std::optional<deluge::base::notify::Notice::Kind> k = detail::notice_kind_by_name(s.name);
				if (!k) {
					result.error = detail::make_error(line, "unknown notice kind");
					return result;
				}
				deluge::base::notify::Notice n;
				n.kind = *k;
				if (*k == deluge::base::notify::Notice::Kind::Error) {
					n.error_code = static_cast<int16_t>(s.a);
				}
				else {
					std::memcpy(n.text, s.text, std::min(sizeof(n.text) - 1, sizeof(s.text) - 1));
				}
				if (!deluge::base::notify::notices().push(n)) {
					// Not reachable today (the queue is drained at the top of every run, and no
					// committed script pushes enough notices in one run to fill it), but a full
					// queue silently dropping a script's `notice` step is the same silent-loss
					// class as a `.state` line lost to truncation: the golden would record a screen
					// with no popup and nothing would say why.
					result.error = detail::make_error(line, "notice queue full");
					return result;
				}
				break;
			}
			case StepKind::Quit:
				quit = true;
				break;
			}
			if (quit) {
				next++;
				break;
			}
		}
		// `quit` stops the run, but not before the tick it landed in: steps are applied in file
		// order, so a `snapshot` written at the same `at_ms` as a later `quit` was asked for first
		// and must still be produced. Breaking out here instead would give its author no file and
		// no error. When nothing is due (`popup.txt`'s lone `3200 quit`) this is one extra tick
		// that writes nothing.

		// After the steps due at `t`, before the tick that acts on them: a model fact this hook
		// writes is one the tick's `Scene::tick` poll sees, which is the whole point of it.
		if (opts.before_tick) {
			opts.before_tick(t);
		}
		shell.tick(t);

		for (const std::string& name : due_snapshots) {
			for (uint8_t i = 0; i < fake.oled().size(); i++) {
				if (!deluge::harness::write_file(out_dir, name + ".oled" + std::to_string(i) + ".pbm", fake.pbm(i))) {
					// Line number 0: an I/O failure belongs to no script line -- see `RunResult::error`.
					result.error = detail::make_error(0, "could not write a snapshot pbm");
					return result;
				}
			}
			bool overflowed = false;
			const std::string state = detail::state_text(shell, fake, overflowed);
			if (overflowed) {
				// Mirrors level 3's hard failure on the same overflow (host_script.c's
				// HOST_SCRIPT_STATE_MAX_LINES / script_fail): a `.state` that lost a line rather
				// than merely truncating one is a golden that has quietly stopped telling two
				// screens apart, which is the one thing this harness exists to prevent.
				result.error = detail::make_error(0, "snapshot \"" + name + "\": .state needed more than 256 lines");
				return result;
			}
			if (!deluge::harness::write_file(out_dir, name + ".state", state)) {
				result.error = detail::make_error(0, "could not write a snapshot state");
				return result;
			}
			result.snapshots++;
		}

		if (quit || t >= last_ms) {
			break;
		}
	}
	return result;
}

/// @brief Run `tests/ui-scripts/shell/<script_name>.txt` and diff its snapshots against
///        `tests/golden/ui/shell/<script_name>/`.
///
/// The diff is done here, in C++, rather than by shelling out to `scripts/ui_snapshot_diff.py`:
/// every file in the golden directory must exist in the run's output and be byte-identical, and
/// the run must not have produced a `.pbm`/`.state` the golden directory does not have. Under
/// `./dbt test --update` it records instead of comparing: each produced file is written where it
/// differs and each golden file the run did not produce is removed, every change logged.
/// @param self        The enclosing `it(...)` block's lambda parameter (see `expect_golden`).
/// @param script_name The script's basename, without `.txt`.
/// @param registry    The application's scene table.
/// @param services    The shell's services.
/// @param opts        Clock, board, profile, initial scene, `ShellConfig` and the two hooks.
/// @return What the run produced, so a caller can assert on `snapshots` too.
template <typename Self>
inline RunResult expect_script_goldens(Self& self, std::string_view script_name, const SceneRegistry& registry,
                                       Services services, RunOptions opts = {}) {
	namespace fs = std::filesystem;
	const std::string name{script_name};
	const fs::path script = fs::path(UI_SCRIPTS_DIR) / (name + ".txt");
	const fs::path got = fs::path(UI_GOT_DIR) / "shell" / name;
	const fs::path golden = fs::path(GOLDEN_ROOT) / "ui" / "shell" / name;

	// Each expectation names its script, file or run in its message, which a failure prints above the values.
	std::ifstream in(script);
	std::stringstream text;
	text << in.rdbuf();
	expect(in.good()).to_be_true("cannot read " + script.string());

	// A stale file from an earlier run of a since-renamed snapshot would otherwise look like an
	// extra the golden directory is missing, forever.
	std::error_code ec;
	fs::remove_all(got, ec);

	RunResult result = run_script(text.str(), registry, services, got.string(), opts);
	expect(detail::error_text(result)).to_equal(std::string{}, name + " did not run to completion");
	if (result.error) {
		return result;
	}

	if (opts.second_registry != nullptr) {
		// Two-registry run (RunOptions::second_registry): the second run's directory is
		// a sibling of the first, never the golden tree -- this mode never touches goldens at all.
		const fs::path got_second = fs::path(UI_GOT_DIR) / "shell" / (name + "-second");
		fs::remove_all(got_second, ec);
		const RunResult second = run_script(text.str(), *opts.second_registry, services, got_second.string(), opts);
		expect(detail::error_text(second)).to_equal(std::string{}, name + " (second run) did not run to completion");
		if (second.error) {
			return result;
		}
		const std::string mismatch = detail::first_mismatch(got, got_second);
		expect(mismatch).to_equal(std::string{}, name + ": the first file the second run wrote differently");
		return result;
	}

	std::vector<std::string> got_names;
	if (fs::is_directory(got)) {
		for (const fs::directory_entry& e : fs::directory_iterator(got)) {
			if (e.is_regular_file()) {
				got_names.push_back(e.path().filename().string());
			}
		}
		std::sort(got_names.begin(), got_names.end());
	}

	if (deluge::test::golden::updating()) {
		// A script that produced nothing would otherwise record an empty directory and then pass
		// forever -- both file lists empty, nothing to compare. Recording is the one moment that
		// mistake is still visible.
		expect(got_names.empty()).to_be_false(name + " produced nothing to record");
		if (got_names.empty()) {
			return result;
		}
		std::vector<fs::path> stale;
		if (fs::is_directory(golden)) {
			// Only files are snapshots: anything else in the directory is not the run's to remove.
			for (const fs::directory_entry& e : fs::directory_iterator(golden)) {
				if (e.is_regular_file() && !std::ranges::binary_search(got_names, e.path().filename().string())) {
					stale.push_back(e.path());
				}
			}
		}
		for (const fs::path& path : stale) {
			deluge::test::golden::remove_if_present(path);
		}
		for (const std::string& file : got_names) {
			deluge::test::golden::write_if_changed(golden / file,
			                                       deluge::test::golden::read(got / file).value_or(std::string{}));
		}
		return result;
	}

	const bool have_golden = fs::is_directory(golden);
	expect(have_golden).to_be_true(golden.string() + " is not recorded: ./dbt test --update records it");
	if (!have_golden) {
		return result;
	}

	std::vector<std::string> want_names;
	for (const fs::directory_entry& e : fs::directory_iterator(golden)) {
		want_names.push_back(e.path().filename().string());
	}
	std::sort(want_names.begin(), want_names.end());
	for (const std::string& file : want_names) {
		std::ifstream wi(golden / file);
		std::stringstream want;
		want << wi.rdbuf();
		std::ifstream gi(got / file);
		std::stringstream have;
		have << gi.rdbuf();
		// The whole file goes into the comparison: a .state mismatch prints both texts, a .pbm mismatch both images.
		expect(gi.good() ? have.str() : std::string("<not produced by the run>\n"))
		    .to_equal(want.str(), name + "/" + file);
	}

	// Joined into one string rather than compared as vectors: an extra or missing file then shows
	// as a readable two-column diff of file names, whatever printer cppspec has for a container.
	const auto join = [](const std::vector<std::string>& v) {
		std::string s;
		for (const std::string& e : v) {
			s += e;
			s += '\n';
		}
		return s;
	};
	expect(join(got_names)).to_equal(join(want_names), "the files " + name + " produced");
	return result;
}

} // namespace uitest
