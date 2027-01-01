/*
 * Copyright © 2026 Synthstrom Audible Limited
 *
 * This file is part of The Synthstrom Audible Deluge Firmware.
 *
 * The Synthstrom Audible Deluge Firmware is free software: you can redistribute it and/or modify it under the
 * terms of the GNU General Public License as published by the Free Software Foundation,
 * either version 3 of the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY;
 * without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along with this program.
 * If not, see <https://www.gnu.org/licenses/>.
 */

#include "hid/remote_control/remote_control.h"
#include "OSLikeStuff/scheduler_api.h"
#include "OSLikeStuff/timers_interrupts/clock_type.h"
#include "definitions_cxx.hpp"
#include "hid/button.h"
#include "hid/display/screensaver.h"
#include "hid/encoders.h"
#include "hid/matrix/pad.h"
#include "hid/remote_control/panel.h"
#include "hid/remote_control/remote_input.h"
#include "io/midi/midi_device.h"
#include "io/midi/sysex.h"
#include "model/settings/runtime_feature_settings.h"
#include <algorithm>

namespace deluge::hid::remote_control {

namespace {

static_assert(kPadColumns == kDisplayWidth + kSideBarWidth && kPadRows == kDisplayHeight);
static_assert(Panel::kColumns == kPadColumns && Panel::kRows == kPadRows && Panel::kNumLeds == kNumButtons);
static_assert(kNumEncoders == encoders::kNumFunctionEncoders + encoders::kNumModEncoders);

constexpr uint8_t kFirstButton = button::fromXY(0, 0);

// The computer says hello every second
Input input{DELUGE_CLOCKS_PER * 4};

// How long a turn can take to get to the UI. If it's longer, something isn't letting it through
constexpr uint32_t kTurnTicks = DELUGE_CLOCKS_PER / 20;
bool turning = false;
uint8_t turningEncoder = 0;
uint32_t turnedTicks = 0;

// The computer asks for the pads and LEDs every second
constexpr uint32_t kMirrorTicks = DELUGE_CLOCKS_PER * 2;
constexpr uint32_t kMirrorIntervalTicks = DELUGE_CLOCKS_PER / 40;
// Left free in the MIDI output, in bytes: enough for the whole display, and notes
constexpr size_t kMirrorSpareSpace = 1200;
MIDICable* mirrorCable = nullptr;
uint32_t mirrorAskedTicks = 0;
uint32_t mirrorSentTicks = 0;

constexpr uint8_t kHeader[] = {SysEx::SYSEX_START,           SysEx::DELUGE_SYSEX_ID_BYTE0, SysEx::DELUGE_SYSEX_ID_BYTE1,
                               SysEx::DELUGE_SYSEX_ID_BYTE2, SysEx::DELUGE_SYSEX_ID_BYTE3, SysEx::SysexCommands::HID};

bool isEnabled() {
	return runtimeFeatureSettings.isOn(RuntimeFeatureSettingType::RemoteControl);
}

bool encoderPending(uint8_t encoder) {
	return encoder < encoders::kNumFunctionEncoders
	           ? encoders::functionEncoderAt(encoder).pending()
	           : encoders::modEncoderAt(encoder - encoders::kNumFunctionEncoders).pending();
}

class DelugeTarget final : public Target {
public:
	explicit DelugeTarget(bool (*sendPadOrButton)(uint8_t, bool)) : sendPadOrButton_(sendPadOrButton) {}

	bool press(uint8_t control, bool on) override {
		uint8_t const picValue = control < kNumPads ? Pad(control % kPadColumns, control / kPadColumns).toChar()
		                                            : kFirstButton + (control - kNumPads);
		return sendPadOrButton_(picValue, on);
	}

	// Goes in where the encoder's own turns do, for the encoder task to act on
	void turn(uint8_t encoder, int8_t amount) override {
		if (encoder < encoders::kNumFunctionEncoders) {
			encoders::functionEncoderAt(encoder).restore(amount);
		}
		else {
			encoders::modEncoderAt(encoder - encoders::kNumFunctionEncoders).apply_edges(amount);
		}
		turning = true;
		turningEncoder = encoder;
		turnedTicks = getSystemTicks();
	}

private:
	bool (*sendPadOrButton_)(uint8_t, bool);
};

} // namespace

void sysexReceived(MIDICable& cable, uint8_t const* data, size_t length) {
	if (isEnabled()) {
		input.receive(data, length, getSystemTicks());
		if (length >= 2 && data[0] == static_cast<uint8_t>(Command::MIRROR)) {
			if (data[1] != 0 || mirrorCable != &cable) {
				panel.sendEverything();
			}
			mirrorCable = &cable;
			mirrorAskedTicks = getSystemTicks();
			panel.setMirroring(true);
		}
	}
	if (length != 0 && data[0] == static_cast<uint8_t>(Command::HELLO)) {
		uint8_t const reply[] = {SysEx::SYSEX_START,
		                         SysEx::DELUGE_SYSEX_ID_BYTE0,
		                         SysEx::DELUGE_SYSEX_ID_BYTE1,
		                         SysEx::DELUGE_SYSEX_ID_BYTE2,
		                         SysEx::DELUGE_SYSEX_ID_BYTE3,
		                         SysEx::SysexCommands::HID,
		                         0x43,
		                         isEnabled(),
		                         SysEx::SYSEX_END};
		cable.sendSysex(reply, sizeof(reply));
	}
}

Result doNext(bool (*sendPadOrButton)(uint8_t picValue, bool on)) {
	if (isEnabled()) {
		input.checkStillThere(getSystemTicks());
	}
	else {
		input.releaseAll();
	}

	// The encoder task does the turning. A button that was held for it, say, mustn't be let go of before then
	if (turning) {
		if (encoderPending(turningEncoder) && getSystemTicks() - turnedTicks < kTurnTicks) {
			return Result::NOTHING;
		}
		turning = false;
	}

	DelugeTarget target(sendPadOrButton);
	switch (input.doNext(target)) {
	case Input::Result::DONE:
		display::Screensaver::noteActivity();
		return Result::DONE;
	case Input::Result::LATER:
		return Result::LATER;
	default:
		return Result::NOTHING;
	}
}

void sendPanel() {
	uint32_t const now = getSystemTicks();
	if (mirrorCable == nullptr || now - mirrorSentTicks < kMirrorIntervalTicks) {
		return;
	}
	if (!isEnabled() || now - mirrorAskedTicks >= kMirrorTicks) {
		mirrorCable = nullptr;
		panel.setMirroring(false);
		return;
	}
	mirrorSentTicks = now;

	uint8_t message[sizeof(kHeader) + Panel::kMaxMessageLength + 1];
	std::copy(std::begin(kHeader), std::end(kHeader), message);
	// What there's no room for now stays for next time
	while (mirrorCable->sendBufferSpace() >= sizeof(message) + kMirrorSpareSpace) {
		size_t length = panel.nextMessage(&message[sizeof(kHeader)]);
		if (length == 0) {
			return;
		}
		length += sizeof(kHeader);
		message[length++] = SysEx::SYSEX_END;
		mirrorCable->sendSysex(message, static_cast<int32_t>(length));
	}
}

bool isPadHeld(int32_t x, int32_t y) {
	return input.isHeld(y * kPadColumns + x);
}

bool isButtonHeld(uint8_t button) {
	return button >= kFirstButton && input.isHeld(kNumPads + (button - kFirstButton));
}

} // namespace deluge::hid::remote_control
