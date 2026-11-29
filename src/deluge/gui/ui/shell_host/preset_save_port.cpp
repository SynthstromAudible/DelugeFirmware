/// @file
/// @brief The host's `PresetSave`: the preset and kit-row saves, through `documentSaver`. See
///        `ui/scenes/bind/ports/preset_save.h`.

#include "gui/ui/shell_host/shell_host.h"

#include "gui/ui/save/document_saver.h"
#include "gui/ui/save/save_job.h"
#include "gui/ui/shell_host/card_answers.h"
#include "hid/display/display.h"
#include "model/clip/clip.h"
#include "model/instrument/instrument.h"
#include "model/song/song.h"
#include "processing/sound/sound_drum.h"

#include <string>
#include <utility>

namespace deluge::gui::shell_host {

namespace {

using deluge::ui::scenes::bind::SaveOutcome;
using deluge::ui::scenes::bind::SaveRefusal;
using deluge::ui::scenes::bind::SaveRequest;
using deluge::ui::scenes::bind::SaveResult;

class HostPresetSave final : public deluge::ui::scenes::bind::PresetSave {
public:
	void bind(const deluge::gui::save::DocumentJob& job) {
		job_ = job;
		outcome_.reset();
		switch (job.kind) {
		case deluge::gui::save::DocumentKind::InstrumentPreset:
			name_ = job.instrument != nullptr ? std::string{job.instrument->name} : std::string{};
			dir_ = job.instrument != nullptr ? std::string{job.instrument->dirPath} : std::string{};
			return;
		case deluge::gui::save::DocumentKind::KitRow:
			name_ = job.drum != nullptr ? std::string{job.drum->name()} : std::string{};
			dir_ = job.drum != nullptr ? job.drum->path : std::string{};
			return;
		case deluge::gui::save::DocumentKind::Legacy:
			name_.clear();
			dir_.clear();
			return;
		}
	}

	[[nodiscard]] std::expected<void, SaveRefusal> save(const SaveRequest& request) override {
		if (deluge::gui::save::anySaveInFlight()) {
			return std::unexpected(SaveRefusal::InFlight);
		}
		if (job_.kind == deluge::gui::save::DocumentKind::InstrumentPreset) {
			// What `SaveInstrumentPresetUI::performSave` saved: the instrument and clip current when SAVE is pressed.
			job_.instrument = getCurrentInstrument();
			job_.clip = getCurrentClip();
		}
		std::string path = request.dir;
		path.append("/").append(request.name).append(extension());
		outcome_.reset();
		const bool started = documentSaver.beginSave(
		    deluge::storage::SaveRequest{
		        .consumer = deluge::storage::SaveConsumer::EnterKey,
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
	[[nodiscard]] std::expected<void, int16_t> make_folder(std::string_view path) override {
		return shell_host::make_folder(path);
	}

private:
	/// @brief The saver's events, as the save browser reads them.
	static void heard(DocumentSaveEvent event, const deluge::storage::SaveRequest& request);

	deluge::gui::save::DocumentJob job_{};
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

void bind_preset_save(const deluge::gui::save::DocumentJob& job) {
	host_preset_save().bind(job);
}

} // namespace deluge::gui::shell_host
