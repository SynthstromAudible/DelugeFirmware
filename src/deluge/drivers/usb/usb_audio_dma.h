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

// The parts of USB audio's DMA streams that don't touch hardware, so the host specs cover them: the chain of link
// descriptors that queues packets to the host, how big those packets are, and how far the DMA filling the ring of
// audio from the host has got.

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>

namespace deluge::usb_audio::dma {

/// A DMAC link descriptor (RZ/A1L TRM 9.4.6): eight words, 32-byte aligned
struct alignas(32) LinkDescriptor {
	uint32_t header;
	uint32_t source;
	uint32_t destination;
	uint32_t bytes;
	uint32_t config; // CHCFG
	uint32_t interval;
	uint32_t extension;
	uint32_t next; // The bus address of the descriptor after this one
};
static_assert(sizeof(LinkDescriptor) == 32);

// Header bits
constexpr uint32_t kHeaderValid = 1 << 0;       // LV
constexpr uint32_t kHeaderNoWriteBack = 1 << 2; // WBD
constexpr uint32_t kHeaderNoInterrupt = 1 << 3; // DIM
/// A packet's descriptor once it's ready. The DMAC writes the header back with LV clear when it's done with it, so the
/// CPU can see what's been sent, and stops (CHSTAT.EN goes to 0) when it comes to one that isn't valid
constexpr uint32_t kHeaderReady = kHeaderValid | kHeaderNoInterrupt;
/// A descriptor of a ring that goes round for ever: never written back, so it stays valid
constexpr uint32_t kHeaderLooping = kHeaderValid | kHeaderNoWriteBack | kHeaderNoInterrupt;

/// Orders the writes before it ahead of those after it, as the DMAC sees them
inline void barrier() {
#if defined(__arm__)
	asm volatile("dsb" ::: "memory");
#else
	std::atomic_thread_fence(std::memory_order_seq_cst);
#endif
}

/// The queue of packets to the host: a ring of link descriptors the CPU makes ready and the DMAC sends, one packet
/// each. The DMAC moves on to the next descriptor as soon as the pipe has a buffer free, so once started it needs
/// nothing from the CPU until it runs out of ready descriptors
class PacketChain {
public:
	/// descriptors is how the CPU reaches the table (uncached), and busAddress where the DMAC finds it. destination and
	/// config are every packet's: the FIFO port, and CHCFG
	void init(LinkDescriptor volatile* descriptors, uint32_t busAddress, size_t count, uint32_t destination,
	          uint32_t config) {
		descriptors_ = descriptors;
		busAddress_ = busAddress;
		count_ = count;
		destination_ = destination;
		config_ = config;
		reset();
	}

	/// Forgets every packet: none is ready, and the next push is the first descriptor. The DMAC mustn't be running it.
	/// The headers keep DIM, as the DMAC's write-back does, so running out raises no DMAEND (TRM 9.4.6)
	void reset() {
		for (size_t i = 0; i < count_; i++) {
			descriptors_[i].header = kHeaderNoInterrupt;
		}
		pushed_ = 0;
		sent_ = 0;
		barrier();
	}

	size_t size() const { return count_; }

	/// Packets ready or being sent, as of the last reclaim()
	size_t queued() const { return pushed_ - sent_; }

	/// Makes a packet ready: bytes from bus address source. False if every descriptor's in use
	bool push(uint32_t source, uint32_t bytes) {
		if (queued() == count_) {
			return false;
		}
		size_t i = pushed_ % count_;
		LinkDescriptor volatile& d = descriptors_[i];
		d.source = source;
		d.destination = destination_;
		d.bytes = bytes;
		d.config = config_;
		d.interval = 0;
		d.extension = 0;
		d.next = address((i + 1) % count_);
		// The DMAC reads a descriptor's header first, and skips the rest if it's not valid - so it goes last
		barrier();
		d.header = kHeaderReady;
		barrier();
		pushed_++;
		return true;
	}

	/// Takes back every descriptor the DMAC has finished with, in order. Returns how many
	size_t reclaim() {
		size_t before = sent_;
		while (sent_ != pushed_ && !(descriptors_[sent_ % count_].header & kHeaderValid)) {
			sent_++;
		}
		return sent_ - before;
	}

	/// Where a stopped DMAC starts again: the first descriptor not yet sent
	uint32_t restartAddress() const { return address(sent_ % count_); }

	uint32_t address(size_t i) const { return busAddress_ + i * sizeof(LinkDescriptor); }

private:
	LinkDescriptor volatile* descriptors_ = nullptr;
	uint32_t busAddress_ = 0;
	size_t count_ = 0;
	uint32_t destination_ = 0;
	uint32_t config_ = 0;
	// Free-running counts of descriptors made ready, and taken back
	size_t pushed_ = 0;
	size_t sent_ = 0;
};

/// How many frames go in each packet to the host. The host takes one packet every USB frame (1ms, at full speed), and
/// every frame the audio routine renders is sent - so the stream follows the codec's clock by itself. Packet sizes only
/// decide how many packets wait in the queue: a longer queue than the target means bigger packets until it's back.
///
/// 44.1kHz is 44 frames a packet, and a 45th in one packet out of ten. The queue's error moves that share by a
/// hundredth per packet of error, which takes up any clock mismatch (100ppm is 4.4 frames a second) with the queue
/// well under a packet from its target
class PacketPacer {
public:
	static constexpr uint32_t kBaseFrames = 44;
	static constexpr int32_t kShare = 10; // Of kShareOf packets get a frame more
	static constexpr int32_t kShareOf = 100;
	static constexpr int32_t kMaxSteer = 10; // So packets are always 44 or 45 frames: 44.0kHz to 45.0kHz

	explicit constexpr PacketPacer(size_t target) : target_(static_cast<int32_t>(target)) {}

	void reset() { accumulator_ = 0; }

	/// The next packet's frames, given how many packets are already queued
	uint32_t nextSize(size_t queued) {
		int32_t error = static_cast<int32_t>(queued) - target_;
		accumulator_ += kShare + std::clamp(error, -kMaxSteer, kMaxSteer);
		if (accumulator_ >= kShareOf) {
			accumulator_ -= kShareOf;
			return kBaseFrames + 1;
		}
		return kBaseFrames;
	}

	static constexpr uint32_t kMaxFrames = kBaseFrames + 1;

private:
	int32_t target_;
	int32_t accumulator_ = 0;
};

/// How far a DMA filling a ring has got, counted in words across its wraps. The ring's a power of two words long, so
/// the count survives its own wrap. Look more often than the ring fills, or a whole lap goes unseen
class RingPosition {
public:
	void init(uint32_t ringWords) {
		ringWords_ = ringWords;
		reset();
	}

	void reset() {
		total_ = 0;
		last_ = 0;
	}

	/// at is the word the DMA writes next, as an offset from the ring's start - it can be the ring's length, just
	/// after the last word. Returns the words received in all
	uint32_t update(uint32_t at) {
		at &= ringWords_ - 1;
		total_ += (at - last_) & (ringWords_ - 1);
		last_ = at;
		return total_;
	}

	uint32_t total() const { return total_; }

private:
	uint32_t ringWords_ = 0;
	uint32_t total_ = 0;
	uint32_t last_ = 0;
};

/// Whether a DMA filling a ring of whole frames, stopped between packets at word at, is inside a frame - which it only
/// is if a packet that wasn't whole frames came in, and put every frame after it a word or more out of place
constexpr bool insideFrame(uint32_t at, uint32_t wordsPerFrame) {
	return at % wordsPerFrame != 0;
}

/// How a DMA going round a ring - in equal parts, each with a looping descriptor linked to the next - starts again at
/// word at: from the descriptor of the part that starts there, or, partway into a part, from an entry descriptor
/// that runs to that part's end and then links on into the ring
struct RingRestart {
	bool entry;     // Whether it needs an entry descriptor
	uint32_t word;  // Where it starts, from the ring's start
	uint32_t words; // How far the entry descriptor goes. 0 without one
	size_t part;    // The part whose descriptor it starts at, or the entry descriptor links on to
};

constexpr RingRestart ringRestartAt(uint32_t at, uint32_t ringWords, size_t parts) {
	at &= ringWords - 1;
	uint32_t partWords = ringWords / parts;
	size_t part = at / partWords;
	uint32_t into = at % partWords;
	if (into == 0) {
		return {.entry = false, .word = at, .words = 0, .part = part};
	}
	return {.entry = true, .word = at, .words = partWords - into, .part = (part + 1) % parts};
}

} // namespace deluge::usb_audio::dma
