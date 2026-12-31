#include "app/remote_display.h"

#include "base/notify/notice_queue.h"
#include "board_config.h" // PLACE_SDRAM_DATA
#include "definitions_cxx.hpp"
#include "io/midi/midi_engine.h"
#include "processing/engines/audio_engine.h"
#include "runtime/app_loop.h"
#include "storage/storage_manager.h"

import std.compat;

import deluge.midi.device;
import deluge.midi.seven_bit;

namespace deluge::app::remote_display {
namespace {

/// The most packed bytes a whole frame can take: 768 bytes, seven to every eight, rounded up.
constexpr std::size_t kMaxPackedBytes = 922;
/// How long a streaming request lasts, in audio samples: two seconds, renewed by each request.
constexpr uint32_t kStreamSamples = 2 * kSampleRate;
/// The send buffer room below which a delta waits: half the serial buffer, as USB drains far sooner.
constexpr int32_t kMinSendSpace = 512;
/// How long a delta waits for the send buffer to drain.
constexpr deluge::runtime::Micros kRetryUs = 100'000;

/// The reply's header: the Deluge's SysEx id, the HID command and the display reply.
constexpr std::array<uint8_t, 7> kReplyHeader{0xF0, 0x00, 0x21, 0x7B, 0x01, 0x02, 0x40};
/// The header's last byte: what the reply carries.
enum class Reply : uint8_t { Frame = 0x00, PackedFrame = 0x01, Delta = 0x02 };

struct State {
	/// The main panel's last frame, which the shell sent; none before the first.
	const uint8_t* frame = nullptr;
	/// The device streaming the display; none while no device asked.
	deluge::midi::Device* streaming = nullptr;
	/// The audio sample the stream ends at.
	uint32_t stream_until = 0;
	/// What was last sent as deltas, so the next sends only what changed.
	std::array<uint8_t, kFrameBytes> sent{};
	/// Whether the next delta sends the whole frame: the stream is new, or asked to start whole.
	bool send_whole = true;
	/// The retry job; none until `register_job`.
	deluge::runtime::JobId job = deluge::runtime::kNoJob;
};

State& state() {
	PLACE_SDRAM_DATA static State s;
	return s;
}

/// @brief The SysEx buffer with @p kind's reply header written into it.
uint8_t* begin_reply(Reply kind) {
	uint8_t* const reply = midiEngine.sysex_fmt_buffer;
	std::ranges::copy(kReplyHeader, reply);
	reply[kReplyHeader.size()] = std::to_underlying(kind);
	return reply;
}

/// @brief End the reply whose packed body is @p packed bytes from @p body and send it to @p to.
void send_reply(deluge::midi::Device& to, const uint8_t* reply, uint8_t* body, std::size_t packed) {
	body[packed] = 0xF7;
	midiEngine.send_sysex(to, reply, static_cast<int32_t>(body + packed + 1 - reply));
}

/// @brief One whole frame from @p bytes to @p to, packed seven bits to the byte, run-length packed when @p rle.
void send_whole_frame(deluge::midi::Device& to, std::span<const uint8_t> bytes, bool rle) {
	uint8_t* const reply = begin_reply(rle ? Reply::PackedFrame : Reply::Frame);
	uint8_t* const body = reply + kReplyHeader.size() + 2;
	body[-1] = 0; // where the frame starts, in 32-byte blocks
	const std::span<uint8_t> out{body, kMaxPackedBytes};
	const std::optional<std::size_t> packed =
	    rle ? deluge::midi::seven_bit::pack_rle(out, bytes) : deluge::midi::seven_bit::pack(out, bytes);
	if (!packed) {
		(void)deluge::base::notify::notice_popup("error: fail", 0, false);
		return;
	}
	send_reply(to, reply, body, *packed);
}

/// @brief The pages that changed since the last delta, sent to @p to: the whole frame when the stream starts whole.
void send_delta(deluge::midi::Device& to) {
	State& s = state();
	const std::span<const uint8_t> frame{s.frame, kFrameBytes};
	// Compared and sent in 8-byte blocks: a block is one column of the page pair it starts in.
	constexpr std::size_t kBlock = 8;
	std::size_t first = 0;
	std::size_t last = kFrameBytes / kBlock - 1;
	if (!s.send_whole) {
		const auto changed = [&](std::size_t b) {
			return !std::ranges::equal(frame.subspan(b * kBlock, kBlock),
			                           std::span{s.sent}.subspan(b * kBlock, kBlock));
		};
		const auto blocks = std::views::iota(std::size_t{0}, kFrameBytes / kBlock);
		const auto from = std::ranges::find_if(blocks, changed);
		if (from == blocks.end()) {
			return;
		}
		first = *from;
		last = *std::ranges::find_if(blocks | std::views::reverse, changed);
	}
	const std::size_t count = last - first + 1;
	uint8_t* const reply = begin_reply(Reply::Delta);
	uint8_t* const at = reply + kReplyHeader.size() + 1;
	at[0] = static_cast<uint8_t>(first);
	at[1] = static_cast<uint8_t>(count);
	uint8_t* const body = at + 2;
	const std::span<const uint8_t> changed = frame.subspan(first * kBlock, count * kBlock);
	const std::optional<std::size_t> packed = deluge::midi::seven_bit::pack_rle({body, kMaxPackedBytes}, changed);
	if (!packed || *packed == 0) {
		return;
	}
	std::ranges::copy(changed, s.sent.begin() + static_cast<std::ptrdiff_t>(first * kBlock));
	// Spent only by a send: a whole frame that could not be packed is asked for again by the next delta.
	s.send_whole = false;
	send_reply(to, reply, body, *packed);
}

/// @brief A delta to the streaming device, while its stream lasts; it waits while the device's send buffer is full.
void send_if_changed() {
	const State& s = state();
	if (s.streaming == nullptr || s.frame == nullptr
	    || static_cast<int32_t>(AudioEngine::audioSampleTimer - s.stream_until) > 0) {
		return;
	}
	if (midiEngine.send_buffer_space(*s.streaming) < kMinSendSpace) {
		if (s.job != deluge::runtime::kNoJob) {
			deluge::runtime::appLoop.requestAt(s.job, deluge::runtime::nowUs() + kRetryUs);
		}
		return;
	}
	send_delta(*s.streaming);
}

/// @brief The card's current read block, as a whole frame's worth of bytes: a debugging aid.
void send_read_block(deluge::midi::Device& to) {
	const std::span<const uint8_t> block{reinterpret_cast<const uint8_t*>(smDeserializer.fileClusterBuffer),
	                                     kFrameBytes};
	send_whole_frame(to, block, false);
}

} // namespace

void show_frame(std::span<const uint8_t> bytes, uint16_t /*width*/, uint16_t /*height*/) {
	if (bytes.size() < kFrameBytes) {
		return;
	}
	state().frame = bytes.data();
	send_if_changed();
}

void received(deluge::midi::GroupRef from, const uint8_t* data, int32_t len) {
	if (len < 3) {
		return;
	}
	deluge::midi::Device& device = from.device();
	State& s = state();
	switch (data[1]) {
	case 0: // the display
		switch (const uint8_t mode = data[2]) {
		case 0:
		case 1:
			if (s.frame != nullptr) {
				send_whole_frame(device, {s.frame, kFrameBytes}, mode == 1);
			}
			break;
		case 2:
		case 3:
			if (mode == 3 || s.streaming != &device) {
				s.send_whole = true;
			}
			s.streaming = &device;
			s.stream_until = AudioEngine::audioSampleTimer + kStreamSamples;
			send_if_changed();
			break;
		default:
			break;
		}
		break;
	case 2: // the card's read block
		send_read_block(device);
		break;
	default:
		break;
	}
}

void register_job() {
	state().job = deluge::runtime::appLoop.add("remote display", &send_if_changed, deluge::runtime::kNever, 0);
}

} // namespace deluge::app::remote_display
