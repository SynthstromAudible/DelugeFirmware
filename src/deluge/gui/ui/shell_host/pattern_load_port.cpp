/// @file
/// @brief The host's `bind::PatternLoad`: the pattern load browser's reads, through `PatternLoader`, into the current
///        clip as the clip view shows it.

#include "base/error.h"
#include "gui/ui/shell_host/shell_host.h"

#include "definitions_cxx.hpp"
#include "gui/ui/load/pattern_loader.h"
#include "gui/ui/shell_host/pattern_load_port.h"
#include "gui/ui/ui.h"
#include "gui/views/instrument_clip_root.h"
#include "storage/byte_channel.h"
#include "storage/load/pattern_loader.h"
#include "storage/make_folder.h"
#include "ui/scenes/bind/ports/pattern_load.h"
#include "util/notify.h"

#include "base/error.h"
#include "ui/scenes/bind/ports/pattern_load.h"
#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

namespace deluge::gui::shell_host {

namespace {

using deluge::ui::scenes::bind::PasteMode;
using deluge::ui::scenes::bind::PatternOutcome;
using deluge::ui::scenes::bind::PatternRow;

/// @brief The pattern folders, each made if missing as a visit begins.
constexpr std::array<const char*, 3> kPatternFolders{"PATTERNS/RHYTHMIC/KIT", "PATTERNS/RHYTHMIC/DRUM",
                                                     "PATTERNS/MELODIC"};

/// @return The loader's paste mode for @p mode.
[[nodiscard]] PatternPasteMode loader_mode(PasteMode mode) {
	switch (mode) {
	case PasteMode::NoOverwrite:
		return PatternPasteMode::NoOverwrite;
	case PasteMode::NoScaling:
		return PatternPasteMode::NoScaling;
	case PasteMode::Plain:
		break;
	}
	return PatternPasteMode::Plain;
}

class HostPatternLoad final : public deluge::ui::scenes::bind::PatternLoad {
public:
	void bind(PatternRow row, PasteMode mode) {
		row_ = row;
		mode_ = mode;
		outcome_.reset();
	}

	[[nodiscard]] PatternRow row() const override { return row_; }
	[[nodiscard]] PasteMode mode() const override { return mode_; }
	void begin() override {
		// Fire-and-forget: a folder the card will not make shows as its listing's failure. Before boot, where the
		// byte channel takes nothing, the folders are made here.
		for (const char* folder : kPatternFolders) {
			if (deluge::storage::bytes::submitMkdirAll(folder)) {
				continue;
			}
			(void)deluge::storage::bytes::runDuringBoot(
			    [](void* path) {
				    deluge::storage::bytes::noteIoTier(deluge::storage::bytes::IoTier::Browser);
				    (void)deluge::storage::makeFolders(static_cast<const char*>(path));
			    },
			    const_cast<char*>(folder));
		}
		outcome_.reset();
		patternLoader.onEnded = &HostPatternLoad::ended;
		patternLoader.begin(loader_mode(mode_), row_ == PatternRow::Drum);
	}
	void preview(std::string_view path) override {
		patternLoader.request({.path = std::string{path}, .preview_only = true});
	}
	void paste(std::string_view path) override {
		patternLoader.request({.path = std::string{path}, .preview_only = false});
	}
	void scrolled() override { patternLoader.scrolled(); }
	void undo_all() override { patternLoader.undoAll(); }
	void cancel_preview() override { patternLoader.dropPreview(); }
	void audition() override { instrumentClipPatternPreview(); }
	[[nodiscard]] bool in_flight() const override { return patternLoader.inFlight(); }
	[[nodiscard]] std::optional<PatternOutcome> take_outcome() override {
		return std::exchange(outcome_, std::nullopt);
	}
	[[nodiscard]] bool ui_mode_set() const override { return currentUIMode != UI_MODE_NONE; }

private:
	/// @brief A read's end: its own error shown, or the clip redrawn with the pattern in it.
	static void ended(Error error, bool previewOnly);

	PatternRow row_ = PatternRow::Melodic;
	PasteMode mode_ = PasteMode::Plain;
	std::optional<PatternOutcome> outcome_;
};

HostPatternLoad& host_pattern_load() {
	static HostPatternLoad load;
	return load;
}

void HostPatternLoad::ended(Error error, bool previewOnly) {
	PatternOutcome outcome{.preview = previewOnly};
	if (error != Error::NONE) {
		deluge::base::notify::notice(error);
		outcome.error = static_cast<int16_t>(error);
	}
	else {
		renderingNeededRegardlessOfUI();
	}
	host_pattern_load().outcome_ = outcome;
}

} // namespace

deluge::ui::scenes::bind::PatternLoad& pattern_load() {
	return host_pattern_load();
}

void bind_pattern_load(PatternRow row, PasteMode mode) {
	host_pattern_load().bind(row, mode);
}

} // namespace deluge::gui::shell_host
