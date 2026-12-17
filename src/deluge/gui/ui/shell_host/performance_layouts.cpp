/// @file
/// @brief The performance view's layout file, read and written as `PerformanceView` did: the byte channel when it
///        runs, the boot-time inline path otherwise; the file's tags, its row values offset by 64, its hold status.

#include "ui/scenes/bind/ports/performance_layouts.h"
#include "base/error.h"
#include "gui/ui/shell_host/performance_layouts.h"
#include "gui/ui/shell_host/shell_host.h"
#include "host/chains/params.h"
#include "io/file.hpp"
#include "plugin/types/param.h"
#include "storage/byte_channel.h"
#include "storage/deserializer.h"
#include "storage/existence_policy.h"
#include "storage/storage_manager.h"
#include "util/c_string.h"

#include "definitions_cxx.hpp"

#include "base/error.h"
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <expected>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace deluge::gui::shell_host {
namespace {

using deluge::ui::scenes::bind::LayoutRead;
using deluge::ui::scenes::bind::PerformanceLayout;

constexpr char const* kSettingsFolder = "SETTINGS";
constexpr char const* kPath = "SETTINGS/PerformanceView.XML";
constexpr char const* kLegacyPath = "PerformanceView.XML";
constexpr char const* kTag = "defaults";
constexpr char const* kFxValuesTag = "defaultFXValues";
constexpr char const* kParamTag = "param";
constexpr char const* kNoParam = "none";
constexpr char const* kRowTag = "row";
constexpr char const* kHoldTag = "hold";
constexpr char const* kHoldStatusTag = "status";
constexpr char const* kHoldResetValueTag = "resetValue";
constexpr char const* kOn = "On";
constexpr char const* kOff = "Off";

/// The param a file name names, among the host chain's params.
std::optional<deluge::plugin::ParamId> param_named(std::string_view name) {
	for (const deluge::plugin::ParamInfo& info : deluge::host::chains::kParams) {
		if (info.file_name == name) {
			return info.id;
		}
	}
	return std::nullopt;
}

/// The name the file gives @p id.
std::string_view file_name_of(deluge::plugin::ParamId id) {
	const deluge::plugin::ParamInfo* info = deluge::plugin::find_param(deluge::host::chains::kParams, id);
	return info != nullptr ? info->file_name : std::string_view{kNoParam};
}

/// A knob position as the file stores it (0..128), back to -64..64, held to 64 as legacy holds it.
int32_t knob_from_file(int32_t value) {
	return std::min<int32_t>(value - kKnobPosOffset, kKnobPosOffset);
}

void read_hold(Deserializer& reader, PerformanceLayout::Column& column) {
	char const* tag;
	while (*(tag = reader.readNextTagOrAttributeName())) {
		if (!std::strcmp(tag, kHoldStatusTag)) {
			column.held = !std::strcmp(reader.readTagOrAttributeValue(), kOn);
		}
		else if (!std::strcmp(tag, kRowTag)) {
			const int32_t row = reader.readTagOrAttributeValueInt();
			if (row >= 1 && row <= 8) {
				column.held_row = static_cast<int8_t>(row - 1);
			}
		}
		else if (!std::strcmp(tag, kHoldResetValueTag)) {
			column.previous_knob_pos = knob_from_file(reader.readTagOrAttributeValueInt());
		}
		reader.exitTag();
	}
}

void read_rows(Deserializer& reader, PerformanceLayout::Column& column) {
	char const* tag;
	char row_name[5];
	while (*(tag = reader.readNextTagOrAttributeName())) {
		for (int32_t y = 7; y >= 0; y--) {
			intToString(y + 1, row_name);
			if (!std::strcmp(tag, row_name)) {
				column.row_values[static_cast<size_t>(y)] = knob_from_file(reader.readTagOrAttributeValueInt());
				column.rows_read[static_cast<size_t>(y)] = true;
				break;
			}
		}
		reader.exitTag();
	}
}

void read_column(Deserializer& reader, PerformanceLayout::Column& column) {
	char const* tag;
	while (*(tag = reader.readNextTagOrAttributeName())) {
		if (!std::strcmp(tag, kParamTag)) {
			column.param = param_named(reader.readTagOrAttributeValue());
		}
		else if (!std::strcmp(tag, kRowTag)) {
			read_rows(reader, column);
		}
		else if (!std::strcmp(tag, kHoldTag)) {
			read_hold(reader, column);
		}
		reader.exitTag();
	}
}

void read_layout(Deserializer& reader, PerformanceLayout& out) {
	char const* tag;
	while (*(tag = reader.readNextTagOrAttributeName())) {
		if (!std::strcmp(tag, kFxValuesTag)) {
			char const* column_tag;
			char fx_name[5] = {'F', 'X'};
			while (*(column_tag = reader.readNextTagOrAttributeName())) {
				for (int32_t x = 0; x < 16; x++) {
					intToString(x + 1, &fx_name[2]);
					if (!std::strcmp(column_tag, fx_name)) {
						read_column(reader, out.columns[static_cast<size_t>(x)]);
						break;
					}
				}
				reader.exitTag();
			}
		}
		reader.exitTag();
	}
}

void write_layout(Serializer& writer, const PerformanceLayout& layout) {
	writer.writeOpeningTagBeginning(kTag);
	writer.writeOpeningTagEnd();
	writer.writeOpeningTagBeginning(kFxValuesTag);
	writer.writeOpeningTagEnd();
	char fx_name[10] = {'F', 'X'};
	char row_name[5];
	for (int32_t x = 0; x < 16; x++) {
		const PerformanceLayout::Column& column = layout.columns[static_cast<size_t>(x)];
		intToString(x + 1, &fx_name[2]);
		writer.writeOpeningTagBeginning(fx_name);
		writer.writeOpeningTagEnd();
		writer.writeTag(kParamTag, column.param ? std::string{file_name_of(*column.param)}.c_str() : kNoParam);
		writer.writeOpeningTagBeginning(kRowTag);
		writer.writeOpeningTagEnd();
		for (int32_t y = 7; y >= 0; y--) {
			intToString(y + 1, row_name);
			writer.writeTag(row_name, column.row_values[static_cast<size_t>(y)] + kKnobPosOffset);
		}
		writer.writeClosingTag(kRowTag);
		writer.writeOpeningTagBeginning(kHoldTag);
		writer.writeOpeningTagEnd();
		if (column.held && column.held_row) {
			writer.writeTag(kHoldStatusTag, kOn);
			writer.writeTag(kRowTag, *column.held_row + 1);
			writer.writeTag(kHoldResetValueTag, column.previous_knob_pos.value_or(0) + kKnobPosOffset);
		}
		else {
			writer.writeTag(kHoldStatusTag, kOff);
			writer.writeTag(kRowTag, kNoSelection);
			writer.writeTag(kHoldResetValueTag, kNoSelection);
		}
		writer.writeClosingTag(kHoldTag);
		writer.writeClosingTag(fx_name);
	}
	writer.writeClosingTag(kFxValuesTag);
	writer.writeClosingTag(kTag);
}

} // namespace

std::optional<PerformanceLayout> performance_layout_from_xml(std::span<uint8_t> bytes) {
	FileDeserializer* previous = activeDeserializer;
	if (StorageManager::openDelugeBuffer(bytes, false, kTag) != Error::NONE) {
		activeDeserializer = previous;
		return std::nullopt;
	}
	PerformanceLayout out{};
	read_layout(*activeDeserializer, out);
	activeDeserializer = previous;
	return out;
}

std::string performance_layout_to_xml(const PerformanceLayout& layout) {
	XMLSerializer writer;
	writer.setMemoryBased();
	writer.write(StorageManager::kXmlDocumentHead);
	write_layout(writer, layout);
	return std::string{writer.getBufferPtr(), static_cast<size_t>(writer.bytesWritten())};
}

namespace {

class HostPerformanceLayouts final : public deluge::ui::scenes::bind::PerformanceLayouts {
public:
	void request_read() override {
		if (state_ != LayoutRead::Pending || requested_) {
			return;
		}
		requested_ = true;
		if (deluge::storage::bytes::usingByteChannel()
		    && deluge::storage::bytes::submitRead(kPath, kLegacyPath, &parse, &absent, this, &done)) {
			return;
		}
		(void)deluge::storage::bytes::runDuringBoot(
		    [](void* ctx) { static_cast<HostPerformanceLayouts*>(ctx)->read_inline(); }, this);
	}

	LayoutRead poll(PerformanceLayout& out) override {
		if (state_ == LayoutRead::Ready) {
			out = layout_;
		}
		return state_;
	}

	/// @brief Forget the read: the next `request_read` reads the card again.
	void forget() {
		state_ = LayoutRead::Pending;
		requested_ = false;
	}

	bool write(const PerformanceLayout& layout) override {
		pending_write_ = layout;
		bool written = false;
		if (deluge::storage::bytes::usingByteChannel()) {
			const std::string bytes = performance_layout_to_xml(layout);
			written = deluge::storage::bytes::submitWrite(kPath, bytes.data(), static_cast<uint32_t>(bytes.size()));
		}
		if (!written) {
			written = deluge::storage::bytes::runDuringBoot(
			    [](void* ctx) { static_cast<HostPerformanceLayouts*>(ctx)->write_inline(); }, this);
		}
		// What a later read answers is what was written; a refused write leaves the last read in place.
		if (written) {
			layout_ = layout;
			state_ = LayoutRead::Ready;
		}
		return written;
	}

private:
	static void parse(void* ctx, char* bytes, uint32_t len) {
		auto* self = static_cast<HostPerformanceLayouts*>(ctx);
		const std::optional<PerformanceLayout> read =
		    performance_layout_from_xml(std::span{reinterpret_cast<uint8_t*>(bytes), len});
		if (!read) {
			self->state_ = LayoutRead::Malformed;
			return;
		}
		self->layout_ = *read;
		self->state_ = LayoutRead::Ready;
	}

	static void absent(void* ctx) { static_cast<HostPerformanceLayouts*>(ctx)->state_ = LayoutRead::Absent; }

	static void done(void* ctx, deluge::storage::bytes::SettingsOutcome outcome) {
		auto* self = static_cast<HostPerformanceLayouts*>(ctx);
		if (outcome == deluge::storage::bytes::SettingsOutcome::Unreadable) {
			self->state_ = LayoutRead::Malformed;
		}
		else if (self->state_ == LayoutRead::Pending) {
			self->state_ = LayoutRead::Absent;
		}
	}

	void read_inline() {
		deluge::storage::bytes::noteIoTier(deluge::storage::bytes::IoTier::Settings);
		switch (deluge::storage::bootstrap_action(StorageManager::fileExists(kPath))) {
		case deluge::storage::Bootstrap::Load:
			break;
		case deluge::storage::Bootstrap::WriteDefaults: {
			// A card from before the SETTINGS folder keeps the file at its root: moved there, as legacy moves it.
			auto made = deluge::io::mkdir(kSettingsFolder);
			if (made.has_value() || made.error() == deluge::io::Status::EXISTS) {
				if (deluge::io::rename(kLegacyPath, kPath).has_value()
				    && deluge::storage::bootstrap_action(StorageManager::fileExists(kPath))
				           == deluge::storage::Bootstrap::Load) {
					break;
				}
			}
			state_ = LayoutRead::Absent;
			return;
		}
		case deluge::storage::Bootstrap::UseInMemoryOnly:
			state_ = LayoutRead::Absent;
			return;
		}
		if (StorageManager::openDocumentSynchronously(kPath, kTag) != Error::NONE) {
			state_ = LayoutRead::Malformed;
			return;
		}
		layout_ = PerformanceLayout{};
		read_layout(*activeDeserializer, layout_);
		activeDeserializer->closeWriter();
		StorageManager::releaseDocumentStaging();
		state_ = LayoutRead::Ready;
	}

	void write_inline() {
		deluge::storage::bytes::noteIoTier(deluge::storage::bytes::IoTier::Settings);
		if (StorageManager::createXMLFile(kPath, smSerializer, true) != Error::NONE) {
			return;
		}
		write_layout(GetSerializer(), pending_write_);
		GetSerializer().closeFileAfterWriting();
	}

	LayoutRead state_ = LayoutRead::Pending;
	bool requested_ = false;
	PerformanceLayout layout_{};
	PerformanceLayout pending_write_{};
};

HostPerformanceLayouts& host_performance_layouts() {
	static HostPerformanceLayouts host;
	return host;
}

} // namespace

deluge::ui::scenes::bind::PerformanceLayouts& performance_layouts() {
	return host_performance_layouts();
}

void forgetPerformanceLayoutRead() {
	host_performance_layouts().forget();
}

} // namespace deluge::gui::shell_host
