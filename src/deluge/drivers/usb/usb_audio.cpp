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

#include "drivers/usb/usb_audio.h"
#include "OSLikeStuff/scheduler_api.h"
#include "OSLikeStuff/timers_interrupts/clock_type.h"
#include "definitions.h"
#include "drivers/usb/usb_audio_dma.h"
#include "drivers/usb/usb_audio_pcm.h"
#include "io/debug/log.h"
#include "memory/general_memory_allocator.h"
#include "storage/flash_storage.h"
#include "timers_interrupts/timers_interrupts.h"
#include "util/fixedpoint.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <optional>

extern "C" {
#include "RZA1/cache/cache.h"
#include "RZA1/system/iodefine.h"
#include "RZA1/usb/r_usb_basic/r_usb_basic_if.h"
#include "RZA1/usb/r_usb_basic/src/hw/inc/r_usb_bitdefine.h"
#include "drivers/dmac/dmac.h"
#include "drivers/ssi/ssi.h"
#include "drivers/usb/userdef/r_usb_paudio_config.h"

void usb_cstd_set_buf(usb_utr_t* ptr, uint16_t pipe);
void usb_cstd_set_nak(usb_utr_t* ptr, uint16_t pipe);
void usb_cstd_clr_stall(usb_utr_t* ptr, uint16_t pipe);
void usb_cstd_do_aclrm(usb_utr_t* ptr, uint16_t pipe);
uint16_t usb_pstd_ctrl_read(uint32_t bsize, uint8_t* table);
void usb_pstd_ctrl_write(uint32_t bsize, uint8_t* table);
void usb_pstd_set_stall_pipe0(void);
void usb_pstd_detach_process(void);
void usb_pstd_self_clock(void);
void hw_usb_pset_dprpu(void);
}

namespace deluge::usb_audio {
// Defaults make the Deluge work as an audio interface out of the box
bool directMonitoring = true;
OutputSource outputSource = OutputSource::MAIN_MIX;
} // namespace deluge::usb_audio

namespace {

using deluge::usb_audio::dma::LinkDescriptor;
using deluge::usb_audio::dma::PacketChain;
using deluge::usb_audio::dma::PacketPacer;
using deluge::usb_audio::dma::RingPosition;

// Pipe 1 (from host) is read through D1FIFO by DMA channel 1; pipe 2 (to host) is written through D0FIFO by channel 0
constexpr uint16_t kPipeFromHost = USB_CFG_PAUDIO_ISO_OUT;
constexpr uint16_t kPipeToHost = USB_CFG_PAUDIO_ISO_IN;
constexpr uint16_t kPipeBits = (1 << kPipeFromHost) | (1 << kPipeToHost);
constexpr uint32_t kBytesPerFrame = USB_PAUDIO_BYTES_PER_FRAME;
static_assert(kBytesPerFrame == sizeof(StereoSample), "USB audio frames are copied straight to and from StereoSamples");

/*********************************************************************************************************************
 * Both streams run on DMA alone - no interrupt for either, per packet or otherwise.
 *
 * To the host: each packet is a link descriptor in a chain (PacketChain). The render packs its frames into a ring as it
 * outputs them (sendToHost()), and once the audio routine's done rendering, afterRender() chains them up as packets.
 * The DMAC writes a packet into the pipe as soon as it has a buffer free - which is when the host has taken the last
 * one - and the end of each descriptor's transfer commits its packet (D0FBCFG.TENDE), so a short packet needs no BVAL
 * from us. If the audio routine falls so far behind that the chain runs out, the DMAC stops, the host gets empty
 * packets, and afterRender() starts it again once it's queued enough.
 *
 * From the host: the DMAC reads every packet out of the pipe into a ring that it goes round for ever, and the pipe
 * clears each buffer as it's read (DCLRM, with BFRE). Where the DMAC has got to (its current destination address) says
 * how much has arrived, which the audio routine reads at each render. Nothing marks where one packet ends in the ring,
 * so one that isn't whole frames would put every frame after it out of step: afterRender() checks for that between
 * packets, and moves the DMAC on to the next frame (realignFromHost()).
 */

// DMA request sources for USB0's D0FIFO and D1FIFO
constexpr uint32_t kDmarsD0Fifo = 0x83;
constexpr uint32_t kDmarsD1Fifo = 0x87;

// D0FBCFG.TENDE: the DMAC's transfer end commits what's been written as a packet. (r_usb_bitdefine.h's USB_TENDE is
// wrong for this chip)
constexpr uint16_t kFbcfgTende = 1 << 4;

// CHCFG, for link mode: requests come from the USB module, level-detected, active high; 32-bit accesses at both ends;
// no end interrupt. Each descriptor carries its own copy
constexpr uint32_t kChcfgCommon = (1u << 31)               // DMS: link mode
                                  | (1 << 24)              // DEM: no end interrupt
                                  | (0b010 << 16)          // DDS: 32-bit
                                  | (0b010 << 12)          // SDS: 32-bit
                                  | (0b010 << 8)           // AM: bus cycle mode
                                  | (1 << 6)               // LVL: level detection
                                  | (1 << 5);              // HIEN: active high
constexpr uint32_t kChcfgToHost = kChcfgCommon | (1 << 21) // DAD: destination address fixed
                                  | (1 << 3)               // REQD: the request comes from the destination (the FIFO)
                                  | (USB_AUDIO_TX_DMA_CHANNEL & 7);
constexpr uint32_t kChcfgFromHost = kChcfgCommon | (1 << 20) // SAD: source address fixed
                                    | (USB_AUDIO_RX_DMA_CHANNEL & 7);

// Both rings are this many frames, in both configurations
constexpr uint32_t kRingFrames = 1024;
// The to-host ring has room for this many frames past its end, where its first frames are written again, so that a
// packet starting near the end is still contiguous for the DMA
constexpr uint32_t kToHostSlackFrames = USB_PAUDIO_MAX_FRAMES_PER_PACKET;
static_assert(kToHostSlackFrames >= PacketPacer::kMaxFrames);
static_assert(PacketPacer::kMaxFrames <= USB_PAUDIO_MAX_FRAMES_PER_PACKET);
static_assert(PacketPacer::kMaxFrames <= USB_PAUDIO_MT_MAX_FRAMES_TO_HOST);

// How many packets to keep queued for the host, and to queue before (re)starting the DMA. The audio routine renders at
// most a TX buffer (128 frames, 2.9ms) ahead of the codec, so a render that's late enough to empty this queue has left
// the codec short as well. The pipe's two buffers hold two more packets, so the host gets our audio about 8ms after
// it's rendered
constexpr size_t kToHostTargetQueued = 6;
// After running dry, the DMA starts again sooner than that: the host's been getting empty packets, which a host
// following our clock (macOS) can take badly, and the pacer builds the queue back up from there
constexpr size_t kToHostRestartQueued = 3;
// Room for the queue to grow while the host takes nothing, before frames are dropped instead
constexpr size_t kToHostDescriptors = 16;
// The most frames sendToHost() packs at once. It packs nothing that would go over a packet the DMA may yet read - the
// frames still waiting for afterRender() to put them in packets, and those of the packets queued - and drops those
// frames instead. Normally there's plenty of room: a little over the target queue, and the two renders a routine can
// do before afterRender()
constexpr uint32_t kToHostMaxPiece = SSI_TX_BUFFER_NUM_SAMPLES;
static_assert(((kToHostTargetQueued + 3) * PacketPacer::kMaxFrames) + (2 * SSI_TX_BUFFER_NUM_SAMPLES) + kToHostMaxPiece
              <= kRingFrames);

// The from-host ring is in this many equal parts, one looping descriptor each. How many doesn't matter much
constexpr size_t kFromHostDescriptors = 4;
// Both configurations' frames from the host are two words
constexpr uint32_t kFromHostWordsPerFrame = 2;
static_assert(USB_PAUDIO_BYTES_PER_FRAME == kFromHostWordsPerFrame * 4);
static_assert(USB_PAUDIO_MT_BYTES_PER_FRAME_FROM_HOST == kFromHostWordsPerFrame * 4);
constexpr uint32_t kFromHostRingWords = kRingFrames * kFromHostWordsPerFrame;
static_assert((kFromHostRingWords & (kFromHostRingWords - 1)) == 0, "The DMA position needs a power-of-two ring");
static_assert(kFromHostRingWords % kFromHostDescriptors == 0);

// The DMA's memory: whole cache lines, so nothing else shares them, which the CPU only touches through the uncached
// mirror. The stereo configuration's rings are here; multitrack's are allocated (see allocateMultitrack())
alignas(CACHE_LINE_SIZE) LinkDescriptor toHostDescriptors[kToHostDescriptors];
alignas(CACHE_LINE_SIZE) LinkDescriptor fromHostDescriptors[kFromHostDescriptors];
// For starting the DMA from the host partway into one of the ring's parts, when it's realigned (realignFromHost())
alignas(CACHE_LINE_SIZE) LinkDescriptor fromHostEntryDescriptor;
static_assert(sizeof(fromHostEntryDescriptor) % CACHE_LINE_SIZE == 0);
alignas(CACHE_LINE_SIZE) uint8_t stereoToHostRing[(kRingFrames + kToHostSlackFrames) * kBytesPerFrame];
alignas(CACHE_LINE_SIZE) uint32_t stereoFromHostRing[kFromHostRingWords];
static_assert(sizeof(toHostDescriptors) % CACHE_LINE_SIZE == 0);
static_assert(sizeof(fromHostDescriptors) % CACHE_LINE_SIZE == 0);
static_assert(sizeof(stereoToHostRing) % CACHE_LINE_SIZE == 0);
static_assert(sizeof(stereoFromHostRing) % CACHE_LINE_SIZE == 0);
bool dmaMemoryPrepared = false;

template <typename T>
T* uncached(T* address) {
	return reinterpret_cast<T*>(reinterpret_cast<uint32_t>(address) + UNCACHED_MIRROR_OFFSET);
}

template <typename T>
uint32_t busAddress(T* address) {
	return reinterpret_cast<uint32_t>(address);
}

// Copies between a ring (indexed by a free-running frame count) and a flat buffer, in at most two contiguous runs
void copyFromRing(StereoSample const* ring, uint32_t start, StereoSample* destination, size_t count) {
	uint32_t index = start & (kRingFrames - 1);
	size_t first = std::min<size_t>(count, kRingFrames - index);
	std::memcpy(destination, &ring[index], first * sizeof(StereoSample));
	std::memcpy(destination + first, &ring[0], (count - first) * sizeof(StereoSample));
}

// Frames to the host. Written by the audio routine, which also queues the packets they make up
struct {
	PacketChain chain;
	PacketPacer pacer{kToHostTargetQueued};
	uint8_t* ring = nullptr; // The cached address, which is what the DMA takes - the CPU uses uncached()
	uint32_t bytesPerFrame = kBytesPerFrame;
	uint32_t written = 0; // Free-running frame counts: packed into the ring, and put in packets
	uint32_t sent = 0;
	bool launched = false; // The DMA's been started, and the pipe's answering the host, since the stream started
	uint32_t stops = 0;    // How many times the DMA ran out of packets - for looking at in a debugger
	uint32_t lastRunningTicks = 0; // When the DMA was last seen running
} toHost;
volatile bool toHostStreaming = false;

// Frames from the host, in the ring the DMA fills
struct {
	uint8_t* ring = nullptr; // The cached address, as for toHost
	RingPosition position;
	uint32_t countedWords = 0; // Of the DMA's position, the words counted into written: whole frames
	uint32_t written = 0;      // Frames received since the stream started
	uint32_t generation = 0;   // Bumped each time the stream (re)starts
} fromHost;
volatile bool fromHostStreaming = false;

// A host should send a packet every USB frame while it has the out stream's alternate setting selected. But if our
// packets to the host run out (the audio routine stalled long enough, or a debugger halt), macOS can stop sending for
// good - leaving the alternate setting selected, so nothing but reconnecting the device brings it back. So each render
// watches for that: the host going quiet after the stream to it ran dry, with the host sending right up to then. Then
// the USB task disconnects and reconnects us, just as unplugging the cable would. Needing the host to have been sending
// leaves alone one that's simply stopped without deselecting the stream, which Linux can do while paused
constexpr uint32_t kFreshFrames = 3 * PacketPacer::kBaseFrames; // The pipe's two buffers can hold packets from before
constexpr uint32_t kAbandonedTicks = DELUGE_CLOCKS_PER / 5;     // How long the host can go quiet before we reconnect
// How much earlier than the stream to the host was last seen running the host's last packet can have come, for it to
// count as sending right up to the stall - a render's worth
constexpr uint32_t kStallSlackTicks = DELUGE_CLOCKS_PER / 200;
uint32_t fromHostLastMoveTicks = 0; // When the audio routine last saw packets from the host had arrived
bool fromHostEverArrived = false;   // Whether this stream has had a packet yet
bool fromHostStalled = false;       // The stream to the host ran dry while the host was sending, and it hasn't since
uint32_t fromHostWrittenAtStall = 0;

enum class Reconnect : uint8_t { IDLE, WANTED, DETACHED };
volatile Reconnect reconnect = Reconnect::IDLE;
uint32_t detachedTicks = 0;
constexpr uint32_t kDetachedTicks = DELUGE_CLOCKS_PER / 4; // Long enough for the host to notice we've gone
uint32_t reconnects = 0;                                   // For looking at in a debugger

// SSI-RX-shaped ring holding the audio from the host (its first stereo input, with multitrack), for the rest of the
// Deluge to read like an input
PLACE_SDRAM_BSS alignas(CACHE_LINE_SIZE) int32_t inputRing[SSI_RX_BUFFER_NUM_SAMPLES * NUM_MONO_INPUT_CHANNELS];
uint32_t inputRingWriteFrame = 0; // Where fillInputRing() got up to, in frames from the start
// How many frames of silence have been written since the host last sent anything. Once it's the whole ring, there's
// nothing left to clear
uint32_t inputRingSilentFrames = 0;

bool active = false; // Latched from FlashStorage::usbAudioMode each time USB starts as a peripheral

/*********************************************************************************************************************
 * Multitrack (see r_usb_paudio_config.h). Its rings hold 16-bit frames laid out exactly as in the USB packets, so the
 * DMA moves packets straight between them and the FIFOs. The CPU only reaches them through the uncached mirror, which
 * is Normal non-cacheable memory, so there's no cache maintenance either: NEON packs frames into the to-host ring
 * there, and unpacks frames from the host from there. All of it's allocated at power-on, and only if multitrack is
 * chosen.
 */

namespace pcm = deluge::usb_audio::pcm;
using deluge::usb_audio::kNumTrackBuses;

constexpr uint32_t kMtToHostBytesPerFrame = USB_PAUDIO_MT_BYTES_PER_FRAME_TO_HOST;
constexpr uint32_t kMtFromHostBytesPerFrame = USB_PAUDIO_MT_BYTES_PER_FRAME_FROM_HOST;
static_assert(kMtToHostBytesPerFrame == pcm::kToHostBytesPerFrame);
static_assert(kMtFromHostBytesPerFrame == pcm::kFromHostBytesPerFrame);
static_assert(kNumTrackBuses + 1 == pcm::kToHostSources);
static_assert(pcm::kFromHostDestinations == deluge::usb_audio::kMaxInputs);

bool multitrack = false; // Whether this session is multitrack. active is set too, if so

struct {
	// Tracks routed to USB render into these, a render at a time. Cached, and only used by the audio routine
	std::array<StereoSample*, kNumTrackBuses> trackBuses{};
	// A track routed to one channel in mono renders here first, to be folded down into its bus
	StereoSample* monoTrack = nullptr;
	// The DMA's memory. These are the cached addresses, which is what the DMA takes - the CPU uses uncached()
	uint8_t* toHostRing = nullptr;
	uint8_t* fromHostRing = nullptr;
	// The second input from the host (its channels 3/4), shaped like inputRing and kept in step with it
	int32_t* inputRing2 = nullptr;
} mt;

// Which track buses something's been rendered into this render. The rest are silent
uint8_t trackBusesUsed = 0;

constexpr size_t roundUpToCacheLine(size_t bytes) {
	return (bytes + CACHE_LINE_SIZE - 1) & ~size_t{CACHE_LINE_SIZE - 1};
}

// Allocates multitrack's memory, if it hasn't been already. Returns whether it's there
bool allocateMultitrack() {
	if (mt.toHostRing != nullptr) {
		return true;
	}
	constexpr size_t kTrackBusBytes = SSI_TX_BUFFER_NUM_SAMPLES * sizeof(StereoSample);
	constexpr size_t kToHostRingBytes = (kRingFrames + kToHostSlackFrames) * kMtToHostBytesPerFrame;
	constexpr size_t kFromHostRingBytes = kFromHostRingWords * sizeof(uint32_t);
	static_assert(kFromHostRingBytes == kRingFrames * kMtFromHostBytesPerFrame);
	// Everything is whole cache lines, so the DMA's memory shares none with anything the CPU caches
	static_assert(kTrackBusBytes % CACHE_LINE_SIZE == 0);
	static_assert(kToHostRingBytes % CACHE_LINE_SIZE == 0);
	static_assert(kFromHostRingBytes % CACHE_LINE_SIZE == 0);
	constexpr size_t kDmaBytes = kToHostRingBytes + kFromHostRingBytes;
	// Plus a line's room to align the start to one
	constexpr size_t kTotalBytes = CACHE_LINE_SIZE + kTrackBusBytes * (kNumTrackBuses + 1) + kDmaBytes;
	// Read like the first input ring, which is in SDRAM too
	constexpr size_t kInputRingBytes = sizeof(inputRing);

	void* memory = GeneralMemoryAllocator::get().allocMaxSpeed(kTotalBytes);
	if (memory == nullptr) {
		return false;
	}
	void* inputRing2 = GeneralMemoryAllocator::get().allocLowSpeed(kInputRingBytes);
	if (inputRing2 == nullptr) {
		GeneralMemoryAllocator::get().dealloc(memory);
		return false;
	}
	mt.inputRing2 = static_cast<int32_t*>(inputRing2);
	std::memset(mt.inputRing2, 0, kInputRingBytes);
	auto address = static_cast<uintptr_t>(roundUpToCacheLine(reinterpret_cast<uintptr_t>(memory)));
	for (StereoSample*& bus : mt.trackBuses) {
		bus = reinterpret_cast<StereoSample*>(address);
		address += kTrackBusBytes;
	}
	mt.monoTrack = reinterpret_cast<StereoSample*>(address);
	address += kTrackBusBytes;
	uintptr_t const dmaStart = address;
	mt.toHostRing = reinterpret_cast<uint8_t*>(address);
	address += kToHostRingBytes;
	mt.fromHostRing = reinterpret_cast<uint8_t*>(address);

	// Whatever the caches hold of the DMA's memory would otherwise be written back over it some time later. From here
	// on, the CPU only goes through the uncached mirror, so none of it will be cached again
	invalidate_range_all_caches(dmaStart, dmaStart + kDmaBytes);
	std::memset(uncached(mt.toHostRing), 0, kDmaBytes);
	return true;
}

// The same for the descriptors and the stereo configuration's rings, which are statics. Done once, the first time a
// stream starts
void prepareDmaMemory() {
	if (dmaMemoryPrepared) {
		return;
	}
	auto prepare = [](auto& memory) {
		auto start = reinterpret_cast<uintptr_t>(&memory);
		invalidate_range_all_caches(start, start + sizeof(memory));
		std::memset(uncached(&memory), 0, sizeof(memory));
	};
	prepare(toHostDescriptors);
	prepare(fromHostDescriptors);
	prepare(fromHostEntryDescriptor);
	prepare(stereoToHostRing);
	prepare(stereoFromHostRing);
	dmaMemoryPrepared = true;
}

// Packs count frames into the to-host ring, starting at frame count start: main is the usual output, and with
// multitrack, the track buses from renderOffset into the render go with it
void packToHostRing(uint32_t start, StereoSample const* main, size_t renderOffset, size_t count) {
	std::array<int32_t const*, kNumTrackBuses> buses{};
	if (multitrack) {
		for (size_t i = 0; i < kNumTrackBuses; i++) {
			buses[i] = (trackBusesUsed & (1 << i)) ? &mt.trackBuses[i][renderOffset].l : nullptr;
		}
	}
	uint8_t* ring = uncached(toHost.ring);
	uint32_t const bytesPerFrame = toHost.bytesPerFrame;

	auto pack = [&](uint32_t index, size_t from, size_t numFrames) {
		if (!multitrack) {
			std::memcpy(&ring[index * bytesPerFrame], &main[from], numFrames * bytesPerFrame);
			return;
		}
		std::array<int32_t const*, kNumTrackBuses> busesFrom;
		for (size_t i = 0; i < kNumTrackBuses; i++) {
			busesFrom[i] = (buses[i] != nullptr) ? buses[i] + from * 2 : nullptr;
		}
		pcm::packToHost(reinterpret_cast<uint32_t*>(&ring[index * bytesPerFrame]), &main[from].l, busesFrom, numFrames);
	};

	for (size_t done = 0; done < count;) {
		uint32_t index = (start + done) & (kRingFrames - 1);
		size_t run = std::min<size_t>(count - done, kRingFrames - index);
		pack(index, done, run);
		// The first frames go past the end as well, for a packet that wraps round
		if (index < kToHostSlackFrames) {
			pack(kRingFrames + index, done, std::min<size_t>(run, kToHostSlackFrames - index));
		}
		done += run;
	}
}

// Unpacks count frames from the host's ring, starting at frame count start, into interleaved stereo q31: its channels
// 1/2 into output, 3/4 into output2
void unpackFromHostRing(uint32_t start, int32_t* output, int32_t* output2, size_t count) {
	auto const* ring = reinterpret_cast<int16_t const*>(uncached(fromHost.ring));
	constexpr size_t kSamplesPerFrame = USB_PAUDIO_MT_CHANNELS_FROM_HOST;
	uint32_t index = start & (kRingFrames - 1);
	size_t first = std::min<size_t>(count, kRingFrames - index);
	pcm::unpackFromHost(output, output2, &ring[index * kSamplesPerFrame], first);
	pcm::unpackFromHost(&output[first * 2], &output2[first * 2], ring, count - first);
}

/*********************************************************************************************************************
 * Volume and mute for the stream from the host - the feature unit in our descriptors. Hosts set these through class
 * requests on the control pipe, which the USB task handles; the audio routine turns them into a gain. They're the
 * stream's master controls, so with multitrack they cover both of its stereo inputs
 */

// UAC1 volumes are signed 8.8 fixed point dB. 0.5 dB steps from -60 dB up to unity - macOS and iOS put their volume
// slider over this range, and below it there's mute
constexpr int16_t kVolumeMin = -60 * 256;
constexpr int16_t kVolumeMax = 0;
constexpr int16_t kVolumeRes = 128;
constexpr int16_t kVolumeSilence = (int16_t)0x8000; // "-infinity dB", which hosts may send

// audio10.pdf A.9 and A.10.2
constexpr uint8_t kRequestSetCur = 0x01;
constexpr uint8_t kRequestGetCur = 0x81;
constexpr uint8_t kRequestGetMin = 0x82;
constexpr uint8_t kRequestGetMax = 0x83;
constexpr uint8_t kRequestGetRes = 0x84;
constexpr uint8_t kControlMute = 0x01;
constexpr uint8_t kControlVolume = 0x02;

// What the host last set
std::atomic<int16_t> hostVolume{kVolumeMax};
std::atomic<bool> hostMute{false};

alignas(4) uint8_t controlBuffer[4]; // Data stage of a feature unit request, either way

// The audio routine's side of it: the gain those settings come to, and how far it's got in moving the audio to it. A
// gain of ONE_Q31 means the samples are left alone
struct {
	int16_t volume = kVolumeMax; // What targetGain was worked out from
	bool mute = false;
	q31_t targetGain = ONE_Q31;
	q31_t gain = ONE_Q31; // As applied to the last frame read from the host
} hostGain;
// The most the gain moves per frame, so that a change doesn't click however short the render window it lands in.
// Unity to silence takes about 6ms
constexpr int32_t kGainMaxStep = ONE_Q31 / 256;

// Whether a request (bRequest and bmRequestType, as the driver keeps them) is a class request addressed to our feature
// unit: recipient interface, with the unit's ID and the audio control interface's number in wIndex
bool isFeatureUnitRequest(uint16_t type, uint16_t index) {
	return (type & USB_BMREQUESTTYPETYPE) == USB_CLASS && (type & USB_BMREQUESTTYPERECIP) == USB_INTERFACE
	       && (index & 0xFF) == USB_PAUDIO_INTERFACE_CONTROL && (index >> 8) == USB_PAUDIO_FEATURE_UNIT_FROM_HOST;
}

// Brings hostGain's target up to date with what the host last set. Only does the floating point when that's changed
void updateTargetGain() {
	int16_t volume = hostVolume.load(std::memory_order_relaxed);
	bool mute = hostMute.load(std::memory_order_relaxed);
	if (volume == hostGain.volume && mute == hostGain.mute) {
		return;
	}
	hostGain.volume = volume;
	hostGain.mute = mute;
	if (mute || volume == kVolumeSilence) {
		hostGain.targetGain = 0;
	}
	else if (volume >= kVolumeMax) {
		hostGain.targetGain = ONE_Q31;
	}
	else {
		hostGain.targetGain = (q31_t)(std::pow(10.0f, (float)volume / (256.0f * 20.0f)) * 2147483648.0f);
	}
}

// Scales numFrames interleaved stereo frames by a gain that moves by step each frame, starting from gain
void applyGainRamp(int32_t* samples, size_t numFrames, q31_t gain, int32_t step) {
	for (size_t i = 0; i < numFrames; i++) {
		gain += step;
		samples[i * 2] = multiply_32x32_rshift32(samples[i * 2], gain) << 1;
		samples[i * 2 + 1] = multiply_32x32_rshift32(samples[i * 2 + 1], gain) << 1;
	}
}

// Applies the host's volume to frames just read from it - and to multitrack's second input, in samples2 - moving the
// gain towards the latest setting as it goes
void applyHostVolume(int32_t* samples, int32_t* samples2, size_t numFrames) {
	if (hostGain.gain == ONE_Q31 && hostGain.targetGain == ONE_Q31) {
		return; // Full volume - the samples go through untouched
	}
	auto frames = (int32_t)numFrames;
	int32_t step = std::clamp((hostGain.targetGain - hostGain.gain) / frames, -kGainMaxStep, kGainMaxStep);
	applyGainRamp(samples, numFrames, hostGain.gain, step);
	if (samples2 != nullptr) {
		applyGainRamp(samples2, numFrames, hostGain.gain, step);
	}
	hostGain.gain += step * frames;
	// Anything less than a step per frame short of the target is just what the division rounded off. More than that is
	// the rest of a change too big for this many frames, which carries on with the next ones
	if (std::abs(hostGain.targetGain - hostGain.gain) < frames) {
		hostGain.gain = hostGain.targetGain;
	}
}

/*********************************************************************************************************************
 * The DMA channels and the FIFO ports
 */

bool dmaEnabled(int32_t channel) {
	return DMACn(channel).CHSTAT_n & DMAC0_CHSTAT_n_EN;
}

// Stops a channel, waiting until any transfer it's in the middle of has finished, so it writes nothing more
void stopDma(int32_t channel) {
	DMACn(channel).CHCTRL_n = DMAC0_CHCTRL_n_CLREN | DMAC0_CHCTRL_n_CLRRQ;
	for (int32_t i = 0; i < 10000 && (DMACn(channel).CHSTAT_n & (DMAC0_CHSTAT_n_EN | DMAC0_CHSTAT_n_TACT)); i++) {}
	DMACn(channel).CHCTRL_n = DMAC0_CHCTRL_n_SWRST;
}

// Starts a channel on the chain of link descriptors at bus address descriptor
void startDmaChain(int32_t channel, uint32_t config, uint32_t descriptor) {
	auto& dma = DMACn(channel);
	dma.CHCFG_n = config;
	dma.NXLA_n = descriptor;
	dma.CHCTRL_n = DMAC0_CHCTRL_n_SWRST; // Clears the status a previous chain left, such as running out (DER)
	deluge::usb_audio::dma::barrier();
	dma.CHCTRL_n = DMAC0_CHCTRL_n_SETEN;
}

// Points a FIFO port at a pipe (value is the whole of DnFIFOSEL, pipe included) and waits for the controller to
// confirm
bool selectPipe(volatile uint16_t& fifoSel, uint16_t value) {
	fifoSel = value;
	for (int32_t i = 0; i < 10000; i++) {
		if ((fifoSel & USB_CURPIPE) == (value & USB_CURPIPE)) {
			return true;
		}
	}
	return false;
}

volatile uint16_t& pipeCtr(uint16_t pipe) {
	return (&USB200.PIPE1CTR)[pipe - USB_PIPE1];
}

// Waits for a pipe that's been set to NAK to finish any transaction it was in the middle of
void waitPipeIdle(uint16_t pipe) {
	for (int32_t i = 0; i < 10000 && (pipeCtr(pipe) & USB_PBUSY); i++) {}
}

// Sets or clears a pipe's BFRE. Only with the pipe at NAK and on no FIFO port - and its buffers need clearing after
void setBfre(uint16_t pipe, bool on) {
	USB200.PIPESEL = pipe;
	if (on) {
		USB200.PIPECFG |= USB_BFRE;
	}
	else {
		USB200.PIPECFG &= ~USB_BFRE;
	}
	USB200.PIPESEL = 0;
}

/*********************************************************************************************************************
 * The stream to the host
 */

// Starts the DMA on the first packet not yet sent. The first time in a stream, the FIFO port starts asking for
// transfers and the pipe starts answering the host
void launchToHost() {
	if (toHost.launched) {
		toHost.stops++; // It ran out of packets
	}
	startDmaChain(USB_AUDIO_TX_DMA_CHANNEL, kChcfgToHost, toHost.chain.restartAddress());
	if (!toHost.launched) {
		USB200.D0FIFOSEL |= USB_DREQE;
		usb_cstd_set_buf(USB_NULL, kPipeToHost);
		toHost.launched = true;
	}
}

// Puts as many of the frames written as there are whole packets of into packets, keeping kToHostTargetQueued queued.
// Returns whether the DMA had run out of packets, and was started again
bool queueToHostPackets() {
	bool restarted = false;
	while (toHost.written - toHost.sent >= PacketPacer::kMaxFrames) {
		toHost.chain.reclaim();
		uint32_t numFrames = toHost.pacer.nextSize(toHost.chain.queued());
		uint8_t* frames = &toHost.ring[(toHost.sent & (kRingFrames - 1)) * toHost.bytesPerFrame];
		if (!toHost.chain.push(busAddress(frames), numFrames * toHost.bytesPerFrame)) {
			// Every descriptor's in use - the host isn't taking them. What's waiting would be stale by the time it went
			toHost.sent = toHost.written;
			break;
		}
		toHost.sent += numFrames;
	}
	// Even with the queue full: the DMA may have stopped at the descriptor the last push made ready. What it's sent is
	// taken back first, so the queue's length and where it starts again are as of now
	toHost.chain.reclaim();
	if (dmaEnabled(USB_AUDIO_TX_DMA_CHANNEL)) {
		toHost.lastRunningTicks = getSystemTicks();
	}
	else if (toHost.chain.queued() >= (toHost.launched ? kToHostRestartQueued : kToHostTargetQueued)) {
		restarted = toHost.launched;
		launchToHost();
	}
	return restarted;
}

// Lets go of the endpoint and the FIFO port: the DMA stopped, the port deselected, nothing queued
void stopToHost() {
	CriticalSectionGuard guard;
	toHostStreaming = false;
	USB200.D0FIFOSEL &= ~USB_DREQE;
	stopDma(USB_AUDIO_TX_DMA_CHANNEL);
	usb_cstd_set_nak(USB_NULL, kPipeToHost);
	selectPipe(USB200.D0FIFOSEL, 0); // Let go of the pipe, so it can be reconfigured
	USB200.D0FBCFG = 0;
	toHost.chain.reset();
	toHost.launched = false;
}

void startToHost() {
	prepareDmaMemory();

	CriticalSectionGuard guard;
	stopDma(USB_AUDIO_TX_DMA_CHANNEL);
	usb_cstd_set_nak(USB_NULL, kPipeToHost);
	waitPipeIdle(kPipeToHost);
	usb_cstd_do_aclrm(USB_NULL, kPipeToHost); // Throw away anything left in its buffers

	// TENDE only changes with the port deselected and DMA requests off
	if (!selectPipe(USB200.D0FIFOSEL, USB_MBW_32)) {
		D_PRINTLN("USB audio: couldn't deselect D0FIFO");
		return;
	}
	USB200.D0FBCFG = kFbcfgTende;
	bool ready = selectPipe(USB200.D0FIFOSEL, USB_MBW_32 | kPipeToHost);
	for (int32_t i = 0; ready && i < 10000 && !(USB200.D0FIFOCTR & USB_FRDY); i++) {}
	if (!ready || !(USB200.D0FIFOCTR & USB_FRDY)) {
		D_PRINTLN("USB audio: couldn't select pipe %d", kPipeToHost);
		selectPipe(USB200.D0FIFOSEL, 0);
		USB200.D0FBCFG = 0;
		return;
	}
	setDMARS(USB_AUDIO_TX_DMA_CHANNEL, kDmarsD0Fifo);
	DMACn(USB_AUDIO_TX_DMA_CHANNEL).CHITVL_n = 0;
	DMACn(USB_AUDIO_TX_DMA_CHANNEL).CHEXT_n = 0;

	toHost.ring = multitrack ? mt.toHostRing : stereoToHostRing;
	toHost.bytesPerFrame = multitrack ? kMtToHostBytesPerFrame : kBytesPerFrame;
	toHost.chain.init(uncached(toHostDescriptors), busAddress(toHostDescriptors), kToHostDescriptors,
	                  busAddress(&USB200.D0FIFO.UINT32), kChcfgToHost);
	toHost.pacer.reset();
	toHost.written = 0;
	toHost.sent = 0;
	toHost.launched = false; // The pipe stays at NAK until there are packets for the host
	toHostStreaming = true;
}

/*********************************************************************************************************************
 * The stream from the host
 */

void stopFromHost() {
	CriticalSectionGuard guard;
	fromHostStreaming = false;
	USB200.D1FIFOSEL &= ~USB_DREQE;
	stopDma(USB_AUDIO_RX_DMA_CHANNEL);
	usb_cstd_set_nak(USB_NULL, kPipeFromHost);
	waitPipeIdle(kPipeFromHost);
	selectPipe(USB200.D1FIFOSEL, 0); // Let go of the pipe, so it can be reconfigured
	// BFRE goes back to how the driver set the pipe up, with the buffers cleared after it changes
	usb_cstd_do_aclrm(USB_NULL, kPipeFromHost);
	setBfre(kPipeFromHost, false);
	usb_cstd_do_aclrm(USB_NULL, kPipeFromHost);
}

void startFromHost() {
	prepareDmaMemory();

	CriticalSectionGuard guard;
	stopDma(USB_AUDIO_RX_DMA_CHANNEL);
	usb_cstd_set_nak(USB_NULL, kPipeFromHost);
	waitPipeIdle(kPipeFromHost);
	if (!selectPipe(USB200.D1FIFOSEL, USB_MBW_32)) {
		D_PRINTLN("USB audio: couldn't deselect D1FIFO");
		return;
	}
	// BFRE with DCLRM: the pipe clears each buffer once the DMA's read it out, and nothing waits for the CPU. BFRE
	// needs the pipe's buffers cleared after it changes
	usb_cstd_do_aclrm(USB_NULL, kPipeFromHost);
	setBfre(kPipeFromHost, true);
	usb_cstd_do_aclrm(USB_NULL, kPipeFromHost);

	// The ring, in equal parts, each part's descriptor linked to the next and the last to the first
	fromHost.ring = multitrack ? mt.fromHostRing : reinterpret_cast<uint8_t*>(stereoFromHostRing);
	constexpr uint32_t kPartBytes = kFromHostRingWords * sizeof(uint32_t) / kFromHostDescriptors;
	LinkDescriptor volatile* descriptors = uncached(fromHostDescriptors);
	for (size_t i = 0; i < kFromHostDescriptors; i++) {
		LinkDescriptor volatile& d = descriptors[i];
		d.header = deluge::usb_audio::dma::kHeaderLooping;
		d.source = busAddress(&USB200.D1FIFO.UINT32);
		d.destination = busAddress(fromHost.ring) + i * kPartBytes;
		d.bytes = kPartBytes;
		d.config = kChcfgFromHost;
		d.interval = 0;
		d.extension = 0;
		d.next = busAddress(&fromHostDescriptors[(i + 1) % kFromHostDescriptors]);
	}
	deluge::usb_audio::dma::barrier();

	if (!selectPipe(USB200.D1FIFOSEL, USB_MBW_32 | USB_DCLRM | kPipeFromHost)) {
		D_PRINTLN("USB audio: couldn't select pipe %d", kPipeFromHost);
		selectPipe(USB200.D1FIFOSEL, 0);
		usb_cstd_do_aclrm(USB_NULL, kPipeFromHost);
		setBfre(kPipeFromHost, false);
		usb_cstd_do_aclrm(USB_NULL, kPipeFromHost);
		return;
	}
	setDMARS(USB_AUDIO_RX_DMA_CHANNEL, kDmarsD1Fifo);
	DMACn(USB_AUDIO_RX_DMA_CHANNEL).CHITVL_n = 0;
	DMACn(USB_AUDIO_RX_DMA_CHANNEL).CHEXT_n = 0;
	startDmaChain(USB_AUDIO_RX_DMA_CHANNEL, kChcfgFromHost, busAddress(&fromHostDescriptors[0]));
	// The first descriptor loads as soon as the channel's enabled, which sets its current address to the ring's start -
	// where the position counts from, rather than wherever the last stream left it
	for (int32_t i = 0; i < 10000 && DMACn(USB_AUDIO_RX_DMA_CHANNEL).CRDA_n != busAddress(fromHost.ring); i++) {}
	if (DMACn(USB_AUDIO_RX_DMA_CHANNEL).CRDA_n != busAddress(fromHost.ring)) {
		D_PRINTLN("USB audio: the DMA from the host didn't load its first descriptor");
	}
	USB200.D1FIFOSEL |= USB_DREQE;

	fromHost.position.init(kFromHostRingWords);
	fromHost.countedWords = 0;
	fromHost.written = 0;
	fromHost.generation++;
	fromHostEverArrived = false;
	fromHostStalled = false;
	fromHostStreaming = true;

	usb_cstd_set_buf(USB_NULL, kPipeFromHost); // Start accepting packets
}

// Brings fromHost.written up to where the DMA's got to. Call more often than the ring fills (23ms)
void updateFromHostPosition() {
	uint32_t at = (DMACn(USB_AUDIO_RX_DMA_CHANNEL).CRDA_n - busAddress(fromHost.ring)) / sizeof(uint32_t);
	// The words the DMA wrote before it got there are read after this
	deluge::usb_audio::dma::barrier();
	uint32_t words = fromHost.position.update(at);
	uint32_t newFrames = (words - fromHost.countedWords) / kFromHostWordsPerFrame;
	if (newFrames == 0) {
		return;
	}
	fromHost.countedWords += newFrames * kFromHostWordsPerFrame;
	fromHost.written += newFrames;
	fromHostLastMoveTicks = getSystemTicks();
	fromHostEverArrived = true;
	if (fromHostStalled && fromHost.written - fromHostWrittenAtStall >= kFreshFrames) {
		fromHostStalled = false; // The host's carried on
	}
}

// After the render, with the DMA from the host between packets, its position is on a frame boundary - unless a packet
// that wasn't whole frames came in, which puts every frame after it a word out. Then this restarts the DMA a word
// further on, so the next packet starts a frame. The word between turns the frame it's in to noise, once
uint32_t fromHostRealigns = 0; // For looking at in a debugger

void realignFromHost() {
	auto& dma = DMACn(USB_AUDIO_RX_DMA_CHANNEL);
	uint32_t const ringStart = busAddress(fromHost.ring);
	uint32_t address = dma.CRDA_n;
	// Between packets: none waiting or being read, and the DMA not moving
	if ((USB200.D1FIFOCTR & USB_FRDY) || dma.CRDA_n != address) {
		return;
	}
	if (!deluge::usb_audio::dma::insideFrame((address - ringStart) / sizeof(uint32_t), kFromHostWordsPerFrame)) {
		return;
	}

	USB200.D1FIFOSEL &= ~USB_DREQE;
	dma.CHCTRL_n = DMAC0_CHCTRL_n_CLREN;
	for (int32_t i = 0; i < 10000 && (dma.CHSTAT_n & (DMAC0_CHSTAT_n_EN | DMAC0_CHSTAT_n_TACT)); i++) {}
	uint32_t at = (dma.CRDA_n - ringStart) / sizeof(uint32_t);
	// A packet that came in since started the DMA reading it: that carries on where it stopped, and the realigning
	// waits for the next render
	bool const between = !(USB200.D1FIFOCTR & USB_FRDY) && dma.CRDA_n == address;
	if (between) {
		at++;
		fromHostRealigns++;
	}

	auto restart = deluge::usb_audio::dma::ringRestartAt(at, kFromHostRingWords, kFromHostDescriptors);
	uint32_t descriptor = busAddress(&fromHostDescriptors[restart.part]);
	if (restart.entry) {
		LinkDescriptor volatile& d = *uncached(&fromHostEntryDescriptor);
		d.header = deluge::usb_audio::dma::kHeaderLooping;
		d.source = busAddress(&USB200.D1FIFO.UINT32);
		d.destination = ringStart + restart.word * sizeof(uint32_t);
		d.bytes = restart.words * sizeof(uint32_t);
		d.config = kChcfgFromHost;
		d.interval = 0;
		d.extension = 0;
		d.next = descriptor;
		descriptor = busAddress(&fromHostEntryDescriptor);
	}
	startDmaChain(USB_AUDIO_RX_DMA_CHANNEL, kChcfgFromHost, descriptor);
	USB200.D1FIFOSEL |= USB_DREQE;
	// The position counts the word skipped as received, so the frames carry on from a whole number of words
}

// The stream to the host ran out of packets, and has just been restarted. If the host was sending right up to then,
// watch whether it carries on
void noteToHostStall(uint32_t lastRunningTicks) {
	if (fromHostStreaming && fromHostEverArrived
	    && (int32_t)(fromHostLastMoveTicks - lastRunningTicks) >= -(int32_t)kStallSlackTicks) {
		fromHostStalled = true;
		fromHostWrittenAtStall = fromHost.written;
	}
}

// Asks the USB task to reconnect us, if the host's given up sending after a stall
void checkForAbandonedStream() {
	if (fromHostStalled && reconnect == Reconnect::IDLE
	    && (int32_t)(getSystemTicks() - fromHostLastMoveTicks) >= (int32_t)kAbandonedTicks) {
		fromHostStalled = false;
		reconnect = Reconnect::WANTED; // The USB task takes it from here
	}
}

/*********************************************************************************************************************
 * Reading the audio from the host. The endpoint's asynchronous with implicit feedback, so a host that supports that
 * sends us exactly as many frames as we send it, which follows our sample clock - and they can be copied straight
 * through. Hosts that ignore it send at their own clock's 44.1kHz, which drifts slowly against ours (around 4 frames a
 * second at 100ppm), so as a fallback we drop or repeat a single frame now and then to keep the ring at a steady fill.
 */

// How far ahead of the codec's playback we aim to have the host's audio, in frames. That's what's in the ring past the
// read position, plus what's already queued in the TX buffer in front of the render reading it - which is anywhere from
// almost nothing to a whole TX buffer (128 frames), depending on how busy the audio routine is. Steering by the fill
// alone, as we used to, chased those swings: a busy Deluge kept running the ring dry and restarting it. This only moves
// with the host's clock against ours. A render window can take up to 128 frames, and needs them all there already -
// the worst case for queued + window is ~190 - and packets bring ~44 at a time
constexpr uint32_t kFromHostTargetLatency = 256;
// How far the (averaged) latency can drift before we drop or repeat a frame. Packet and render timing jitter alone move
// it a lot less than this once averaged
constexpr int32_t kFromHostTolerance = 48;
// At most one correction per this many frames (~23ms): ~1000ppm of correction - far more than any clock mismatch - but
// spread out, so it's never more than a single, isolated frame
constexpr uint32_t kFromHostCorrectionInterval = 1024;

struct {
	uint32_t generation = 0;
	bool primed = false;
	uint32_t readFrame = 0;
	int32_t averageLatency = kFromHostTargetLatency << 8; // 24.8 fixed point
	uint32_t framesSinceCorrection = 0;
} fromHostReader;

// Throws away numFrames frames of audio from the host - for when the audio engine has skipped ahead
void skipFromHost(uint32_t numFrames) {
	auto& reader = fromHostReader;
	if (!reader.primed || reader.generation != fromHost.generation) {
		return; // It'll start from the latest audio anyway
	}
	uint32_t written = fromHost.written;
	if (numFrames >= written - reader.readFrame) {
		reader.readFrame = written;
		reader.primed = false;
	}
	else {
		reader.readFrame += numFrames;
	}
}

// Copies numFrames frames of audio from the host, interleaved stereo, into output - and with multitrack, its second
// input into output2. txQueued is how many frames the codec has to play before it gets to these
void readFromHost(int32_t* output, int32_t* output2, size_t numFrames, uint32_t txQueued) {
	auto& reader = fromHostReader;
	uint32_t written = fromHost.written;
	if (reader.generation != fromHost.generation) {
		// A new stream - anything left in the ring is from the last one
		reader.generation = fromHost.generation;
		reader.readFrame = written;
		reader.primed = false;
	}

	uint32_t fill = written - reader.readFrame;

	if (!reader.primed || fill > kRingFrames - 64) {
		// Waiting for enough to arrive - or way behind, because the host sped up enormously or we stalled. Either way,
		// (re)start the read position at the target fill
		if (fill > kRingFrames) {
			reader.readFrame = written; // Must have been from the previous stream
			fill = 0;
		}
		if (fill + txQueued < kFromHostTargetLatency) {
			std::memset(output, 0, numFrames * sizeof(StereoSample));
			if (output2 != nullptr) {
				std::memset(output2, 0, numFrames * sizeof(StereoSample));
			}
			return;
		}
		fill = kFromHostTargetLatency - txQueued;
		reader.readFrame = written - fill;
		reader.primed = true;
		reader.averageLatency = kFromHostTargetLatency << 8;
		reader.framesSinceCorrection = 0;
	}

	// Fallback for hosts not following our clock: nudge the read position by a frame if the latency's drifted
	reader.averageLatency += ((int32_t)((fill + txQueued) << 8) - reader.averageLatency) >> 5;
	reader.framesSinceCorrection += numFrames;
	if (reader.framesSinceCorrection >= kFromHostCorrectionInterval) {
		int32_t error = (reader.averageLatency >> 8) - (int32_t)kFromHostTargetLatency;
		if (error > kFromHostTolerance && fill > 0) {
			reader.readFrame++; // Host's faster - drop a frame
			fill--;
			reader.framesSinceCorrection = 0;
		}
		else if (error < -kFromHostTolerance && fill > numFrames) {
			reader.readFrame--; // Host's slower - repeat a frame
			fill++;
			reader.framesSinceCorrection = 0;
		}
	}

	size_t numToCopy = std::min<size_t>(numFrames, fill);
	auto* frames = reinterpret_cast<StereoSample*>(output);
	if (multitrack) {
		unpackFromHostRing(reader.readFrame, output, output2, numToCopy);
	}
	else {
		copyFromRing(uncached(reinterpret_cast<StereoSample const*>(fromHost.ring)), reader.readFrame, frames,
		             numToCopy);
	}
	reader.readFrame += numToCopy;

	if (numToCopy < numFrames) {
		// Ran out - the host's stopped sending, or fallen behind. Silence until there's enough again
		std::memset(&frames[numToCopy], 0, (numFrames - numToCopy) * sizeof(StereoSample));
		if (output2 != nullptr) {
			std::memset(&output2[numToCopy * 2], 0, (numFrames - numToCopy) * sizeof(StereoSample));
		}
		reader.primed = false;
		D_PRINTLN("USB audio: input underrun");
	}
}

} // namespace

/*********************************************************************************************************************
 * Hooks for the Renesas USB driver
 */

namespace {
uint8_t currentConfiguration() {
	return multitrack ? USB_PAUDIO_CONFIG_MULTITRACK : active ? USB_PAUDIO_CONFIG_STEREO : USB_PAUDIO_CONFIG_MIDI_ONLY;
}
} // namespace

extern "C" uint8_t usbAudioStartPeripheral(void) {
	using deluge::usb_audio::Mode;
	Mode mode = FlashStorage::usbAudioMode;
	if (mode == Mode::MULTITRACK && !allocateMultitrack()) {
		D_PRINTLN("USB audio: no memory for multitrack - stereo instead");
		mode = Mode::STEREO;
	}
	active = (mode != Mode::OFF);
	multitrack = (mode == Mode::MULTITRACK);
	return currentConfiguration();
}

extern "C" uint8_t usbAudioSetPaused(bool paused) {
	static bool activeBefore = false;
	static bool multitrackBefore = false;
	if (paused) {
		activeBefore = active;
		multitrackBefore = multitrack;
	}
	active = !paused && activeBefore;
	multitrack = !paused && multitrackBefore;
	reconnect = Reconnect::IDLE; // Whoever's pausing us deals with the connection
	fromHostStalled = false;
	return currentConfiguration();
}

extern "C" bool usbAudioActive(void) {
	return active;
}

extern "C" void usbAudioSetInterface(uint16_t interfaceNumber, uint16_t alternateSetting) {
	if (!active) {
		return; // MIDI-only configuration - interface numbers don't mean the same
	}
	// Both of the out stream's streaming alternate settings use the same pipe and format. Only how the host times its
	// packets differs - readFromHost() copes with either
	switch (interfaceNumber) {
	case USB_PAUDIO_INTERFACE_STREAM_OUT:
		if (fromHostStreaming) {
			stopFromHost();
		}
		if (alternateSetting) {
			startFromHost();
		}
		break;

	case USB_PAUDIO_INTERFACE_STREAM_IN:
		if (toHostStreaming) {
			stopToHost();
		}
		if (alternateSetting) {
			startToHost();
		}
		break;

	default:
		break;
	}
}

extern "C" void usbAudioStopAll(void) {
	if (fromHostStreaming) {
		stopFromHost();
	}
	if (toHostStreaming) {
		stopToHost();
	}
}

extern "C" void usbAudioBusReset(void) {
	usbAudioStopAll();
	// A host only tells us the volume it wants once it's enumerated us, and some never do. So each one starts from the
	// feature unit's defaults - full volume, not muted - rather than whatever the last host left behind
	hostVolume.store(kVolumeMax, std::memory_order_relaxed);
	hostMute.store(false, std::memory_order_relaxed);
}

extern "C" uint16_t usbAudioHandleBrdy(uint16_t pipeBits) {
	// The DMA looks after our pipes, so we don't enable their BRDY interrupts - but they still get flagged, and we
	// don't want the MIDI code thinking they're for it
	uint16_t ours = pipeBits & kPipeBits;
	if (ours) {
		USB200.BRDYSTS = (uint16_t)~ours;
	}
	return ours;
}

namespace {
// Puts a streaming pipe back to answering the host, if anything's set it to NAK or STALL behind our back. Returns
// whether it had to
bool ensurePipeAccepting(uint16_t pipe) {
	uint16_t pid = pipeCtr(pipe) & USB_PID;
	if (pid == USB_PID_BUF) {
		return false;
	}
	if (pid & USB_PID_STALL) {
		usb_cstd_clr_stall(USB_NULL, pipe);
	}
	usb_cstd_set_buf(USB_NULL, pipe);
	return true;
}
uint32_t pipeRecoveries = 0; // For looking at in a debugger
} // namespace

extern "C" void usbAudioServiceTask(void) {
	{
		CriticalSectionGuard guard;
		if (fromHostStreaming && ensurePipeAccepting(kPipeFromHost)) {
			pipeRecoveries++;
		}
		if (toHostStreaming && toHost.launched && ensurePipeAccepting(kPipeToHost)) {
			pipeRecoveries++;
		}
	}

	switch (reconnect) {
	case Reconnect::WANTED:
		// Just as if the cable had been unplugged: streaming stops, the pipes are cleared, and the pull-up goes, which
		// the host sees as us disconnecting
		D_PRINTLN("USB audio: the host stopped sending after a stall - reconnecting");
		usb_pstd_detach_process();
		detachedTicks = getSystemTicks();
		reconnect = Reconnect::DETACHED;
		reconnects++;
		break;

	case Reconnect::DETACHED:
		if ((int32_t)(getSystemTicks() - detachedTicks) >= (int32_t)kDetachedTicks) {
			// And plugged back in: the host resets us and enumerates us all over again. Detaching stopped the
			// transceiver's clock, which a USB interrupt would otherwise restart first
			usb_pstd_self_clock();
			hw_usb_pset_dprpu();
			reconnect = Reconnect::IDLE;
		}
		break;

	case Reconnect::IDLE:
		break;
	}
}

extern "C" bool usbAudioClassRequest(uint16_t type, uint16_t value, uint16_t index, uint16_t length) {
	if (!active || !isFeatureUnitRequest(type, index)) {
		return false;
	}
	uint8_t request = type >> 8;
	uint8_t control = value >> 8;
	uint8_t channel = value & 0xFF;

	if (channel == 0 && control == kControlMute) {
		if (request == kRequestSetCur && length == 1) {
			usb_pstd_ctrl_write(1, controlBuffer);
			return true;
		}
		if (request == kRequestGetCur) {
			controlBuffer[0] = hostMute.load(std::memory_order_relaxed);
			usb_pstd_ctrl_read(std::min<uint32_t>(length, 1), controlBuffer);
			return true;
		}
	}
	else if (channel == 0 && control == kControlVolume) {
		if (request == kRequestSetCur && length == 2) {
			usb_pstd_ctrl_write(2, controlBuffer);
			return true;
		}
		std::optional<int16_t> answer;
		switch (request) {
		case kRequestGetCur:
			answer = hostVolume.load(std::memory_order_relaxed);
			break;
		case kRequestGetMin:
			answer = kVolumeMin;
			break;
		case kRequestGetMax:
			answer = kVolumeMax;
			break;
		case kRequestGetRes:
			answer = kVolumeRes;
			break;
		default:
			break;
		}
		if (answer) {
			controlBuffer[0] = (uint8_t)*answer;
			controlBuffer[1] = (uint8_t)((uint16_t)*answer >> 8);
			usb_pstd_ctrl_read(std::min<uint32_t>(length, 2), controlBuffer);
			return true;
		}
	}

	usb_pstd_set_stall_pipe0(); // Something this feature unit doesn't have
	return true;
}

extern "C" void usbAudioClassRequestWriteDone(uint16_t type, uint16_t value, uint16_t index) {
	if (!active || !isFeatureUnitRequest(type, index) || (type >> 8) != kRequestSetCur || (value & 0xFF) != 0) {
		return;
	}
	switch (value >> 8) {
	case kControlMute:
		hostMute.store(controlBuffer[0] != 0, std::memory_order_relaxed);
		break;
	case kControlVolume: {
		auto volume = (int16_t)(controlBuffer[0] | (controlBuffer[1] << 8));
		if (volume != kVolumeSilence) {
			volume = std::clamp(volume, kVolumeMin, kVolumeMax);
		}
		hostVolume.store(volume, std::memory_order_relaxed);
		break;
	}
	default:
		break;
	}
}

/*********************************************************************************************************************
 * For the audio engine
 */

namespace deluge::usb_audio {

bool multitrackActive() {
	return multitrack;
}

bool routingToTrackBuses = false;

void startRender(bool routeTracks) {
	routingToTrackBuses = multitrack && routeTracks;
	trackBusesUsed = 0;
}

// Only runs while the reverb send goes to the host, so it lives in SDRAM, costing no internal RAM while it doesn't
PLACE_SDRAM_TEXT void mixReverbSend(uint8_t routing, std::span<const int32_t> send) {
	if (isMonoRouting(routing)) {
		uint8_t const channel = routing - kFirstMonoRouting; // 0 for channel 3
		std::span<StereoSample> const bus = trackBus(channel / 2 + 1, send.size());
		auto const side = (channel & 1) ? &StereoSample::r : &StereoSample::l;
		for (size_t i = 0; i < send.size(); i++) {
			bus[i].*side += signed_saturate<32 - kReverbSendShift>(send[i]) << kReverbSendShift;
		}
	}
	else {
		std::span<StereoSample> const bus = trackBus(routing, send.size());
		for (size_t i = 0; i < send.size(); i++) {
			bus[i].addMono(signed_saturate<32 - kReverbSendShift>(send[i]) << kReverbSendShift);
		}
	}
}

std::span<StereoSample> trackBus(uint8_t bus, size_t numSamples) {
	uint8_t const bit = 1 << (bus - 1);
	StereoSample* buffer = mt.trackBuses[bus - 1];
	if (!(trackBusesUsed & bit)) {
		std::memset(buffer, 0, numSamples * sizeof(StereoSample));
		trackBusesUsed |= bit;
	}
	return {buffer, numSamples};
}

std::span<StereoSample> trackDestination(uint8_t routing, size_t numSamples) {
	if (!isMonoRouting(routing)) {
		return trackBus(routing, numSamples);
	}
	std::memset(mt.monoTrack, 0, numSamples * sizeof(StereoSample));
	return {mt.monoTrack, numSamples};
}

void mixToMonoChannel(uint8_t routing, std::span<const StereoSample> rendered) {
	uint8_t const channel = routing - kFirstMonoRouting; // 0 for channel 3
	std::span<StereoSample> const bus = trackBus(channel / 2 + 1, rendered.size());
	auto const side = (channel & 1) ? &StereoSample::r : &StereoSample::l;
	for (size_t i = 0; i < rendered.size(); i++) {
		bus[i].*side += (rendered[i].l >> 1) + (rendered[i].r >> 1);
	}
}

bool receivingFromHost() {
	return fromHostStreaming;
}

bool sendingToHost() {
	return toHostStreaming;
}

uint8_t numInputs() {
	return multitrack ? kMaxInputs : 1;
}

uint8_t resolveInput(uint8_t input) {
	return (input < numInputs()) ? input : 0;
}

int32_t* getInputRingStart(uint8_t input) {
	return (resolveInput(input) == 1) ? mt.inputRing2 : inputRing;
}

int32_t* getInputRingEnd(uint8_t input) {
	return getInputRingStart(input) + SSI_RX_BUFFER_NUM_SAMPLES * NUM_MONO_INPUT_CHANNELS;
}

int32_t* toInputRing(int32_t const* rxPosition, uint8_t input) {
	return getInputRingStart(input) + (rxPosition - getRxBufferStart());
}

void fillInputRing(uint32_t rxPosition, size_t numSamples, size_t txQueued) {
	constexpr uint32_t kRingFrames = SSI_RX_BUFFER_NUM_SAMPLES;
	updateTargetGain();
	if (fromHostStreaming) {
		updateFromHostPosition();
		checkForAbandonedStream();
	}
	uint32_t startFrame = (reinterpret_cast<int32_t*>(rxPosition) - getRxBufferStart()) / NUM_MONO_INPUT_CHANNELS;

	// Normally we pick up exactly where the last render left off. If the RX position has jumped (see
	// AudioEngine::slowRoutine()), clear the gap, so anything reading back through it gets silence rather than old
	// audio. The jump's because the audio routine fell a whole TX buffer behind the codec, which the host's audio
	// didn't, so skip the same amount of that too - or it'd end up that much further ahead of the codec
	uint32_t gap = (startFrame - inputRingWriteFrame) & (kRingFrames - 1);
	if (gap != 0) {
		if (gap < kRingFrames / 2) {
			for (uint32_t frame = inputRingWriteFrame; frame != startFrame; frame = (frame + 1) & (kRingFrames - 1)) {
				inputRing[frame * 2] = 0;
				inputRing[frame * 2 + 1] = 0;
				if (multitrack) {
					mt.inputRing2[frame * 2] = 0;
					mt.inputRing2[frame * 2 + 1] = 0;
				}
			}
			if (fromHostStreaming) {
				skipFromHost(gap);
			}
		}
		inputRingWriteFrame = startFrame;
	}

	while (numSamples) {
		size_t numThisTime = std::min<size_t>(numSamples, kRingFrames - inputRingWriteFrame);
		int32_t* output = &inputRing[inputRingWriteFrame * 2];
		int32_t* output2 = multitrack ? &mt.inputRing2[inputRingWriteFrame * 2] : nullptr;
		if (fromHostStreaming) {
			readFromHost(output, output2, numThisTime, txQueued);
			applyHostVolume(output, output2, numThisTime);
			inputRingSilentFrames = 0;
		}
		else if (inputRingSilentFrames < kRingFrames) {
			std::memset(output, 0, numThisTime * sizeof(StereoSample));
			if (output2 != nullptr) {
				std::memset(output2, 0, numThisTime * sizeof(StereoSample));
			}
			inputRingSilentFrames += numThisTime;
		}
		inputRingWriteFrame = (inputRingWriteFrame + numThisTime) & (kRingFrames - 1);
		txQueued += numThisTime;
		numSamples -= numThisTime;
	}
}

void sendToHost(std::span<const StereoSample> frames, size_t renderOffset) {
	while (!frames.empty() && toHostStreaming) {
		size_t const numFrames = std::min<size_t>(frames.size(), kToHostMaxPiece);
		// The frames waiting for packets, and those of the packets queued as of the last afterRender() - at most, as
		// the DMA's only sent more since
		uint32_t inUse = (toHost.written - toHost.sent) + toHost.chain.queued() * PacketPacer::kMaxFrames;
		if (inUse + numFrames <= kRingFrames) {
			packToHostRing(toHost.written, frames.data(), renderOffset, numFrames);
			toHost.written += numFrames;
		}
		// Otherwise there's no room - the host's been taking nothing - and these are dropped
		frames = frames.subspan(numFrames);
		renderOffset += numFrames;
	}
}

void afterRender() {
	if (toHostStreaming) {
		bool restarted = false;
		uint32_t const lastRunningTicks = toHost.lastRunningTicks;
		{
			// The USB task starts and stops the stream, and must find it whole
			CriticalSectionGuard guard;
			if (toHostStreaming) {
				restarted = queueToHostPackets();
			}
		}
		if (restarted) {
			noteToHostStall(lastRunningTicks);
		}
	}
	if (fromHostStreaming) {
		CriticalSectionGuard guard;
		if (fromHostStreaming) {
			realignFromHost();
		}
	}
}

} // namespace deluge::usb_audio
