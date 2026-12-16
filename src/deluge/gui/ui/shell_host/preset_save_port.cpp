/// @file
/// @brief The host's `PresetSave`: the preset and kit-row saves, through `documentSaver`. See
///        `ui/scenes/bind/ports/preset_save.h`.

#include "gui/ui/shell_host/preset_save_port.h"

#include "gui/ui/shell_host/card_answers.h"
#include "hid/display/display.h"
#include "model/clip/clip.h"
#include "model/instrument/instrument.h"
#include "model/instrument/midi_instrument.h"
#include "model/song/song.h"
#include "processing/sound/sound_drum.h"
#include "storage/save/document_saver.h"
#include "storage/save/save_job.h"

#include "definitions_cxx.hpp"
#include "ui/scenes/bind/ports/preset_save.h"
#include "ui/scenes/bind/ports/song_save.h"
#include <cstdint>
#include <expected>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

using deluge::storage::save::DocumentSaveEvent;
using deluge::storage::save::documentSaver;

namespace deluge::gui::shell_host {

namespace {

using deluge::ui::scenes::bind::SaveOutcome;
using deluge::ui::scenes::bind::SaveRefusal;
using deluge::ui::scenes::bind::SaveRequest;
using deluge::ui::scenes::bind::SaveResult;

class HostPresetSave final : public deluge::ui::scenes::bind::PresetSave {
public:
	void bind(const deluge::storage::save::DocumentJob& job) {
		job_ = job;
		outcome_.reset();
		switch (job.kind) {
		case deluge::storage::save::DocumentKind::InstrumentPreset:
			name_ = job.instrument != nullptr ? std::string{job.instrument->name} : std::string{};
			dir_ = job.instrument != nullptr ? std::string{job.instrument->dirPath} : std::string{};
			return;
		case deluge::storage::save::DocumentKind::KitRow:
			name_ = job.drum != nullptr ? std::string{job.drum->name()} : std::string{};
			dir_ = job.drum != nullptr ? job.drum->path() : std::string{};
			return;
		case deluge::storage::save::DocumentKind::Pattern:
			// A pattern has no name of its own: the browser offers the folder's next free slot.
			name_.clear();
			dir_.clear();
			return;
		case deluge::storage::save::DocumentKind::MidiDevice:
			bind_definition(job.instrument);
			return;
		}
	}

	[[nodiscard]] std::expected<void, SaveRefusal> save(const SaveRequest& request) override {
		if (deluge::storage::save::anySaveInFlight()) {
			return std::unexpected(SaveRefusal::InFlight);
		}
		if (job_.kind == deluge::storage::save::DocumentKind::InstrumentPreset) {
			// What `SaveInstrumentPresetUI::performSave` saved: the instrument and clip current when SAVE is pressed.
			job_.instrument = getCurrentInstrument();
			job_.clip = getCurrentClip();
		}
		else if (job_.kind == deluge::storage::save::DocumentKind::MidiDevice) {
			// `SaveMidiDeviceDefinitionUI::serializeForSave`: the instrument current when SAVE is pressed.
			job_.instrument = getCurrentInstrument();
		}
		std::string path = request.dir;
		path.append("/").append(request.name).append(extension());
		outcome_.reset();
		const bool started = documentSaver.beginSave(
		    deluge::storage::SaveRequest{
		        .mayOverwrite = request.may_overwrite,
		        .collectingSamples = false,
		        .filePath = std::move(path),
		        .enteredText = request.name,
		        .dirPath = request.dir,
		    },
		    job_, &HostPresetSave::heard);
		if (!started) {
			return std::unexpected(SaveRefusal::InFlight);
		}
		return {};
	}
	[[nodiscard]] std::optional<SaveOutcome> take_outcome() override { return std::exchange(outcome_, std::nullopt); }
	[[nodiscard]] bool in_flight() const override { return documentSaver.inFlight(); }
	[[nodiscard]] std::string_view target_name() const override { return name_; }
	[[nodiscard]] std::string_view target_dir() const override { return dir_; }
	[[nodiscard]] std::string_view extension() const override { return ".XML"; }
	void request_make_folder(std::string_view path) override { shell_host::folder_maker().request(path); }
	[[nodiscard]] std::optional<std::expected<void, int16_t>> take_make_folder() override {
		return shell_host::folder_maker().take();
	}

private:
	/// @brief The linked definition of @p instrument as the name and folder the browser starts on
	///        (`SaveMidiDeviceDefinitionUI::opened`): the folder before the last slash and the name after it, its
	///        `.XML` dropped; a stored name with no folder is the name alone, in the default folder.
	void bind_definition(const Instrument* instrument) {
		name_.clear();
		dir_.clear();
		if (instrument == nullptr || instrument->type != OutputType::MIDI_OUT) {
			return;
		}
		std::string_view file = static_cast<const MIDIInstrument*>(instrument)->deviceDefinitionFileName;
		if (const size_t slash = file.rfind('/'); slash != std::string_view::npos) {
			dir_ = file.substr(0, slash);
			file.remove_prefix(slash + 1);
		}
		if (file.size() > 4 && file.ends_with(".XML")) {
			file.remove_suffix(4);
		}
		name_ = file;
	}

	/// @brief The saver's events, as the save browser reads them.
	static void heard(DocumentSaveEvent event, const deluge::storage::SaveRequest& request);

	deluge::storage::save::DocumentJob job_{};
	std::string name_;
	std::string dir_;
	std::optional<SaveOutcome> outcome_;
};

HostPresetSave& host_preset_save() {
	static HostPresetSave save;
	return save;
}

void HostPresetSave::heard(DocumentSaveEvent event, const deluge::storage::SaveRequest& /*request*/) {
	HostPresetSave& self = host_preset_save();
	switch (event) {
	case DocumentSaveEvent::Saved:
		self.outcome_ = SaveOutcome{.result = SaveResult::Saved};
		return;
	case DocumentSaveEvent::Exists:
		// The browser asks to overwrite.
		self.outcome_ = SaveOutcome{.result = SaveResult::Exists};
		return;
	case DocumentSaveEvent::Refused:
	case DocumentSaveEvent::Failed:
		// The saver showed why: SAME NAME, or the error.
		self.outcome_ = SaveOutcome{.result = SaveResult::Failed};
		return;
	}
}

} // namespace

deluge::ui::scenes::bind::PresetSave& preset_save() {
	return host_preset_save();
}

void bind_preset_save(const deluge::storage::save::DocumentJob& job) {
	host_preset_save().bind(job);
}

} // namespace deluge::gui::shell_host
