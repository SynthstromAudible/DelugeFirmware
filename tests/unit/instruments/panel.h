// The Deluge's panel as a user works it: its pads, buttons and encoders, given to the firmware where the device's
// drivers give them (MatrixDriver::padAction(), Buttons::buttonAction(), the encoders' counts which
// interpretEncoders() reads), and the time between them, during which the firmware's UI timers run and, while it
// plays, playback goes on. Every input made is written to a log as a line of a UI script: its time in milliseconds
// since the log began, then "pad X Y down|up", "button NAME down|up" or "encoder NAME +N|-N", with the names the
// next branch's scripts use, so a sequence can be played again on the device or on another firmware.
#pragma once
#include "hid/button.h"
#include <cstdint>
#include <functional>
#include <string>

namespace panel {

// The encoders. A detented one turns by clicks; a gold one by edges, four to a cycle.
enum class Encoder : uint8_t { VERTICAL, HORIZONTAL, TEMPO, SELECT, GOLD_LOWER, GOLD_UPPER };

// The gold knob of index 0 (lower) or 1 (upper), as the views number them.
[[nodiscard]] constexpr Encoder gold(int32_t knob) {
	return knob == 0 ? Encoder::GOLD_LOWER : Encoder::GOLD_UPPER;
}

// Starts a sequence: the clock at 0, no UI timer due, nothing held, each input written to log, if any.
void begin(std::function<void(const std::string&)> log = {});
// Ends one: lets go of whatever is held, no UI timer is left due, and from then on, until begin(), no time passes
// (wait() does nothing), as a scenario takes its world down.
void end();

// Each input is followed by the gap between inputs (inputGap()).
// A pad, or a sidebar pad, pressed or let go.
void pad(int32_t x, int32_t y, bool down);
// A button pressed or let go; a gold knob's press is the button MOD_ENCODER_0 or 1.
void button(deluge::hid::Button b, bool down);
// The mod button of a knob mode, 0 to 7, pressed or let go.
void modButton(int32_t mode, bool down);
// An encoder turned: a detented one by clicks, one at a time with the gap after each, as a person turns it; a gold one
// by edges, all at once.
void turn(Encoder encoder, int32_t amount);

// Time passing, as the device's scheduler spends it: the UI timers run as they fall due, and playback on the internal
// clock goes on, its ticks actioned and its playing clips' parameters interpolated as the audio engine does.
void wait(uint32_t ms);
// Waits until the grid's animations (scrolls, zooms, a clip opening) are done, as a person does before going on, or
// for at most 3 seconds.
void settle();

// The time put between a gesture's inputs (DELUGE_GESTURES_INPUT_MS), in milliseconds.
[[nodiscard]] uint32_t inputGap();
// The milliseconds since begin().
[[nodiscard]] uint32_t now();

// While one lives, inputs are given with no time after them: they're given while the firmware waits for input
// (firmware_host::giveWhileWaiting()), which is in the middle of handling an earlier one.
class NoGaps {
public:
	NoGaps();
	~NoGaps();
	NoGaps(const NoGaps&) = delete;
	NoGaps& operator=(const NoGaps&) = delete;
	NoGaps(NoGaps&&) = delete;
	NoGaps& operator=(NoGaps&&) = delete;
};

// Pressed, then let go: a tap.
void tapPad(int32_t x, int32_t y);
void pressButton(deluge::hid::Button b);

} // namespace panel
