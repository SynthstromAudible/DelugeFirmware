/// @file
/// @brief The remote display: a MIDI device that asks for the display reads back the frame the shell last sent the
///        main panel, whole or as the deltas of a stream.

#include "app/remote_display.h"
#include "definitions_cxx.hpp" // kSampleRate
#include "integration/scenarios/support/usb_midi_capture.h"
#include "io/midi/usb_endpoints.h"
#include "libdeluge/midi_io.h"
#include "libdeluge/timed_output.h"
#include "processing/engines/audio_engine.h"
#include "runtime/app_loop.h"
#include "support/midi_live_group.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "cppspec.hpp"
#include "support/spec_main.h"

import deluge.midi.seven_bit;

namespace remote_display = deluge::app::remote_display;
using deluge::scenarios::usb_midi::SysexLoopback;

namespace {

using Frame = std::array<uint8_t, remote_display::kFrameBytes>;

/// The reply header's bytes ahead of what the reply carries: the Deluge's SysEx id, the HID command and the reply flag.
constexpr std::size_t kHeader = 7;

/// @brief A frame whose every byte differs from its neighbours', offset by @p seed.
Frame patterned(uint8_t seed) {
	Frame f{};
	for (std::size_t i = 0; i < f.size(); i++) {
		f[i] = static_cast<uint8_t>((i * 37) + seed);
	}
	return f;
}

/// @brief The device asking: @p mode of the display request.
void ask(SysexLoopback& device, uint8_t mode) {
	const std::array<uint8_t, 3> command{0x02, 0x00, mode};
	remote_display::received(deluge::test::group_of(device.device), command.data(), command.size());
	device.collect();
}

/// @brief What a reply carries: the kind byte, the bytes after it and before the body, and the body unpacked; none
///        of it when the reply was no SysEx display reply.
struct Reply {
	bool parsed = false;
	uint8_t kind = 0xFF;
	std::vector<uint8_t> lead;
	std::vector<uint8_t> body;
};

/// @brief @p raw's parts, its body unpacked run-length when @p rle; the lead is @p lead_bytes long.
Reply read_reply(const std::string& raw, std::size_t lead_bytes, bool rle) {
	const std::vector<uint8_t> bytes(raw.begin(), raw.end());
	if (bytes.size() < kHeader + 1 + lead_bytes + 1 || bytes.back() != 0xF7) {
		return {};
	}
	Reply r;
	r.kind = bytes[kHeader];
	r.lead.assign(bytes.begin() + kHeader + 1, bytes.begin() + kHeader + 1 + static_cast<std::ptrdiff_t>(lead_bytes));
	const std::span<const uint8_t> packed{bytes.data() + kHeader + 1 + lead_bytes,
	                                      bytes.size() - (kHeader + 1 + lead_bytes) - 1};
	std::vector<uint8_t> out(remote_display::kFrameBytes);
	const std::optional<std::size_t> n =
	    rle ? deluge::midi::seven_bit::unpack_rle(out, packed) : deluge::midi::seven_bit::unpack(out, packed);
	if (!n) {
		return {};
	}
	out.resize(*n);
	r.body = std::move(out);
	r.parsed = true;
	return r;
}

/// @brief The device asking, which outlives the examples: the remote display keeps the device that streams, and
///        the examples leave it with no route, so what a later frame sends it goes nowhere.
SysexLoopback& asking() {
	static SysexLoopback device{"REMOTE-DISPLAY", 6};
	return device;
}

/// @brief The frame shown, which outlives the examples: the remote display keeps the last frame and reads it again.
Frame& shown() {
	static Frame frame{};
	return frame;
}

/// @brief Show @p frame as the shell does, the device's replies until now dropped.
void show(const Frame& frame) {
	shown() = frame;
	remote_display::show_frame(shown(), 128, 48);
	asking().collect();
	asking().history.clear();
}

} // namespace

// clang-format off
describe remote_display_frames("app remote display, the shell's frames over MIDI SysEx", $ {
	before_each([] {
		deluge_host_usb_midi_attach(true);
		deluge::midi::usb_endpoints().poll(); // the computer's connection is seen, so a send can go
		asking().attach();
		asking().collect();
		asking().history.clear();
	});
	after_each([] { asking().device.routes().clear(); });

	it("answers a frame request with the shell's last frame, packed seven bits to the byte", _ {
		SysexLoopback& device = asking();
		const Frame frame = patterned(1);
		show(frame);

		ask(device, 0);

		expect(device.history.size()).to_equal(std::size_t{1});
		const Reply reply = read_reply(device.lastReply, 1, false);
		expect(reply.parsed).to_be_true("the reply is a whole frame");
		expect(reply.kind).to_equal(uint8_t{0x00});
		expect(reply.body).to_equal(std::vector<uint8_t>(frame.begin(), frame.end()));
	});

	it("answers a run-length request with the same frame, run-length packed", _ {
		SysexLoopback& device = asking();
		Frame frame{};
		std::fill_n(frame.begin(), 400, uint8_t{0xFF});
		show(frame);

		ask(device, 1);

		const Reply reply = read_reply(device.lastReply, 1, true);
		expect(reply.parsed).to_be_true("the reply is a run-length frame");
		expect(reply.kind).to_equal(uint8_t{0x01});
		expect(reply.body).to_equal(std::vector<uint8_t>(frame.begin(), frame.end()));
	});

	it("streams the whole frame first, then only the blocks a later frame changed, and nothing for no change", _ {
		SysexLoopback& device = asking();
		Frame frame = patterned(2);
		show(frame);

		ask(device, 3);
		const Reply whole = read_reply(device.lastReply, 2, true);
		expect(whole.parsed).to_be_true("the stream opens with a delta");
		expect(whole.kind).to_equal(uint8_t{0x02});
		expect(whole.lead).to_equal(std::vector<uint8_t>{0, 96});
		expect(whole.body).to_equal(std::vector<uint8_t>(frame.begin(), frame.end()));

		frame[(8 * 10) + 3] ^= 0x7F;
		shown() = frame;
		remote_display::show_frame(shown(), 128, 48);
		device.collect();
		const Reply delta = read_reply(device.lastReply, 2, true);
		expect(delta.parsed).to_be_true("a changed frame sends a delta");
		expect(delta.lead).to_equal(std::vector<uint8_t>{10, 1});
		expect(delta.body).to_equal(std::vector<uint8_t>(frame.begin() + 80, frame.begin() + 88));

		device.history.clear();
		remote_display::show_frame(shown(), 128, 48);
		device.collect();
		expect(device.history.empty()).to_be_true("an unchanged frame sends nothing");
	});

	it("renews a stream its own device asks for again without starting it whole", _ {
		SysexLoopback& device = asking();
		Frame frame = patterned(3);
		show(frame);
		ask(device, 3);

		frame[(8 * 20) + 1] ^= 0x7F;
		shown() = frame;
		ask(device, 2);

		const Reply delta = read_reply(device.lastReply, 2, true);
		expect(delta.parsed).to_be_true("the renewal sends a delta");
		expect(delta.lead).to_equal(std::vector<uint8_t>{20, 1});
	});

	it("sends nothing once two seconds pass without a request", _ {
		SysexLoopback& device = asking();
		Frame frame = patterned(4);
		show(frame);
		ask(device, 3);
		const uint32_t asked_at = AudioEngine::audioSampleTimer;

		AudioEngine::audioSampleTimer = asked_at + (2 * kSampleRate) + 1;
		device.history.clear();
		frame[3] ^= 0x7F;
		shown() = frame;
		remote_display::show_frame(shown(), 128, 48);
		device.collect();
		AudioEngine::audioSampleTimer = asked_at;

		expect(device.history.empty()).to_be_true("an expired stream sends nothing");
	});

	it("holds a delta while the device's send buffer is full, and sends it on the retry once the buffer drains", _ {
		SysexLoopback& device = asking();
		remote_display::register_job();
		Frame frame = patterned(5);
		show(frame);
		ask(device, 3);

		// Other traffic fills the computer's port below the room a delta waits for, the port stalled so none of it
		// leaves meanwhile.
		const DelugeMidiPort port = deluge_midi_usb_peripheral_port();
		deluge_host_midi_out_stall(port, true);
		DelugeUmpPacket note{};
		note.words[0] = 0x20903C40;
		while (deluge_midi_write_room(port) >= 512 && deluge_midi_write_ump(port, &note, 1, 0)) {
		}
		device.history.clear();
		frame[(8 * 30) + 5] ^= 0x7F;
		shown() = frame;
		remote_display::show_frame(shown(), 128, 48);
		const bool full = deluge_midi_write_room(port) < 512;
		deluge_host_midi_out_stall(port, false);
		deluge_host_out_flush();
		device.collect(); // the port drains
		expect(full).to_be_true("the port was full when the frame came");
		expect(device.history.empty()).to_be_true("a full buffer holds the delta");

		const deluge::runtime::Micros later = deluge::runtime::nowUs() + 200'000;
		(void)deluge::runtime::appLoop.service(later, 0);
		while (deluge::runtime::appLoop.inPass()) {
			(void)deluge::runtime::appLoop.service(later, 0);
		}
		device.collect();
		const Reply delta = read_reply(device.lastReply, 2, true);
		expect(delta.parsed).to_be_true("the retry sends the held delta");
		expect(delta.lead).to_equal(std::vector<uint8_t>{30, 1});
	});
});
// clang-format on

DELUGE_SPEC(remote_display_spec, remote_display_frames)
