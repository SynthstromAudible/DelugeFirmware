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

/// @file
/// @brief `MIDIDevices.XML`'s hosted entries, per port: an entry naming a port (`hostPort`) sets that port; an entry
/// naming none (every file before ports were told apart) sets every port of the device, those made later too; each
/// port of a several-port device is written back as its own entry.

#include "integration/scenarios/drivers/tree_load.h"
#include "io/midi/device_app.h"
#include "io/midi/midi_device_manager.h"
#include "serialization/value.h"
#include "storage/storage_manager.h"
#include "storage/value_serializer.h"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "cppspec.hpp"

#include "support/spec_main.h"

using deluge::midi::Device;
using deluge::midi::Direction;
using deluge::midi::Endpoint;
using deluge::serialization::Value;

namespace {

/// @brief Reads one `<hostedUSBDevice …/>` entry, @p xml, through the device manager's reader.
void read_entry(std::string_view xml) {
	std::optional<deluge::storage::Value> tree = parseDocument(xml, deluge::storage::DocumentFormat::XML);
	if (!tree) {
		return;
	}
	deluge::storage::ValueTreeDeserializer reader(*tree, sourceFormatOf(deluge::storage::DocumentFormat::XML));
	if (openTreeFile(reader, "hostedUSBDevice") == Error::NONE) {
		MIDIDeviceManager::readAHostedDeviceFromFile(reader);
	}
}

/// @brief The endpoint named @p name, made through the device manager as the USB stack or a file makes one.
Endpoint* endpoint_named(const char* name, uint16_t product) {
	std::string text = name;
	return MIDIDeviceManager::getOrCreateHostedEndpoint(&text, 0x1209, product);
}

/// @brief Port @p port of @p endpoint, made if none.
Device* port_of(Endpoint* endpoint, uint8_t port) {
	return endpoint != nullptr ? MIDIDeviceManager::getOrCreateHostedPort(*endpoint, port) : nullptr;
}

/// @brief @p device's entry as `MIDIDevices.XML` writes it, or none.
std::optional<Value> written(const Device& device) {
	ValueSerializer writer(ValueSerializer::Writes::MEMBERS);
	{
		ActiveWriterScope scope(writer);
		writeDeviceToFile(device, writer, "hostedUSBDevice");
	}
	std::optional<Value> members = writer.finish();
	const Value* entry = members ? members->find("hostedUSBDevice") : nullptr;
	return entry != nullptr ? std::optional<Value>{*entry} : std::nullopt;
}

/// @brief The text of @p key in @p entry, or empty.
std::string text(const std::optional<Value>& entry, std::string_view key) {
	const Value* value = entry ? entry->find(key) : nullptr;
	return value != nullptr && value->isScalar() ? value->str() : std::string{};
}

} // namespace

// clang-format off
describe midi_devices_file("MIDIDevices.XML's hosted entries, per port", $ {
	it("sets every port of a device from an entry naming no port, ports made after it too", _ {
		read_entry(R"(<hostedUSBDevice name="MDF-SEED" vendorId="0x1209" productId="0x6601" sendClock="0"/>)");
		Endpoint* endpoint = endpoint_named("MDF-SEED", 0x6601);
		Device* first = port_of(endpoint, 0);
		Device* second = port_of(endpoint, 1); // as a two-cable connect makes it, after the file
		expect(first).not_().to_be_null();
		expect(second).not_().to_be_null();
		if (first != nullptr && second != nullptr) {
			expect(first->settings().send_clock).to_be_false();
			expect(second->settings().send_clock).to_be_false();
		}
	});

	it("sets every port a device already has from an entry naming no port, its zones too", _ {
		Endpoint* endpoint = endpoint_named("MDF-KNOWN", 0x6602);
		Device* first = port_of(endpoint, 0);
		Device* second = port_of(endpoint, 1);
		read_entry(R"(<hostedUSBDevice name="MDF-KNOWN" vendorId="0x1209" productId="0x6602" receiveClock="0">)"
		           R"(<input><mpeLowerZone numMemberChannels="5"/></input></hostedUSBDevice>)");
		expect(first).not_().to_be_null();
		expect(second).not_().to_be_null();
		if (first != nullptr && second != nullptr) {
			expect(first->settings().receive_clock).to_be_false();
			expect(second->settings().receive_clock).to_be_false();
			expect(static_cast<int32_t>(second->group().zones(Direction::In).lower_last_member())).to_equal(5);
		}
	});

	it("writes each port of a several-port device as its own entry, numbered from 1, and none naming no port", _ {
		read_entry(R"(<hostedUSBDevice name="MDF-RESAVE" vendorId="0x1209" productId="0x6603" sendClock="0"/>)");
		Endpoint* endpoint = endpoint_named("MDF-RESAVE", 0x6603);
		Device* first = port_of(endpoint, 0);
		Device* second = port_of(endpoint, 1);
		expect(first).not_().to_be_null();
		expect(second).not_().to_be_null();
		if (first != nullptr && second != nullptr) {
			const std::optional<Value> one = written(*first);
			const std::optional<Value> two = written(*second);
			expect(text(one, "hostPort")).to_equal(std::string{"1"});
			expect(text(two, "hostPort")).to_equal(std::string{"2"});
			expect(text(two, "name")).to_equal(std::string{"MDF-RESAVE"});
			expect(text(two, "sendClock")).to_equal(std::string{"0"});
		}
	});

	it("sets only the port an entry names", _ {
		Endpoint* endpoint = endpoint_named("MDF-PORT2", 0x6604);
		Device* first = port_of(endpoint, 0);
		Device* second = port_of(endpoint, 1);
		read_entry(R"(<hostedUSBDevice name="MDF-PORT2" vendorId="0x1209" productId="0x6604" hostPort="2" )"
		           R"(sendClock="0"/>)");
		expect(first).not_().to_be_null();
		expect(second).not_().to_be_null();
		if (first != nullptr && second != nullptr) {
			expect(first->settings().send_clock).to_be_true();
			expect(second->settings().send_clock).to_be_false();
		}
	});

	it("writes a one-port device's entry as it read it, naming no port", _ {
		read_entry(R"(<hostedUSBDevice name="MDF-ONE" vendorId="0x1209" productId="0x6605" sendClock="0"/>)");
		Device* only = port_of(endpoint_named("MDF-ONE", 0x6605), 0);
		expect(only).not_().to_be_null();
		if (only != nullptr) {
			const std::optional<Value> entry = written(*only);
			expect(text(entry, "name")).to_equal(std::string{"MDF-ONE"});
			expect(text(entry, "sendClock")).to_equal(std::string{"0"});
			expect(entry ? entry->find("hostPort") : nullptr).to_be_null();
		}
	});
});
// clang-format on

DELUGE_SPEC(midi_devices_file_spec, midi_devices_file)
