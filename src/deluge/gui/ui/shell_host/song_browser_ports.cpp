/// @file
/// @brief The host's song-browser ports: the song loader, the song saver and the song preview reader, each over the
///        legacy machine that does the work.

#include "base/error.h"
#include "board_layout.hpp"
#include "gui/ui/shell_host/shell_host.h"

#include "board_config.h" // PLACE_SDRAM_BSS
#include "definitions_cxx.hpp"
#include "gui/l10n/l10n.h"
#include "gui/l10n/strings.h" // IWYU pragma: keep — it names String enumerators; notify.h declares the enum opaquely
#include "gui/ui/load/song_loader.h"
#include "gui/ui/save/save_job.h"
#include "gui/ui/save/song_saver.h"
#include "gui/ui/shell_host/card_answers.h"
#include "gui/ui/shell_host/song_browser_ports.h"
#include "io/stall_bound.h"
#include "libdeluge/channel.h"
#include "libdeluge/file_prefix.h"
#include "model/song/song.h"
#include "storage/document_format.h"
#include "storage/load/song_loader.h"
#include "storage/save/save_job.h"
#include "storage/save/song_saver.h"
#include "storage/save_dispatch.h"
#include "storage/song_preview.h"
#include "storage/storage_manager.h"
#include "ui/gfx/grid/rgb.h"
#include "ui/scenes/bind/ports/song_load.h"
#include "ui/scenes/bind/ports/song_preview.h"
#include "ui/scenes/bind/ports/song_save.h"
#include "util/boot.h"
#include "util/notify.h"

#include "base/error.h"
#include "board_layout.hpp"
#include "ui/gfx/grid/rgb.h"
#include "ui/scenes/bind/ports/song_load.h"
#include "ui/scenes/bind/ports/song_preview.h"
#include "ui/scenes/bind/ports/song_save.h"
#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>

namespace deluge::gui::shell_host {
namespace {

using deluge::ui::scenes::bind::LoadRefusal;
using deluge::ui::scenes::bind::LoadState;
using deluge::ui::scenes::bind::PreviewPads;
using deluge::ui::scenes::bind::SaveOutcome;
using deluge::ui::scenes::bind::SaveRefusal;
using deluge::ui::scenes::bind::SaveRequest;
using deluge::ui::scenes::bind::SaveResult;

// --- the loader ---------------------------------------------------------------------------------

class HostSongLoad final : public deluge::ui::scenes::bind::SongLoad {
public:
	[[nodiscard]] std::expected<void, LoadRefusal> begin(std::string_view path) override {
		// The user's choice takes over from a MIDI next song still listing its folder.
		songLoader.dropNextSongListing();
		if (songLoader.loadInFlight()) {
			return std::unexpected(LoadRefusal::InFlight);
		}
		songLoader.beginLoad(path, recordLastOpened);
		return {};
	}
	void cancel() override { (void)songLoader.cancelLoad(); }
	[[nodiscard]] LoadState state() const override {
		switch (songLoader.state()) {
		case SongLoader::State::Idle:
			return LoadState::Idle;
		case SongLoader::State::Staging:
			return LoadState::Staging;
		case SongLoader::State::Begun:
			return LoadState::Begun;
		}
		return LoadState::Idle;
	}
	[[nodiscard]] std::optional<int16_t> take_stage_failure() override {
		const std::optional<Error> failed = songLoader.takeStageFailure();
		return failed.has_value() ? std::optional<int16_t>{code_of(*failed)} : std::nullopt;
	}
};

// --- the saver ----------------------------------------------------------------------------------

class HostSongSave final : public deluge::ui::scenes::bind::SongSave {
public:
	[[nodiscard]] std::expected<void, SaveRefusal> save(const SaveRequest& request) override {
		if (deluge::gui::save::anySaveInFlight()) {
			return std::unexpected(SaveRefusal::InFlight);
		}
		if (overdubs_pending()) {
			(void)deluge::base::notify::notice_popup(deluge::l10n::String::STRING_FOR_OVERDUBS_PENDING, 0, false);
			return std::unexpected(SaveRefusal::OverdubsPending);
		}
		std::string path = request.dir;
		path.append("/").append(request.name).append(save_extension());
		outcome_.reset();
		songSaver.beginSave(
		    deluge::storage::SaveRequest{
		        .mayOverwrite = request.may_overwrite,
		        .collectingSamples = request.collect_media,
		        .filePath = std::move(path),
		        .enteredText = request.name,
		        .dirPath = request.dir,
		    },
		    &HostSongSave::heard);
		return {};
	}
	[[nodiscard]] std::optional<SaveOutcome> take_outcome() override { return std::exchange(outcome_, std::nullopt); }
	[[nodiscard]] bool in_flight() const override { return songSaver.inFlight(); }
	[[nodiscard]] bool overdubs_pending() const override {
		return currentSong != nullptr && currentSong->hasAnyPendingNextOverdubs();
	}
	[[nodiscard]] std::string_view song_dir() const override { return currentSong->project.metadata.dir_path; }
	[[nodiscard]] std::string_view song_name() const override { return currentSong->project.metadata.name; }
	[[nodiscard]] std::string_view song_extension() const override {
		return currentSong->project.metadata.file_extension;
	}
	[[nodiscard]] std::string_view save_extension() const override {
		return deluge::storage::extensionOf(deluge::storage::kSongSaveFormat);
	}
	void request_make_folder(std::string_view path) override { shell_host::folder_maker().request(path); }
	[[nodiscard]] std::optional<std::expected<void, int16_t>> take_make_folder() override {
		return shell_host::folder_maker().take();
	}

private:
	/// @brief The saver's events, as the save browser reads them.
	static void heard(SongSaveEvent event, const deluge::storage::SaveRequest& /*request*/);
	std::optional<SaveOutcome> outcome_;
};

HostSongSave& host_song_save() {
	static HostSongSave save;
	return save;
}

void HostSongSave::heard(SongSaveEvent event, const deluge::storage::SaveRequest& /*request*/) {
	HostSongSave& self = host_song_save();
	switch (event) {
	case SongSaveEvent::Writing:
		return;
	case SongSaveEvent::Saved:
		self.outcome_ = SaveOutcome{.result = SaveResult::Saved};
		return;
	case SongSaveEvent::Exists:
		// The browser asks to overwrite; the "Saving" animation the save raised goes first.
		deluge::base::notify::notice_clear_working();
		self.outcome_ = SaveOutcome{.result = SaveResult::Exists};
		return;
	case SongSaveEvent::Refused:
	case SongSaveEvent::Failed:
		self.outcome_ = SaveOutcome{.result = SaveResult::Failed, .error = code_of(songSaver.lastError())};
		return;
	}
}

// --- the preview --------------------------------------------------------------------------------

/// @brief Where a collected song prefix lands on its way to the decoder: sized by the channel's capacity, which a
///        collect requires whatever was asked for. In SDRAM: touched once per preview and never by the audio path.
PLACE_SDRAM_BSS std::array<uint8_t, DELUGE_FILE_PREFIX_CAPACITY> g_previewPrefix;
static_assert(deluge::storage::kSongPreviewWindow <= DELUGE_FILE_PREFIX_CAPACITY,
              "the preview cannot request more than its own buffer holds");

class HostSongPreview final : public deluge::ui::scenes::bind::SongPreview {
public:
	void request(std::string_view path) override {
		path_ = path;
		result_.reset();
		wait_.reset();
		if (path_.empty()) {
			pending_ = false;
			return;
		}
		if (!deluge::boot::finished()) {
			// Before boot nothing would answer a channel request: read the file inline.
			RGB image[kDisplayHeight][kDisplayWidth + kSideBarWidth]{};
			Error error = Error::NONE;
			const auto outcome = deluge::storage::decodeSongPreviewFromFile(path_.c_str(), image, &error);
			finish(outcome, error, image);
			pending_ = false;
			return;
		}
		deluge_file_prefix_request(path_.c_str(), deluge::storage::kSongPreviewWindow);
		pending_ = true;
	}

	[[nodiscard]] std::optional<std::expected<PreviewPads, int16_t>> take() override {
		if (pending_) {
			poll();
		}
		return std::exchange(result_, std::nullopt);
	}

	[[nodiscard]] bool pending() const override { return pending_ || result_.has_value(); }

private:
	void poll() {
		uint32_t length = 0;
		const DelugeChannelStatus status = deluge_file_prefix_collect(
		    path_.c_str(), g_previewPrefix.data(), static_cast<uint32_t>(g_previewPrefix.size()), &length);
		if (status == DELUGE_CHANNEL_PENDING || status == DELUGE_CHANNEL_UNKNOWN) {
			if (!wait_.tick()) {
				if (status == DELUGE_CHANNEL_UNKNOWN) {
					deluge_file_prefix_request(path_.c_str(), deluge::storage::kSongPreviewWindow);
				}
				return;
			}
			fail(Error::SD_CARD); // the card did not answer within the bound
			return;
		}
		pending_ = false;
		if (status == DELUGE_CHANNEL_FAILED) {
			fail(Error::FILE_NOT_FOUND); // the file would not open, size or read: what the file backing reports
			return;
		}
		RGB image[kDisplayHeight][kDisplayWidth + kSideBarWidth]{};
		Error error = Error::NONE;
		const auto outcome =
		    deluge::storage::decodeSongPreview(std::span<uint8_t>{g_previewPrefix.data(), length},
		                                       StorageManager::documentIsJson(path_.c_str()), image, &error);
		finish(outcome, error, image);
	}

	void fail(Error error) {
		pending_ = false;
		deluge::base::notify::notice(error);
		result_ = std::unexpected(code_of(error));
	}

	void finish(deluge::storage::SongPreviewOutcome outcome, Error error,
	            const RGB (&image)[kDisplayHeight][kDisplayWidth + kSideBarWidth]) {
		if (outcome == deluge::storage::SongPreviewOutcome::Error) {
			fail(error);
			return;
		}
		PreviewPads pads{};
		for (size_t y = 0; y < pads.size(); ++y) {
			for (size_t x = 0; x < pads[y].size(); ++x) {
				const RGB& c = image[y][x];
				pads[y][x] = {.r = c.r, .g = c.g, .b = c.b};
			}
		}
		result_ = pads;
	}

	std::string path_;
	bool pending_ = false;
	deluge::io::StallBound wait_{kSongPreviewStallUs};
	std::optional<std::expected<PreviewPads, int16_t>> result_;
};

} // namespace

deluge::ui::scenes::bind::SongLoad& song_load() {
	static HostSongLoad load;
	return load;
}

deluge::ui::scenes::bind::SongSave& song_save() {
	return host_song_save();
}

deluge::ui::scenes::bind::SongPreview& song_preview() {
	static HostSongPreview preview;
	return preview;
}

} // namespace deluge::gui::shell_host
