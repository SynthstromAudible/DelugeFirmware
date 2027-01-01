#include "drivers/usb/usb_drive_protocol.h"

#include "cppspec.hpp"
#include <cstdint>
#include <deque>
#include <vector>

namespace {
using namespace deluge::usb_drive;
using Bytes = std::vector<uint8_t>;

struct FakeCard final : Medium {
	uint32_t sectors = 1000;
	uint32_t badSector = UINT32_MAX;
	uint32_t numSectors() override { return sectors; }
	bool read(uint32_t sector, uint32_t count, uint8_t* destination) override {
		for (uint32_t i = 0; i < count; i++) {
			if (sector + i == badSector) {
				return false;
			}
			std::fill_n(destination + i * kSectorSize, kSectorSize, static_cast<uint8_t>(sector + i));
		}
		return true;
	}
};

struct FakePort final : Port {
	std::deque<Bytes> fromHost;
	std::vector<Bytes> toHost;
	int32_t stalls = 0;
	bool needsReset = false;
	size_t fullPacket = 64;
	size_t packetSize() const override { return fullPacket; }
	std::optional<size_t> receive(uint8_t* packet) override {
		if (fromHost.empty()) {
			return std::nullopt;
		}
		Bytes next = fromHost.front();
		fromHost.pop_front();
		std::copy(next.begin(), next.end(), packet);
		return next.size();
	}
	bool send(uint8_t const* data, size_t length) override {
		toHost.emplace_back(data, data + length);
		return true;
	}
	bool stallIn() override {
		stalls++;
		return true;
	}
	void stallUntilReset() override { needsReset = true; }
};

struct Host {
	FakeCard card;
	FakePort port;
	alignas(4) uint8_t buffer[4 * kSectorSize];
	Drive drive{card, port, buffer, 4};

	static Bytes wrap(Bytes const& command, uint32_t length, bool in) {
		Bytes cbw(31);
		std::copy_n("USBC", 4, cbw.begin());
		cbw[4] = 0x78;
		cbw[7] = 0x12;
		for (int32_t i = 0; i < 4; i++) {
			cbw[8 + i] = length >> (8 * i);
		}
		cbw[12] = in ? 0x80 : 0;
		cbw[14] = command.size();
		std::copy(command.begin(), command.end(), cbw.begin() + 15);
		return cbw;
	}

	// Returns the data that came back, before the status
	Bytes command(Bytes const& command, uint32_t length = 0, bool in = true) {
		port.toHost.clear();
		port.stalls = 0;
		port.fromHost.push_front(wrap(command, length, in));
		drive.doCommand();
		Bytes data;
		for (size_t i = 0; i + 1 < port.toHost.size(); i++) {
			data.insert(data.end(), port.toHost[i].begin(), port.toHost[i].end());
		}
		return data;
	}
	Bytes csw() { return port.toHost.empty() ? Bytes{} : port.toHost.back(); }
	int32_t status() { return csw().size() == 13 ? csw()[12] : -1; }
	uint32_t residue() {
		Bytes c = csw();
		return c.size() == 13 ? c[8] | (c[9] << 8) | (c[10] << 16) | (c[11] << 24) : UINT32_MAX;
	}
	// Key, code
	std::pair<int32_t, int32_t> sense() {
		Bytes data = command({0x03, 0, 0, 0, 18, 0}, 18);
		return data.size() == 18 ? std::pair<int32_t, int32_t>{data[2], data[12]} : std::pair<int32_t, int32_t>{-1, -1};
	}
	static Bytes read10(uint32_t sector, uint16_t count) {
		return {0x28,
		        0,
		        static_cast<uint8_t>(sector >> 24),
		        static_cast<uint8_t>(sector >> 16),
		        static_cast<uint8_t>(sector >> 8),
		        static_cast<uint8_t>(sector),
		        0,
		        static_cast<uint8_t>(count >> 8),
		        static_cast<uint8_t>(count),
		        0};
	}
};
} // namespace

// clang-format off
// NOLINTBEGIN
describe usb_drive_protocol("usb_drive_protocol", ${
	using namespace deluge::usb_drive;

	it("reads sectors across several buffers, in order", _ {
		Host h;
		Bytes data = h.command(Host::read10(20, 10), 10 * 512);
		expect(data.size()).to_equal(size_t{5120});
		bool right = data.size() == 5120;
		for (size_t i = 0; right && i < data.size(); i++) {
			right = data[i] == 20 + i / 512;
		}
		expect(right).to_be_true();
		expect(h.status()).to_equal(0);
		expect(h.residue()).to_equal(0u);
		expect(h.port.stalls).to_equal(0);
	});

	it("echoes the host's tag in the status", _ {
		Host h;
		h.command({0x00, 0, 0, 0, 0, 0});
		Bytes csw = h.csw();
		expect(csw == Bytes({'U', 'S', 'B', 'S', 0x78, 0, 0, 0x12, 0, 0, 0, 0, 0})).to_be_true();
	});

	it("reports the last sector, and the sector size", _ {
		Host h;
		Bytes data = h.command({0x25, 0, 0, 0, 0, 0, 0, 0, 0, 0}, 8);
		expect(data == Bytes({0, 0, 0x03, 0xE7, 0, 0, 2, 0})).to_be_true();
	});

	it("reads the last sector but nothing past it", _ {
		Host h;
		expect(h.command(Host::read10(999, 1), 512).size()).to_equal(size_t{512});
		expect(h.status()).to_equal(0);
		expect(h.command(Host::read10(999, 2), 1024).size()).to_equal(size_t{0});
		expect(h.status()).to_equal(1);
		expect(h.residue()).to_equal(1024u);
		expect(h.port.stalls).to_equal(1);
		expect(h.sense() == std::pair<int32_t, int32_t>{5, 0x21}).to_be_true();
		h.command(Host::read10(0xFFFFFFFF, 2), 1024);
		expect(h.status()).to_equal(1);
	});

	it("says how much it managed when the card fails part way", _ {
		Host h;
		h.card.badSector = 5;
		Bytes data = h.command(Host::read10(0, 8), 4096);
		expect(data.size()).to_equal(size_t{2048});
		expect(h.status()).to_equal(1);
		expect(h.residue()).to_equal(2048u);
		expect(h.port.stalls).to_equal(1);
		expect(h.sense() == std::pair<int32_t, int32_t>{3, 0x11}).to_be_true();
		expect(h.sense() == std::pair<int32_t, int32_t>{0, 0}).to_be_true();
	});

	it("says it's write-protected", _ {
		Host h;
		Bytes six = h.command({0x1A, 0, 0x3F, 0, 192, 0}, 192);
		expect(six == Bytes({3, 0, 0x80, 0})).to_be_true();
		expect(h.residue()).to_equal(188u);
		Bytes ten = h.command({0x5A, 0, 0x3F, 0, 0, 0, 0, 0, 192, 0}, 192);
		expect(ten.size() == 8 && ten[3] == 0x80).to_be_true();
	});

	it("takes the data of a write, then refuses it", _ {
		Host h;
		for (int32_t i = 0; i < 8; i++) {
			h.port.fromHost.emplace_back(64);
		}
		h.command({0x2A, 0, 0, 0, 0, 0, 0, 0, 1, 0}, 512, false);
		expect(h.port.fromHost.size()).to_equal(size_t{0});
		expect(h.status()).to_equal(1);
		expect(h.residue()).to_equal(512u);
		expect(h.port.stalls).to_equal(0);
		expect(h.sense() == std::pair<int32_t, int32_t>{7, 0x27}).to_be_true();
	});

	it("takes the data of a write at high speed, up to a short packet", _ {
		Host h;
		h.port.fullPacket = 512;
		h.port.fromHost.emplace_back(512);
		h.port.fromHost.emplace_back(100);
		h.port.fromHost.emplace_back(31);
		h.command({0x2A, 0, 0, 0, 0, 0, 0, 0, 4, 0}, 2048, false);
		expect(h.port.fromHost.size()).to_equal(size_t{1});
		expect(h.status()).to_equal(1);
		expect(h.residue()).to_equal(2048u);
	});

	it("needs a reset after something that isn't a command", _ {
		Host h;
		h.port.fromHost.emplace_back(31);
		h.drive.doCommand();
		expect(h.port.needsReset).to_be_true();
		expect(h.port.toHost.size()).to_equal(size_t{0});
	});

	it("ends once ejected, but not when merely stopped", _ {
		Host h;
		h.command({0x1B, 0, 0, 0, 0, 0});
		expect(h.drive.ejected()).to_be_false();
		h.command({0x1B, 0, 0, 0, 2, 0});
		expect(h.status()).to_equal(0);
		expect(h.drive.ejected()).to_be_true();
	});

	it("reports a missing card", _ {
		Host h;
		h.card.sectors = 0;
		h.command({0x00, 0, 0, 0, 0, 0});
		expect(h.status()).to_equal(1);
		expect(h.sense() == std::pair<int32_t, int32_t>{2, 0x3A}).to_be_true();
	});

	it("introduces itself, cut to the length asked for", _ {
		Host h;
		Bytes data = h.command({0x12, 0, 0, 0, 36, 0}, 36);
		expect(data.size() == 36 && data[1] == 0x80 && data[8] == 'S' && data[16] == 'D').to_be_true();
		expect(h.command({0x12, 0, 0, 0, 5, 0}, 5).size()).to_equal(size_t{5});
	});
});
// NOLINTEND
// clang-format on

CPPSPEC_SPEC(usb_drive_protocol)
