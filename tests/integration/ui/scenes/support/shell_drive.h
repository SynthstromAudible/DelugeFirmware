#pragma once

/// @file
/// @brief Drive the firmware's app as the board does: input goes in as libdeluge events through the host BSP's queues,
///        the App's ui pass lowers it into the shell, and the ui tick runs on the audio sample clock the spec moves.

#include "app/entry.h"
#include "gui/ui/shell_clock.h"
#include "gui/ui/shell_runtime.h"
#include "libdeluge/control_surface.h"
#include "processing/engines/audio_engine.h"
#include "support/board_buttons.h"
#include "ui/scenes/profile.h"
#include "ui/shell/profile.h"
#include "ui/shell/profiles/deluge.h"
#include "ui/widgets/core/input.h"

#include <cstddef>
#include <cstdint>
#include <span>

extern "C" {
void host_script_push_event(DelugeInputEventKind kind, uint8_t x, uint8_t y, int16_t value);
void host_script_add_encoder_edges(uint8_t index, int32_t edges);
uint32_t deluge_app_ui_pass(uint32_t now_ms);
}

namespace deluge::test {

/// @brief The board's input to the firmware's app for the life of the object: on construction the ui pass takes the
///        board's input as the firmware's does, and on destruction it goes back to the legacy handlers the other specs
///        drive.
///
/// The clock is the audio sample counter: `run` moves it a millisecond at a time and runs the ui tick's work at
/// each, so what the shell asked to be woken for falls due as on the device. Each input step runs a pass and then
/// `kSettleMs`, the tick the pass asks for a millisecond on included.
///
/// The steps are static: an app that already takes the board's input (a scenario's, whose app loop runs as the
/// firmware's does) is driven through them without an object, which would hand its input to the legacy handlers on
/// the way out.
class ShellDrive {
public:
	/// @brief How long each input step runs after its pass: the tick a millisecond on, and the tick after.
	static constexpr uint32_t kSettleMs = 2;

	ShellDrive() { deluge::app::take_input_from_board(); }
	~ShellDrive() { deluge::app::hand_input_to_legacy(); }
	ShellDrive(const ShellDrive&) = delete;
	ShellDrive& operator=(const ShellDrive&) = delete;

	/// @brief Queue a press (@p on) or release of @p b on the board, for the next pass.
	static void queue_button(deluge::ui::shell::ButtonId b, bool on) {
		const auto [x, y] = deluge::ui::scenes::spec::board_xy(b);
		if (x != 255) {
			host_script_push_event(DELUGE_EVENT_BUTTON, x, y, static_cast<int16_t>(on ? 1 : 0));
		}
	}

	/// @brief Queue a pad strike at @p velocity (0 releases it), for the next pass.
	/// @param x The column, sidebar included. @param y The row, 0 at the bottom.
	static void queue_pad(uint8_t x, uint8_t y, uint8_t velocity) {
		host_script_push_event(DELUGE_EVENT_PAD, x, y, static_cast<int16_t>(velocity));
	}

	/// @brief Queue @p detents steps of @p role, for the next pass: a click of a detented encoder is
	///        `kDelugeEdgesPerDetent` edges, a step of an accelerating one (the gold knobs) one edge. Nothing for an
	///        encoder the board has not.
	static void queue_turn(deluge::ui::widgets::core::EncoderRole role, int32_t detents) {
		const deluge::ui::shell::BoardProfile& p = deluge::ui::scenes::deluge_profile();
		const auto r = static_cast<size_t>(role);
		const bool detented =
		    r >= p.encoder_kind.size() || p.encoder_kind[r] == deluge::ui::shell::EncoderKind::Detented;
		const int32_t per = detented ? static_cast<int32_t>(deluge::ui::shell::kDelugeEdgesPerDetent) : 1;
		for (size_t i = 0; i < p.encoder_by_index.size(); ++i) {
			if (p.encoder_by_index[i] == role) {
				host_script_add_encoder_edges(static_cast<uint8_t>(i), detents * per);
				return;
			}
		}
	}

	/// @brief One ui pass at the clock as it stands: what is queued is lowered into the shell.
	static void pass() { (void)deluge_app_ui_pass(now_ms()); }

	/// @brief Press (@p on) or release a button, its pass, then `kSettleMs` of ticks.
	static void button(deluge::ui::shell::ButtonId b, bool on) {
		queue_button(b, on);
		step();
	}

	/// @brief Strike a pad at @p velocity (0 releases it), its pass, then `kSettleMs` of ticks.
	static void pad(uint8_t x, uint8_t y, uint8_t velocity) {
		queue_pad(x, y, velocity);
		step();
	}

	/// @brief Turn @p role by @p detents clicks, its pass, then `kSettleMs` of ticks.
	static void turn(deluge::ui::widgets::core::EncoderRole role, int32_t detents) {
		queue_turn(role, detents);
		step();
	}

	/// @brief The pass for what is queued, then `kSettleMs` of ticks.
	static void step() {
		pass();
		run(kSettleMs);
	}

	/// @brief Move the clock on @p ms, a millisecond at a time, running the ui tick's work at each.
	static void run(uint32_t ms) {
		for (uint32_t i = 0; i < ms; ++i) {
			AudioEngine::audioSampleTimer += deluge::gui::ui::SampleClockMs::kSamplesPerMs;
			(void)deluge::app::tick_ui();
		}
	}

	/// @brief The shell's clock now, in milliseconds.
	[[nodiscard]] static uint32_t now_ms() { return deluge::gui::ui::shellRuntime().nowMs(); }
};

} // namespace deluge::test
