/// @file
/// @brief The host's `PresetLoad`: the preset load browser's loads, through `instrumentLoad` and the browse session.
///        See `ui/scenes/bind/ports/preset_load.h`.

#include "ports/preset_load.h"
#include "base/error.h"
#include "base/notify/dirty_set.h"
#include "board_layout.hpp"
#include "ports/engine_host.h"
#include "ports/lister.h"
#include "ports/view.h"
#include "storage/browse/walks/listing_ids.h"
#include "ui/scenes/keyboard/keyboard_scene.h"

#include "definitions_cxx.hpp"
#include "gui/ui/legacy_ui_modes.h"
#include "gui/ui/root_ui.h"
#include "gui/ui/ui.h"
#include "gui/views/instrument_clip_root.h"
#include "gui/views/keyboard_root.h"
#include "hid/led/pad_leds.h"
#include "ui/scenes/bind/ports/lister.h"
#include "ui/scenes/bind/ports/preset_load.h"
#include "util/functions.h"
#include "util/notify.h"

#include "processing/stem_export/stem_export.h"
#include "storage/load/cancel_result.h"
#include "storage/load/instrument_load.h"
#include "storage/load/preset_load_queries.h"
#include "storage/load/preset_load_session.h"
import std.compat;

import deluge.ui.gfx.color;

using deluge::storage::load::LoadTicket;
using deluge::ui::gfx::Color;

using deluge::storage::load::instrumentLoad;
using deluge::storage::load::InstrumentLoadTarget;
using deluge::storage::load::presetLoadSession;
using deluge::storage::load::PresetOpening;

namespace deluge::ports {

namespace {

using deluge::ui::scenes::bind::FolderListing;
using deluge::ui::scenes::bind::LoadEnd;
using deluge::ui::scenes::bind::LoadEntry;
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

/// @return The file name @p entry has without its extension: the name a load of it is asked for by.
std::string_view without_extension(std::string_view name) {
	const std::size_t dot = name.rfind('.');
	return dot == std::string_view::npos ? name : name.substr(0, dot);
}

/// @return The path a load of @p at reads: the selected file, extension and all, while it is the one named, else the
///         entered name with `.XML`.
std::string path_of(const LoadTarget& at) {
	std::string path = at.dir + "/";
	if (at.entry.has_value() && !at.entry->folder && without_extension(at.entry->name) == at.name) {
		return path + at.entry->name;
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
		if (deluge::ports::view::root_is(deluge::ui::scenes::keyboard::kKeyboardSceneKind)) {
			PadLEDs::skipGreyoutFade();
		}
		presetLoadSession.begin(
		    deluge::gui::ui::root_is_session_view()); // backs the clip's preset slot up: no navigation stores it
	}

	[[nodiscard]] deluge::ui::scenes::bind::PresetOpening opening(PresetType type) const override {
		PresetOpening at = presetLoadSession.opening(output_type_of(type));
		return {.dir = std::move(at.dir), .search_name = std::move(at.search_name), .entered = std::move(at.entered)};
	}

	void show_listing(FolderListing* listing) override { listing_ = listing; }
	void arrived(bool has_selection) override {
		presetLoadSession.setCurrentError(has_selection ? Error::NONE : Error::UNSPECIFIED);
		if (deluge::ports::root_shows_audition_pads()) {
			deluge::base::notify::raise(deluge::base::notify::Dirty::RowColours);
			renderingNeededRegardlessOfUI(0, 0xFFFFFFFF);
		}
	}

	[[nodiscard]] bool can_change_type(PresetType type) const override {
		return presetLoadSession.canChangeType(output_type_of(type));
	}
	void set_type(PresetType type) override { presetLoadSession.setOutputType(output_type_of(type)); }
	bool change_to_cv() override { return presetLoadSession.changeToCv(deluge::ports::root_shows_audition_pads()); }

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
		return instrumentLoad.cancel(LoadTicket{.generation = ticket}) == deluge::storage::CancelResult::Cancelled;
	}
	void cancel_loads() override { instrumentLoad.cancelBrowserLoads(); }
	void revert(const LoadTarget& at) override {
		revertAt_ = at;
		presetLoadSession.revert();
	}
	void end() override { presetLoadSession.commit(); }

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

	[[nodiscard]] bool ui_mode_set() const override {
		return !deluge::ports::view::none_held() || deluge::gui::ui::engine_mode_active();
	}
	[[nodiscard]] bool root_shows_audition() const override { return deluge::ports::root_shows_audition_pads(); }
	void audition(uint8_t y, int32_t velocity) override { instrumentClipAuditionPad(y, velocity); }
	void vertical(int32_t offset) override { instrumentClipVertical(offset); }
	[[nodiscard]] std::optional<deluge::ui::scenes::bind::ClipSidebar> clip_sidebar() override {
		// `LoadInstrumentPresetUI::renderSidebar`: over the keyboard, the clip view's sidebar.
		if (!deluge::ports::view::root_is(deluge::ui::scenes::keyboard::kKeyboardSceneKind)) {
			return std::nullopt;
		}
		// The clip view's render takes its own array shapes, and writes the occupancy as it draws.
		Color image[kDisplayHeight][kDisplayWidth + kSideBarWidth]{};
		uint8_t occupancy[kDisplayHeight][kDisplayWidth + kSideBarWidth]{};
		(void)instrumentClipRenderSidebar(0xFFFFFFFF, image, occupancy);
		deluge::ui::scenes::bind::ClipSidebar pads{};
		for (size_t y = 0; y < pads.size(); ++y) {
			for (size_t x = 0; x < pads[y].size(); ++x) {
				const Color& c = image[y][kDisplayWidth + x];
				pads[y][x] = {.r = c.r, .g = c.g, .b = c.b};
			}
		}
		return pads;
	}

private:
	/// @return The snapshot a load of @p target is asked for with, read off the catalogue now.
	static InstrumentLoadTarget snapshot(const LoadTarget& target) {
		const std::optional<LoadEntry>& item = target.entry;
		return {
		    .loadingSynthToKitRow = presetLoadSession.synthToKitRow(),
		    .movementDirection = target.direction,
		    .hasFile = item.has_value(),
		    .isFolder = item.has_value() && item->folder,
		    .maybeExistsOnCard = !item.has_value() || item->maybe_on_card,
		    .existingInstrument = item.has_value() ? storage::browse::instrument_of(item->instrument) : nullptr,
		    .path = item.has_value() ? path_of(target) : std::string{},
		    .name = target.name,
		    .dirPath = target.dir,
		};
	}

	/// @brief Record @p end with @p error, shown already.
	static void ended(LoadEnd end, Error error);
	static void scrollLoaded(Error error);
	static void committed(Error error);
	static void cloned(Error error);

	/// The session's hooks, on the listing the browser shows.
	static bool listed(std::string_view name);
	static void forget(const Instrument* instrument);
	static std::string revertPath(OutputType type, const std::string& dir, const std::string& name);

	std::optional<PresetLoadOutcome> outcome_;
	LoadTarget revertAt_{};
	/// The browser's listing, while it is up.
	FolderListing* listing_ = nullptr;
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
		deluge::base::notify::notice(error);
	}
	ended(LoadEnd::Loaded, error);
}

void HostPresetLoad::committed(Error error) {
	presetLoadSession.setCurrentError(error);
	if (error != Error::NONE) {
		deluge::base::notify::notice(error);
	}
	else if (presetLoadSession.outputType() == OutputType::KIT && deluge::ports::root_shows_audition_pads()) {
		// New note rows have probably been made, whose colours have not been taken yet.
		deluge::base::notify::raise(deluge::base::notify::Dirty::RowColours);
	}
	ended(LoadEnd::Committed, error);
}

void HostPresetLoad::cloned(Error error) {
	if (error != Error::NONE) {
		deluge::base::notify::notice(error);
	}
	ended(LoadEnd::Cloned, error);
}

bool HostPresetLoad::listed(std::string_view name) {
	const FolderListing* const listing = host_preset_load().listing_;
	if (listing == nullptr) {
		return false;
	}
	const deluge::ui::scenes::bind::SearchHit hit = listing->search(name);
	const std::optional<deluge::ui::scenes::bind::ListingEntry> entry = listing->at(hit.index);
	if (!entry.has_value() || entry->name.size() < name.size()
	    || memcasecmp(name.data(), entry->name.data(), static_cast<int32_t>(name.size())) != 0) {
		return false;
	}
	// The name itself, or the name and one extension.
	return entry->name.size() == name.size() || entry->name[name.size()] == '.';
}

void HostPresetLoad::forget(const Instrument* instrument) {
	if (FolderListing* const listing = host_preset_load().listing_; listing != nullptr) {
		listing->forget_instrument(reinterpret_cast<uintptr_t>(instrument));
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

void bind_preset_load_kit_row(Instrument* kit, InstrumentClip* clip, SoundDrum* drum, const NoteRow& row) {
	presetLoadSession.bindSynthToKitRow(kit, clip, drum, row);
}

} // namespace deluge::ports
