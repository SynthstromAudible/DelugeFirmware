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

#pragma once

#include <array>
#include <bitset>
#include <cstddef>
#include <cstdint>

// The part of the remote control (remote_control.h) that doesn't touch hardware or the UI, so the host specs cover it:
// what the computer sends, the queue it waits in, and which pads and buttons it's holding.

namespace deluge::hid::remote_control {

constexpr uint8_t kPadColumns = 18; // With the sidebar
constexpr uint8_t kPadRows = 8;
constexpr uint8_t kNumPads = kPadColumns * kPadRows;
constexpr uint8_t kNumButtons = 36;
constexpr uint8_t kNumControls = kNumPads + kNumButtons;
constexpr uint8_t kNumEncoders = 6; ///< Scroll Y, scroll X, tempo, select, lower gold, upper gold

/// The first byte of what the computer sends, and what follows it
enum class Command : uint8_t {
	HELLO = 0,       ///< Nothing. Answered with whether the remote control's enabled. Also says it's still there
	PAD = 1,         ///< Column, row (0 is the bottom), 1 for pressed or 0 for released
	BUTTON = 2,      ///< Number, 1 for pressed or 0 for released
	ENCODER = 3,     ///< Number, how far it's turned plus 64
	RELEASE_ALL = 4, ///< Nothing
	MIRROR = 5,      ///< 1 for everything, or 0 for what's changed since. Asks for what's in panel.h, for two seconds
};

struct Event {
	enum class Type : uint8_t { PRESS, RELEASE, TURN, RELEASE_ALL };
	Type type;
	uint8_t which; ///< A pad (row * kPadColumns + column), a button (kNumPads + its number), or an encoder
	int8_t amount; ///< For TURN
};

/// What events get done to
class Target {
public:
	virtual ~Target() = default;
	/// Returns false if it can't be done until later
	virtual bool press(uint8_t control, bool on) = 0;
	virtual void turn(uint8_t encoder, int8_t amount) = 0;
};

class Input {
public:
	/// timeout is how long a computer that's holding something can go quiet before it's taken to have gone, in the
	/// units of now
	constexpr explicit Input(uint32_t timeout) : timeout_(timeout) {}

	/// Queues what a message (from its Command on) asks for. Returns false if it makes no sense
	bool receive(uint8_t const* data, size_t length, uint32_t now) {
		if (length == 0) {
			return false;
		}
		lastHeard_ = now;
		switch (static_cast<Command>(data[0])) {
		case Command::HELLO:
		case Command::MIRROR: // Not input. See remote_control.cpp
			return true;
		case Command::PAD:
			if (length < 4 || data[1] >= kPadColumns || data[2] >= kPadRows) {
				return false;
			}
			queuePress(data[2] * kPadColumns + data[1], data[3] != 0);
			return true;
		case Command::BUTTON:
			if (length < 3 || data[1] >= kNumButtons) {
				return false;
			}
			queuePress(kNumPads + data[1], data[2] != 0);
			return true;
		case Command::ENCODER:
			if (length < 3 || data[1] >= kNumEncoders || data[2] > 127) {
				return false;
			}
			if (data[2] != 64) {
				queue({Event::Type::TURN, data[1], static_cast<int8_t>(data[2] - 64)});
			}
			return true;
		case Command::RELEASE_ALL:
			queue({Event::Type::RELEASE_ALL, 0, 0});
			return true;
		}
		return false;
	}

	/// Forgets what's queued, and lets go of everything
	void releaseAll() {
		count_ = 0;
		if (held_.any()) {
			queue({Event::Type::RELEASE_ALL, 0, 0});
		}
	}

	/// Lets go of everything if the computer's gone. Call regularly
	void checkStillThere(uint32_t now) {
		if (held_.any() && now - lastHeard_ >= timeout_) {
			releaseAll();
			lastHeard_ = now;
		}
	}

	enum class Result : uint8_t { NOTHING, DONE, LATER };

	/// Does the next thing that's waiting. Doing it can end up back in here (while the card's being read), so it's off
	/// the queue first
	Result doNext(Target& target) {
		while (count_ != 0) {
			Event event = events_[head_];
			if (event.type == Event::Type::TURN) {
				pop();
				target.turn(event.which, event.amount);
				return Result::DONE;
			}
			bool const on = event.type == Event::Type::PRESS;
			bool const all = event.type == Event::Type::RELEASE_ALL;
			if (all) {
				while (event.which < kNumControls && !held_[event.which]) {
					event.which++;
				}
			}
			if (!all || event.which == kNumControls) {
				pop(); // Otherwise there may be more to let go of
			}
			// Not for ones the computer isn't holding, or it could let go of something that's really being held
			if (event.which == kNumControls || held_[event.which] == on) {
				continue;
			}
			held_[event.which] = on;
			if (target.press(event.which, on)) {
				return Result::DONE;
			}
			held_[event.which] = !on;
			if (!all) {
				unpop(event);
			}
			return Result::LATER;
		}
		return Result::NOTHING;
	}

	[[nodiscard]] bool isHeld(uint8_t control) const { return control < kNumControls && held_[control]; }

private:
	static constexpr size_t kQueueSize = 64;

	void queuePress(uint8_t control, bool on) { queue({on ? Event::Type::PRESS : Event::Type::RELEASE, control, 0}); }

	void queue(Event event) {
		if (event.type == Event::Type::TURN && count_ != 0) {
			// Turning quickly while something's keeping us from doing it mustn't fill the queue
			Event& last = events_[(head_ + count_ - 1) % kQueueSize];
			int32_t const sum = last.amount + event.amount;
			if (last.type == Event::Type::TURN && last.which == event.which && sum >= -64 && sum <= 63) {
				last.amount = static_cast<int8_t>(sum);
				return;
			}
		}
		if (count_ >= kQueueSize - 1) { // One place is kept free, for unpop()
			// Something's bound to be missed. Better that than a release going missing, and a pad being stuck down
			count_ = 0;
			event = {Event::Type::RELEASE_ALL, 0, 0};
		}
		events_[(head_ + count_) % kQueueSize] = event;
		count_++;
	}

	void pop() {
		head_ = (head_ + 1) % kQueueSize;
		count_--;
	}

	void unpop(Event event) {
		if (count_ == kQueueSize) {
			return;
		}
		head_ = (head_ + kQueueSize - 1) % kQueueSize;
		events_[head_] = event;
		count_++;
	}

	std::array<Event, kQueueSize> events_{};
	size_t head_ = 0;
	size_t count_ = 0;
	std::bitset<kNumControls> held_;
	uint32_t timeout_;
	uint32_t lastHeard_ = 0;
};

} // namespace deluge::hid::remote_control
