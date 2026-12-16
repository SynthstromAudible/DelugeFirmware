#include "drivers/usb/usb_audio_dma.h"

#include "cppspec.hpp"
#include <cstdint>
#include <vector>

namespace {
using namespace deluge::usb_audio::dma;

constexpr uint32_t kTableBus = 0x2001'0000;
constexpr uint32_t kFifo = 0xE801'0014;
constexpr uint32_t kConfig = 0x8122'2268;

struct Table {
	std::vector<LinkDescriptor> descriptors;
	PacketChain chain;
	explicit Table(size_t count) : descriptors(count) {
		chain.init(descriptors.data(), kTableBus, count, kFifo, kConfig);
	}
	// The DMAC's part: it's sent the oldest ready descriptor, and writes its header back with LV clear
	bool send() {
		for (size_t i = 0; i < descriptors.size(); i++) {
			size_t at = (sent + i) % descriptors.size();
			if (descriptors[at].header & kHeaderValid) {
				descriptors[at].header &= ~kHeaderValid;
				sent = at + 1;
				return true;
			}
		}
		return false;
	}
	size_t sent = 0;
};

// A full-speed stream to the host: the codec renders at 44.1kHz times (1 + ppm), in blocks of up to 128 frames, a
// render running late by up to lateMs now and then; the host takes a packet every millisecond. Returns the fewest and
// most packets queued once settled, and how often the queue ran dry
struct LoopResult {
	size_t fewest = SIZE_MAX;
	size_t most = 0;
	uint32_t dry = 0;
	double framesPerPacket = 0;
	bool everyFrameSent = true;
};

LoopResult runLoop(double ppm, uint32_t lateMs, uint32_t ms) {
	constexpr size_t kTarget = 6;
	constexpr size_t kRestart = 3;
	Table t(16);
	PacketPacer pacer(kTarget);
	LoopResult result;
	double rendered = 0;  // Frames the codec has asked for, in all
	uint32_t written = 0; // Frames rendered and handed to the sender
	uint32_t sent = 0;    // Frames in packets
	uint32_t taken = 0;   // Packets the host took
	uint64_t framesTaken = 0;
	bool running = false;
	bool launched = false; // After the first start, it starts again at kRestart, as the driver does
	uint32_t x = 12345;
	uint32_t lateUntil = 0;
	std::vector<uint32_t> sizes(16);
	for (uint32_t now = 0; now < ms; now++) {
		// The host takes a packet each millisecond, if the DMA's running and has one
		if (running) {
			t.chain.reclaim();
			size_t index = t.sent;
			if (t.send()) {
				taken++;
				framesTaken += sizes[index % 16];
			}
			else {
				running = false;
				if (now > 1000) {
					result.dry++;
				}
			}
		}
		rendered += 44.1 * (1 + ppm * 1e-6);
		x = x * 1664525u + 1013904223u;
		if (lateMs && now >= lateUntil && (x >> 24) == 0) {
			lateUntil = now + lateMs; // The audio routine's held up
		}
		if (now < lateUntil) {
			continue;
		}
		// The audio routine catches up with the codec, a render window at a time
		while (rendered - written >= 1) {
			uint32_t window = std::min<uint32_t>(128, static_cast<uint32_t>(rendered - written));
			written += window;
			while (written - sent >= PacketPacer::kMaxFrames) {
				t.chain.reclaim();
				size_t queued = t.chain.queued();
				if (now > 1000) {
					result.fewest = std::min(result.fewest, queued);
					result.most = std::max(result.most, queued);
				}
				uint32_t n = pacer.nextSize(queued);
				size_t slot = (t.chain.queued() + t.sent) % 16;
				if (!t.chain.push(sent, n)) {
					result.everyFrameSent = false;
					break;
				}
				sizes[slot] = n;
				sent += n;
			}
			t.chain.reclaim();
			if (!running && t.chain.queued() >= (launched ? kRestart : kTarget)) {
				launched = true;
				running = true;
			}
		}
	}
	result.framesPerPacket = static_cast<double>(framesTaken) / taken;
	return result;
}

} // namespace

// NOLINTBEGIN
describe usb_audio_dma(
    "USB audio's DMA streams", $ {
	    context(
	        "a chain of packets to the host", _ {
		        it(
		            "makes a packet's descriptor whole, its header valid and linked to the next", _ {
			            Table t(4);
			            expect(t.chain.push(0x2000'0000, 352)).to_be_true();
			            LinkDescriptor const& d = t.descriptors[0];
			            expect(d.header).to_equal(kHeaderReady);
			            expect(d.source).to_equal(0x2000'0000u);
			            expect(d.destination).to_equal(kFifo);
			            expect(d.bytes).to_equal(352u);
			            expect(d.config).to_equal(kConfig);
			            expect(d.next).to_equal(kTableBus + 32);
			            expect(t.descriptors[1].header).to_equal(kHeaderNoInterrupt);
		            });

		        it(
		            "links the last descriptor back to the first", _ {
			            Table t(3);
			            for (uint32_t i = 0; i < 3; i++) {
				            t.chain.push(i * 64, 4);
			            }
			            expect(t.descriptors[2].next).to_equal(kTableBus);
		            });

		        it(
		            "refuses a packet once every descriptor's in use, and overwrites nothing", _ {
			            Table t(3);
			            for (uint32_t i = 0; i < 3; i++) {
				            t.chain.push(0x1000 + i, 4);
			            }
			            expect(t.chain.push(0x9999, 4)).to_be_false();
			            expect(t.chain.queued()).to_equal(3u);
			            expect(t.descriptors[0].source).to_equal(0x1000u);
		            });

		        it(
		            "takes back what the DMAC has sent, in order, and no further", _ {
			            Table t(4);
			            for (uint32_t i = 0; i < 3; i++) {
				            t.chain.push(i, 4);
			            }
			            t.send();
			            t.send();
			            expect(t.chain.reclaim()).to_equal(2u);
			            expect(t.chain.queued()).to_equal(1u);
			            expect(t.chain.reclaim()).to_equal(0u);
		            });

		        it(
		            "restarts a stopped DMAC at the first packet not sent", _ {
			            Table t(4);
			            for (uint32_t i = 0; i < 4; i++) {
				            t.chain.push(i, 4);
			            }
			            t.send();
			            t.send();
			            t.send();
			            t.chain.reclaim();
			            expect(t.chain.restartAddress()).to_equal(kTableBus + 3 * 32);
			            // And the freed descriptors take new packets, going round
			            expect(t.chain.push(0xA, 4)).to_be_true();
			            expect(t.descriptors[0].source).to_equal(0xAu);
		            });

		        it(
		            "forgets everything on a reset", _ {
			            Table t(4);
			            t.chain.push(1, 4);
			            t.chain.push(2, 4);
			            t.chain.reset();
			            expect(t.chain.queued()).to_equal(0u);
			            expect(t.descriptors[0].header).to_equal(kHeaderNoInterrupt);
			            expect(t.chain.restartAddress()).to_equal(kTableBus);
		            });
	        });

	    context(
	        "the sizes of packets to the host", _ {
		        it(
		            "averages 44.1 frames, in packets of 44 or 45, with the queue on target", _ {
			            PacketPacer pacer(6);
			            uint32_t frames = 0;
			            bool only44or45 = true;
			            for (int i = 0; i < 1000; i++) {
				            uint32_t n = pacer.nextSize(6);
				            only44or45 = only44or45 && (n == 44 || n == 45);
				            frames += n;
			            }
			            expect(frames).to_equal(44100u);
			            expect(only44or45).to_be_true();
		            });

		        it(
		            "sends bigger packets while the queue's long, and smaller ones while it's short", _ {
			            PacketPacer longer(6);
			            PacketPacer shorter(6);
			            uint32_t longFrames = 0;
			            uint32_t shortFrames = 0;
			            for (int i = 0; i < 1000; i++) {
				            longFrames += longer.nextSize(9);
				            shortFrames += shorter.nextSize(3);
			            }
			            expect(longFrames).to_equal(44130u);
			            expect(shortFrames).to_equal(44070u);
		            });

		        it(
		            "is never steered outside 44 and 45 frames", _ {
			            PacketPacer pacer(20);
			            uint32_t fast = 0;
			            uint32_t slow = 0;
			            for (int i = 0; i < 100; i++) {
				            fast += pacer.nextSize(100);
			            }
			            pacer.reset();
			            for (int i = 0; i < 100; i++) {
				            slow += pacer.nextSize(0); // 20 short of the target
			            }
			            expect(fast).to_equal(100u * 44 + 20);
			            expect(slow).to_equal(100u * 44);
		            });
	        });

	    context(
	        "a stream to the host following the codec's clock", _ {
		        it(
		            "keeps the queue near its target and never runs dry, at any clock mismatch", _ {
			            bool allGood = true;
			            for (double ppm : {-300.0, -100.0, 0.0, 100.0, 300.0}) {
				            LoopResult r = runLoop(ppm, 0, 60'000);
				            allGood = allGood && r.dry == 0 && r.fewest >= 2 && r.most <= 10 && r.everyFrameSent;
				            allGood = allGood && r.framesPerPacket > 44.1 * (1 + ppm * 1e-6) - 0.01
				                      && r.framesPerPacket < 44.1 * (1 + ppm * 1e-6) + 0.01;
			            }
			            expect(allGood).to_be_true();
		            });

		        it(
		            "rides out a render held up by up to 3ms", _ {
			            LoopResult r = runLoop(100, 3, 60'000);
			            expect(r.dry).to_equal(0u);
			            expect(r.everyFrameSent).to_be_true();
		            });

		        it(
		            "runs dry when the audio routine's held up longer than the queue, and carries on", _ {
			            LoopResult r = runLoop(100, 12, 60'000);
			            expect(r.dry).to_be_greater_than(0u);
			            expect(r.everyFrameSent).to_be_true();
		            });
	        });

	    context(
	        "how far the DMA filling a ring has got", _ {
		        it(
		            "counts words across the ring's wraps", _ {
			            RingPosition p;
			            p.init(2048);
			            expect(p.update(100)).to_equal(100u);
			            expect(p.update(2000)).to_equal(2000u);
			            expect(p.update(48)).to_equal(2048u + 48);
			            expect(p.update(48)).to_equal(2048u + 48);
		            });

		        it(
		            "takes the ring's end as its start", _ {
			            RingPosition p;
			            p.init(2048);
			            p.update(1024);
			            expect(p.update(2048)).to_equal(2048u);
			            expect(p.update(10)).to_equal(2058u);
		            });

		        it(
		            "keeps counting through its own count's wrap", _ {
			            RingPosition p;
			            p.init(2048);
			            uint32_t total = 0;
			            for (uint64_t words = 0; words < (1ull << 32) + 4096; words += 1000) {
				            total = p.update(static_cast<uint32_t>(words % 2048));
			            }
			            expect(total).to_equal(static_cast<uint32_t>((((1ull << 32) + 4096 - 1) / 1000) * 1000));
		            });
	        });

	    context(
	        "realigning the stream from the host", _ {
		        it(
		            "sees a position between packets inside a frame only after a packet of part of one", _ {
			            expect(insideFrame(0, 2)).to_be_false();
			            expect(insideFrame(88, 2)).to_be_false();
			            expect(insideFrame(89, 2)).to_be_true();
			            expect(insideFrame(2047, 2)).to_be_true();
		            });

		        it(
		            "starts again from a part's own descriptor at the start of the part", _ {
			            RingRestart r = ringRestartAt(512, 2048, 4);
			            expect(r.entry).to_be_false();
			            expect(r.part).to_equal(1u);
		            });

		        it(
		            "starts again partway into a part from an entry descriptor to its end, linked on to the next", _ {
			            RingRestart r = ringRestartAt(90, 2048, 4);
			            expect(r.entry).to_be_true();
			            expect(r.word).to_equal(90u);
			            expect(r.words).to_equal(512u - 90);
			            expect(r.part).to_equal(1u);
		            });

		        it(
		            "links the last part's entry back round to the first part", _ {
			            RingRestart r = ringRestartAt(2046, 2048, 4);
			            expect(r.entry).to_be_true();
			            expect(r.words).to_equal(2u);
			            expect(r.part).to_equal(0u);
		            });

		        it(
		            "takes the ring's end as its start", _ {
			            RingRestart r = ringRestartAt(2048, 2048, 4);
			            expect(r.entry).to_be_false();
			            expect(r.word).to_equal(0u);
			            expect(r.part).to_equal(0u);
		            });

		        it(
		            "puts the frames back in step: a skipped word after an odd packet leaves every later frame whole",
		            _ {
			            // 44 frames, then a packet a word short of 45, then whole ones. Skipping the stray word at the
			            // boundary puts the next packet back on a frame
			            RingPosition p;
			            p.init(2048);
			            uint32_t at = 88 + 89; // Words, between packets
			            expect(insideFrame(at, 2)).to_be_true();
			            RingRestart r = ringRestartAt(at + 1, 2048, 4);
			            expect(insideFrame(r.word, 2)).to_be_false();
			            expect(insideFrame(r.word + 90, 2)).to_be_false();
		            });
	        });
    });
// NOLINTEND

CPPSPEC_SPEC(usb_audio_dma)
