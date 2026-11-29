/// @file
/// @brief The host's `PresetLoad`: the preset load browser's loads, through `instrumentLoad` and the browse session.
///        See `ui/scenes/bind/ports/preset_load.h`.

#include "gui/ui/shell_host/shell_host.h"

#include "definitions_cxx.hpp"
#include "gui/ui/keyboard/keyboard_screen.h"
#include "gui/ui/load/instrument_load.h"
#include "gui/ui/load/preset_load_queries.h"
#include "gui/ui/load/preset_load_session.h"
#include "gui/ui/root_ui.h"
#include "gui/ui/ui.h"
#include "gui/views/instrument_clip_view.h"
#include "hid/display/display.h"
#include "hid/led/pad_leds.h"
#include "model/action/action_logger.h"
#include "storage/file_catalogue.h"
#include "storage/file_item.h"
#include "util/functions.h"

#include <string>
#include <utility>

namespace deluge::gui::shell_host {

namespace {

using deluge::storage::FileCatalogue;
using deluge::ui::scenes::bind::LoadEnd;
using deluge::ui::scenes::bind::LoadTarget;
using deluge::ui::scenes::bind::PresetLoadOutcome;
using deluge::ui::scenes::bind::PresetLoadRow;
using deluge::ui::scenes::bind::PresetType;

OutputType output_type_of(PresetType type) {
	switch (type) {
	case PresetType::Kit:
		return OutputType::KIT;
	case PresetType::Midi:
		return OutputType::MIDI_OUT;
	case PresetType::Cv:
		return OutputType::CV;
	case PresetType::Synth:
		break;
	}
	return OutputType::SYNTH;
}

/// @return The catalogue's entry @p at names, or null for none.
const FileItem* item_of(const LoadTarget& at) {
	if (!at.entry || *at.entry >= FileCatalogue::fileItems.size()) {
		return nullptr;
	}
	return &FileCatalogue::fileItems[*at.entry];
}

/// @return The path a load of @p at reads: the selected file, extension and all, while it is the one named, else the
///         entered name with `.XML`.
std::string path_of(const LoadTarget& at) {
	std::string path = at.dir + "/";
	const FileItem* const item = item_of(at);
	if (item != nullptr && !item->isFolder && item->filenameIncludesExtension
	    && item->getFilenameWithoutExtension() == at.name) {
		return path + item->filename;
	}
	return path + at.name + ".XML";
}

class HostPresetLoad final : public deluge::ui::scenes::bind::PresetLoad {
public:
	[[nodiscard]] PresetLoadRow row() const override {
		if (presetLoadSession.synthToKitRow()) {
			return PresetLoadRow::SynthToKitRow;
		}
		switch (presetLoadSession.outputType()) {
		case OutputType::KIT:
			return PresetLoadRow::Kit;
		case OutputType::MIDI_OUT:
			return PresetLoadRow::MidiPreset;
		default:
			break;
		}
		return PresetLoadRow::Synth;
	}

	void begin() override {
		outcome_.reset();
		presetLoadSession.setHooks({.nameListed = &listed, .instrumentGone = &forget, .revertPath = &revertPath});
		if (getRootUI() == &keyboardScreen) {
			PadLEDs::skipGreyoutFade();
		}
		presetLoadSession.begin(); // backs the clip's preset slot up: no navigation stores it
		actionLogger.deleteAllLogs();
	}

	[[nodiscard]] deluge::ui::scenes::bind::PresetOpening opening(PresetType type) const override {
		PresetOpening at = presetLoadSession.opening(output_type_of(type));
		return {.dir = std::move(at.dir), .search_name = std::move(at.search_name), .entered = std::move(at.entered)};
	}

	void arrived(bool has_selection) override {
		presetLoadSession.setCurrentError(has_selection ? Error::NONE : Error::UNSPECIFIED);
		if (deluge::gui::rootShowsAuditionPads()) {
			instrumentClipView.recalculateColours();
			renderingNeededRegardlessOfUI(0, 0xFFFFFFFF);
		}
	}

	[[nodiscard]] bool can_change_type(PresetType type) const override {
		return presetLoadSession.canChangeType(output_type_of(type));
	}
	void set_type(PresetType type) override { presetLoadSession.setOutputType(output_type_of(type)); }
	bool change_to_cv() override { return presetLoadSession.changeToCv(); }

	uint32_t scroll_load(const LoadTarget& target) override {
		return instrumentLoad.request({.target = snapshot(target), .completion = &scrollLoaded}).generation;
	}
	void commit(const LoadTarget& target) override {
		(void)instrumentLoad.request({.target = snapshot(target), .commit = true, .completion = &committed});
	}
	void clone(const LoadTarget& target) override {
		(void)instrumentLoad.request(
		    {.target = snapshot(target), .clone = true, .commit = true, .completion = &cloned});
	}
	bool cancel(uint32_t ticket) override {
		return instrumentLoad.cancel(LoadTicket{.generation = ticket}) == CancelResult::Cancelled;
	}
	void cancel_loads() override { instrumentLoad.cancelBrowserLoads(); }
	void revert(const LoadTarget& at) override {
		revertAt_ = at;
		presetLoadSession.revert();
	}

	[[nodiscard]] bool in_flight() const override { return instrumentLoad.inFlight(); }
	[[nodiscard]] bool commit_in_flight() const override { return instrumentLoad.commitInFlight(); }
	[[nodiscard]] std::optional<PresetLoadOutcome> take_outcome() override {
		return std::exchange(outcome_, std::nullopt);
	}
	[[nodiscard]] std::optional<int16_t> current_error() const override {
		const Error error = presetLoadSession.currentError();
		if (error == Error::NONE) {
			return std::nullopt;
		}
		return static_cast<int16_t>(error);
	}

	[[nodiscard]] bool ui_mode_set() const override { return currentUIMode != UI_MODE_NONE; }
	[[nodiscard]] bool root_shows_audition() const override { return deluge::gui::rootShowsAuditionPads(); }
	void audition(uint8_t y, int32_t velocity) override {
		(void)instrumentClipView.padAction(kDisplayWidth + 1, y, velocity);
	}
	void vertical(int32_t offset) override { (void)instrumentClipView.verticalEncoderAction(offset); }
	[[nodiscard]] std::optional<deluge::ui::scenes::bind::ClipSidebar> clip_sidebar() override {
		// `LoadInstrumentPresetUI::renderSidebar`: over the keyboard, the clip view's sidebar.
		if (getRootUI() != &keyboardScreen) {
			return std::nullopt;
		}
		// The clip view's render takes its own array shapes, and writes the occupancy as it draws.
		RGB image[kDisplayHeight][kDisplayWidth + kSideBarWidth]{};
		uint8_t occupancy[kDisplayHeight][kDisplayWidth + kSideBarWidth]{};
		(void)instrumentClipView.renderSidebar(0xFFFFFFFF, image, occupancy);
		deluge::ui::scenes::bind::ClipSidebar pads{};
		for (size_t y = 0; y < pads.size(); ++y) {
			for (size_t x = 0; x < pads[y].size(); ++x) {
				const RGB& c = image[y][kDisplayWidth + x];
				pads[y][x] = {.r = c.r, .g = c.g, .b = c.b};
			}
		}
		return pads;
	}

private:
	/// @return The snapshot a load of @p target is asked for with, read off the catalogue now.
	static InstrumentLoadTarget snapshot(const LoadTarget& target) {
		const FileItem* const item = item_of(target);
		return {
		    .loadingSynthToKitRow = presetLoadSession.synthToKitRow(),
		    .movementDirection = target.direction,
		    .hasFile = item != nullptr,
		    .isFolder = item != nullptr && item->isFolder,
		    .maybeExistsOnCard = item == nullptr || item->maybeExistsOnCard,
		    .existingInstrument = item != nullptr ? item->instrument : nullptr,
		    .path = item != nullptr ? path_of(target) : std::string{},
		    .name = target.name,
		    .dirPath = target.dir,
		};
	}

	/// @brief Record @p end with @p error, shown already.
	static void ended(LoadEnd end, Error error);
	static void scrollLoaded(Error error);
	static void committed(Error error);
	static void cloned(Error error);

	/// The session's hooks, on the catalogue the browser lists through.
	static bool listed(std::string_view name);
	static void forget(const Instrument* instrument);
	static std::string revertPath(OutputType type, const std::string& dir, const std::string& name);

	std::optional<PresetLoadOutcome> outcome_;
	LoadTarget revertAt_{};
};

HostPresetLoad& host_preset_load() {
	static HostPresetLoad load;
	return load;
}

void HostPresetLoad::ended(LoadEnd end, Error error) {
	host_preset_load().outcome_ = PresetLoadOutcome{
	    .end = end, .error = error == Error::NONE ? std::nullopt : std::optional<int16_t>{static_cast<int16_t>(error)}};
}

void HostPresetLoad::scrollLoaded(Error error) {
	presetLoadSession.setCurrentError(error);
	if (error != Error::NONE) {
		display->displayError(error);
	}
	ended(LoadEnd::Loaded, error);
}

void HostPresetLoad::committed(Error error) {
	presetLoadSession.setCurrentError(error);
	if (error != Error::NONE) {
		display->displayError(error);
	}
	else if (presetLoadSession.outputType() == OutputType::KIT && deluge::gui::rootShowsAuditionPads()) {
		// New note rows have probably been made, whose colours have not been taken yet.
		instrumentClipView.recalculateColours();
	}
	ended(LoadEnd::Committed, error);
}

void HostPresetLoad::cloned(Error error) {
	if (error != Error::NONE) {
		display->displayError(error);
	}
	ended(LoadEnd::Cloned, error);
}

bool HostPresetLoad::listed(std::string_view name) {
	const std::string wanted{name};
	FileCatalogue::repinComparator();
	const int32_t i = FileCatalogue::searchFileItems(wanted.c_str());
	if (i < 0 || i >= static_cast<int32_t>(FileCatalogue::fileItems.size())) {
		return false;
	}
	const FileItem& item = FileCatalogue::fileItems[i];
	const char* const listedName = item.filename.c_str();
	if (memcasecmp(wanted.c_str(), listedName, static_cast<int32_t>(wanted.size())) != 0) {
		return false;
	}
	return listedName[wanted.size()] == 0 || (listedName[wanted.size()] == '.' && item.filenameIncludesExtension);
}

void HostPresetLoad::forget(const Instrument* instrument) {
	for (auto it = FileCatalogue::fileItems.rbegin(); it != FileCatalogue::fileItems.rend(); ++it) {
		if (it->instrument == instrument) {
			it->instrument = nullptr;
			return;
		}
	}
}

std::string HostPresetLoad::revertPath(OutputType /*type*/, const std::string& dir, const std::string& name) {
	LoadTarget at = host_preset_load().revertAt_;
	at.dir = dir;
	at.name = name;
	return path_of(at);
}

} // namespace

deluge::ui::scenes::bind::PresetLoad& preset_load() {
	return host_preset_load();
}

void bind_preset_load_instrument(OutputType type, Instrument* instrument, InstrumentClip* clip) {
	presetLoadSession.bindInstrument(type, instrument, clip);
}

void bind_preset_load_kit_row(Instrument* kit, InstrumentClip* clip, SoundDrum* drum, NoteRow* row, int32_t rowIndex) {
	presetLoadSession.bindSynthToKitRow(kit, clip, drum, row, rowIndex);
}

} // namespace deluge::gui::shell_host
