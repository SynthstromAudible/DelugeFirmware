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

// The parts of the USB drive (see usb_drive.h) that don't touch hardware, so the host specs cover them: USB mass
// storage's Bulk-Only Transport (usbmassbulk_10.pdf from usb.org, "BOT" below), and the SCSI commands that go over it.
// The drive is read-only: it says it's write-protected, and refuses any write a host tries anyway.

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>

namespace deluge::usb_drive {

constexpr uint32_t kSectorSize = 512;
constexpr size_t kMaxPacketSize = 512; // High speed bulk. At full speed it's 64

/// The card
class Medium {
public:
	virtual ~Medium() = default;
	/// 0 if there's no card, or it's stopped working
	virtual uint32_t numSectors() = 0;
	virtual bool read(uint32_t sector, uint32_t count, uint8_t* destination) = 0;
};

/// The two bulk endpoints. Everything waits until it's done, and returns false (or nullopt) if it never will be,
/// because the host reset us or the session's over. Then what was going on is abandoned
class Port {
public:
	virtual ~Port() = default;
	/// A full packet's, at the speed we're connected at
	[[nodiscard]] virtual size_t packetSize() const = 0;
	/// Receives one packet, returning its length. The buffer must be 4-byte aligned, and have room for kMaxPacketSize
	/// whatever arrives
	virtual std::optional<size_t> receive(uint8_t* packet) = 0;
	/// Sends data as packets, the last of them short unless it's a whole number of them. 4-byte aligned
	virtual bool send(uint8_t const* data, size_t length) = 0;
	/// Once everything sent has gone, halts the in endpoint, until the host clears that
	virtual bool stallIn() = 0;
	/// Halts both endpoints until the host does a "reset recovery"
	virtual void stallUntilReset() = 0;
};

class Drive {
public:
	/// buffer is what the card's read into, a whole number of sectors
	Drive(Medium& medium, Port& port, uint8_t* buffer, uint32_t bufferSectors)
	    : medium_(medium), port_(port), buffer_(buffer), bufferSectors_(bufferSectors) {}

	/// Waits for a command from the host, does it and sends its status
	void doCommand() {
		std::optional<size_t> length = port_.receive(packet_.data());
		if (!length) {
			return;
		}
		// BOT 6.2: valid and meaningful. If not, we can't tell what the host's going to do next, so it has to reset us
		if (*length != kCbwLength || readLE32(&packet_[0]) != kCbwSignature || packet_[13] != 0 /* LUN */
		    || packet_[14] == 0 || packet_[14] > 16) {
			port_.stallUntilReset();
			return;
		}
		uint32_t const tag = readLE32(&packet_[4]);
		uint32_t const hostLength = readLE32(&packet_[8]);
		bool const hostExpectsIn = packet_[12] & 0x80;
		std::array<uint8_t, 16> command;
		std::copy_n(&packet_[15], command.size(), command.begin());

		uint32_t transferred = 0;
		std::optional<Status> status = execute(command, hostLength, hostExpectsIn, transferred);
		if (!status) {
			return;
		}

		// BOT 6.7: the host has to see an end to the data it expected before the status
		if (transferred < hostLength) {
			if (hostExpectsIn) {
				if (!port_.stallIn()) {
					return;
				}
			}
			else if (!discard(hostLength - transferred)) {
				return;
			}
		}

		alignas(4) std::array<uint8_t, kCswLength> csw{};
		writeLE32(&csw[0], kCswSignature);
		writeLE32(&csw[4], tag);
		writeLE32(&csw[8], hostLength - transferred);
		csw[12] = static_cast<uint8_t>(*status);
		if (port_.send(csw.data(), csw.size()) && ejectRequested_) {
			ejected_ = true;
		}
	}

	/// Whether the host has ejected the drive (and been told that it has)
	[[nodiscard]] bool ejected() const { return ejected_; }

private:
	enum class Status : uint8_t { PASSED = 0, FAILED = 1, PHASE_ERROR = 2 };

	// Sense key, then additional sense code and qualifier
	struct Sense {
		uint8_t key;
		uint8_t code;
		uint8_t qualifier;
	};
	static constexpr Sense kNoSense{0x00, 0x00, 0x00};
	static constexpr Sense kNoMedium{0x02, 0x3A, 0x00};
	static constexpr Sense kReadError{0x03, 0x11, 0x00};
	static constexpr Sense kInvalidCommand{0x05, 0x20, 0x00};
	static constexpr Sense kOutOfRange{0x05, 0x21, 0x00};
	static constexpr Sense kInvalidField{0x05, 0x24, 0x00};
	static constexpr Sense kWriteProtected{0x07, 0x27, 0x00};

	static constexpr size_t kCbwLength = 31;
	static constexpr size_t kCswLength = 13;
	static constexpr uint32_t kCbwSignature = 0x43425355;
	static constexpr uint32_t kCswSignature = 0x53425355;

	static uint32_t readLE32(uint8_t const* p) {
		return p[0] | (p[1] << 8) | (p[2] << 16) | (static_cast<uint32_t>(p[3]) << 24);
	}
	static void writeLE32(uint8_t* p, uint32_t value) {
		for (int32_t i = 0; i < 4; i++) {
			p[i] = value >> (i * 8);
		}
	}
	static uint32_t readBE16(uint8_t const* p) { return (p[0] << 8) | p[1]; }
	static uint32_t readBE32(uint8_t const* p) { return (static_cast<uint32_t>(readBE16(p)) << 16) | readBE16(p + 2); }
	static void writeBE32(uint8_t* p, uint32_t value) {
		for (int32_t i = 0; i < 4; i++) {
			p[i] = value >> (24 - i * 8);
		}
	}

	Status fail(Sense sense) {
		sense_ = sense;
		return Status::FAILED;
	}

	// Takes and ignores data from the host
	bool discard(uint32_t length) {
		while (length != 0) {
			std::optional<size_t> received = port_.receive(packet_.data());
			if (!received) {
				return false;
			}
			length -= std::min<uint32_t>(length, *received);
			if (*received < port_.packetSize()) {
				break; // A short packet ends it
			}
		}
		return true;
	}

	// Answers a command with a few bytes, cut to what the command had room for
	std::optional<Status> reply(uint8_t const* data, uint32_t length, uint32_t allocated, uint32_t hostLength,
	                            bool hostExpectsIn, uint32_t& transferred) {
		length = std::min(length, allocated);
		if (length == 0) {
			return Status::PASSED;
		}
		if (hostLength == 0 || !hostExpectsIn) {
			return Status::PHASE_ERROR;
		}
		length = std::min(length, hostLength);
		if (!port_.send(data, length)) {
			return std::nullopt;
		}
		transferred = length;
		return Status::PASSED;
	}

	std::optional<Status> read(uint32_t sector, uint32_t count, uint32_t hostLength, bool hostExpectsIn,
	                           uint32_t& transferred) {
		uint32_t const available = medium_.numSectors();
		if (available == 0) {
			return fail(kNoMedium);
		}
		if (sector > available || count > available - sector) {
			return fail(kOutOfRange);
		}
		if (count == 0) {
			return Status::PASSED;
		}
		// The host and the command it sent disagree. Dividing, as the bytes could be too many for 32 bits
		if (!hostExpectsIn || count > hostLength / kSectorSize) {
			return Status::PHASE_ERROR;
		}
		while (count != 0) {
			uint32_t const now = std::min(count, bufferSectors_);
			if (!medium_.read(sector, now, buffer_)) {
				return fail(medium_.numSectors() == 0 ? kNoMedium : kReadError);
			}
			if (!port_.send(buffer_, now * kSectorSize)) {
				return std::nullopt;
			}
			transferred += now * kSectorSize;
			sector += now;
			count -= now;
		}
		return Status::PASSED;
	}

	std::optional<Status> execute(std::array<uint8_t, 16> const& command, uint32_t hostLength, bool hostExpectsIn,
	                              uint32_t& transferred) {
		alignas(4) std::array<uint8_t, 36> data{};
		auto replyWith = [&](uint32_t length, uint32_t allocated) {
			return reply(data.data(), length, allocated, hostLength, hostExpectsIn, transferred);
		};

		switch (command[0]) {
		case 0x00: // TEST UNIT READY
			return medium_.numSectors() != 0 ? Status::PASSED : fail(kNoMedium);

		case 0x03: // REQUEST SENSE
			data[0] = 0x70;
			data[2] = sense_.key;
			data[7] = 10; // Length after this
			data[12] = sense_.code;
			data[13] = sense_.qualifier;
			sense_ = kNoSense;
			return replyWith(18, command[4]);

		case 0x12: // INQUIRY
			if ((command[1] & 1) || command[2] != 0) {
				return fail(kInvalidField); // Vital product data pages - we've none, which is allowed
			}
			data[1] = 0x80; // Removable, which is what gets it an Eject in every host's UI
			data[2] = 4;    // SPC-2
			data[3] = 2;    // Response data format
			data[4] = 31;   // Length after this
			std::memcpy(&data[8], "SynthstrDeluge SD card  1.0 ", 28);
			return replyWith(36, readBE16(&command[3]));

		case 0x1A:          // MODE SENSE (6)
			data[0] = 3;    // Length after this
			data[2] = 0x80; // Write-protected
			return replyWith(4, command[4]);

		case 0x5A: // MODE SENSE (10)
			data[1] = 6;
			data[3] = 0x80;
			return replyWith(8, readBE16(&command[7]));

		case 0x1B: // START STOP UNIT
			if ((command[4] & 0b11) == 0b10) {
				ejectRequested_ = true; // LOEJ without START
			}
			return Status::PASSED;

		case 0x1E: // PREVENT ALLOW MEDIUM REMOVAL - nothing to do, but Windows and macOS want it to work
			return Status::PASSED;

		case 0x23: // READ FORMAT CAPACITIES
		case 0x25: // READ CAPACITY (10)
		{
			uint32_t const sectors = medium_.numSectors();
			if (sectors == 0) {
				return fail(kNoMedium);
			}
			if (command[0] == 0x25) {
				writeBE32(&data[0], sectors - 1); // The last sector, not how many
				writeBE32(&data[4], kSectorSize);
				return replyWith(8, 8);
			}
			data[3] = 8; // Length after this
			writeBE32(&data[4], sectors);
			writeBE32(&data[8], kSectorSize);
			data[8] = 2; // Formatted
			return replyWith(12, readBE16(&command[7]));
		}

		case 0x28: // READ (10)
			return read(readBE32(&command[2]), readBE16(&command[7]), hostLength, hostExpectsIn, transferred);

		case 0xA8: // READ (12)
			return read(readBE32(&command[2]), readBE32(&command[6]), hostLength, hostExpectsIn, transferred);

		case 0x2F: // VERIFY (10)
			if (command[1] & 0b10) {
				return fail(kInvalidField); // BYTCHK - comparing with data from the host
			}
			return medium_.numSectors() != 0 ? Status::PASSED : fail(kNoMedium);

		case 0x35: // SYNCHRONIZE CACHE (10) - nothing's ever waiting to be written
			return Status::PASSED;

		case 0x04: // FORMAT UNIT
		case 0x0A: // WRITE (6)
		case 0x2A: // WRITE (10)
		case 0x2E: // WRITE AND VERIFY (10)
		case 0x41: // WRITE SAME (10)
		case 0x42: // UNMAP
		case 0xAA: // WRITE (12)
			return fail(kWriteProtected);

		default:
			return fail(kInvalidCommand);
		}
	}

	Medium& medium_;
	Port& port_;
	uint8_t* buffer_;
	uint32_t bufferSectors_;
	Sense sense_ = kNoSense;
	bool ejectRequested_ = false;
	bool ejected_ = false;
	alignas(4) std::array<uint8_t, kMaxPacketSize> packet_{};
};

} // namespace deluge::usb_drive
