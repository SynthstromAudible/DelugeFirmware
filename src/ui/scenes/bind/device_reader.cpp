#include "ui/scenes/bind/device_reader.h"

#include "plugin/types/setting.h"
#include "project/device_settings.h"
import std.compat;
import deluge.base.contract;
using namespace deluge::site::literals;

namespace deluge::ui::scenes::bind {

std::optional<int32_t> DeviceReader::read(std::string_view path) const {
	return device_->read(path);
}

plugin::SettingReader DeviceReader::reader() const {
	return device_->reader();
}

int32_t read_device_value(const DeviceSettings* port, project::DevicePath path) {
	// A DevicePath names a row the table holds (`project/device_settings.cpp` checks each), so the row is always
	// found.
	const plugin::SettingInfo* row = plugin::find_setting(project::device_table(), path.text());
	deluge::contract::audit(row != nullptr, "a DevicePath names a DEVICE row"_f);
	if (row == nullptr) {
		return 0;
	}
	if (port == nullptr) {
		return row->default_value;
	}
	return port->read(*row);
}

bool read_device_flag(const DeviceSettings* port, project::DevicePath path) {
	return read_device_value(port, path) != 0;
}

} // namespace deluge::ui::scenes::bind
