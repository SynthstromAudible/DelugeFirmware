/*
 * Copyright © 2021-2023 Synthstrom Audible Limited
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

#include "io/midi/device_app.h"
#include "gui/l10n/l10n.h"
#include "gui/l10n/strings.h"
#include "io/midi/midi_device.h"
#include "io/midi/midi_device_manager.h"
#include "io/midi/midi_engine.h"
#include "midi/device.h"
#include "midi/protocol/expression_config.h"
#include "midi/protocol/mpe_zones.h"
#include "storage/storage_manager.h"
#include <cstdint>
#include <cstring>
#include <optional>

using deluge::midi::Device;
using deluge::midi::DeviceKind;
using deluge::midi::Direction;
using deluge::midi::UpstreamPort;

char const* displayName(const Device& device) {
	switch (device.kind()) {
	case DeviceKind::Din:
		return deluge::l10n::get(deluge::l10n::String::STRING_FOR_DIN_PORTS);
	case DeviceKind::UsbUpstream:
		switch (device.upstream_port()) {
		case UpstreamPort::Midi:
			return deluge::l10n::get(deluge::l10n::String::STRING_FOR_UPSTREAM_USB_PORT_1);
		case UpstreamPort::Mpe:
			return deluge::l10n::get(deluge::l10n::String::STRING_FOR_UPSTREAM_USB_PORT_2);
		case UpstreamPort::Sysex:
			return deluge::l10n::get(deluge::l10n::String::STRING_FOR_UPSTREAM_USB_PORT_3_SYSEX);
		}
		return "";
	case DeviceKind::UsbDownstream:
		return device.name().c_str();
	}
	return "";
}

namespace {
/// How a file names the computer's port @p port.
char const* upstreamPortName(UpstreamPort port) {
	switch (port) {
	case UpstreamPort::Midi:
		return "upstreamUSB";
	case UpstreamPort::Mpe:
		return "upstreamUSB2";
	case UpstreamPort::Sysex:
		return "upstreamUSB3";
	}
	return "upstreamUSB";
}
} // namespace

void writeDeviceToFlash(const Device& device, uint8_t* memory) {
	switch (device.kind()) {
	case DeviceKind::Din:
		*(uint16_t*)memory = VENDOR_ID_DIN;
		break;
	case DeviceKind::UsbUpstream:
		switch (device.upstream_port()) {
		case UpstreamPort::Midi:
			*(uint16_t*)memory = VENDOR_ID_UPSTREAM_USB;
			break;
		case UpstreamPort::Mpe:
			*(uint16_t*)memory = VENDOR_ID_UPSTREAM_USB2;
			break;
		case UpstreamPort::Sysex:
			*(uint16_t*)memory = VENDOR_ID_UPSTREAM_USB3;
			break;
		}
		break;
	case DeviceKind::UsbDownstream:
		*(uint16_t*)memory = device.vendor_id();
		*(uint16_t*)(memory + 2) = device.product_id();
		break;
	}
}

void writeReferenceAttributes(const Device& device, Serializer& writer, bool any_port) {
	switch (device.kind()) {
	case DeviceKind::Din:
		// Same line. Usually the user wouldn't have default velocity sensitivity set
		writer.writeAttribute("port", "din", false);
		break;
	case DeviceKind::UsbUpstream:
		// Same line. Usually the user wouldn't have default velocity sensitivity set for their computer.
		writer.writeAttribute("port", upstreamPortName(device.upstream_port()), false);
		break;
	case DeviceKind::UsbDownstream:
		// The device's name, not its port's: a reference names the device, then (hostPort) its port
		writer.writeAttribute("name", device.endpoint().name().c_str());
		writer.writeAttributeHex("vendorId", device.vendor_id(), 4);
		writer.writeAttributeHex("productId", device.product_id(), 4);
		// A port of a several-port device is named, from 1; a reference meaning any port names none
		if (const std::optional<uint8_t> port = MIDIDeviceManager::savedHostPort(device, any_port)) {
			writer.writeAttribute("hostPort", *port);
		}
		break;
	}
}

void writeReferenceToFile(const Device& device, Serializer& writer, char const* tagName, bool any_port) {
	writer.writeOpeningTagBeginning(tagName);
	writeReferenceAttributes(device, writer, any_port);
	writer.closeTag();
}

uint8_t zoneBendRange(const deluge::midi::ExpressionConfig& config, deluge::midi::Zone zone, int32_t whichBendRange) {
	return config.expression(Direction::In).zone_bend_range(zone, bendRangeKindOf(whichBendRange));
}

uint8_t channelBendRange(const deluge::midi::ExpressionConfig& config, int32_t channel) {
	return config.expression(Direction::In).channel_bend_range(static_cast<uint8_t>(channel));
}
