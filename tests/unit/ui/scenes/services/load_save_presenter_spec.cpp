// clang-format off
#include "base/error.h"
#include "base/notify/notice_queue.h"
#include "base/notify/outcome.h"
#include "ui/scenes/services/load_save_presenter.h"

#include <array>
#include <string>
#include <utility>
#include <vector>

#include "cppspec.hpp"
#include "support/spec_main.h"

import deluge.ui.l10n.id;

using namespace deluge::base::notify;
using deluge::Error;
using deluge::ui::scenes::services::LoadSavePresenter;

namespace {
/// Each pushed notice as kind:text:error:string id.
std::vector<std::string> g_seen;
void observe(const Notice& n, NoticeTurn turn) {
	if (turn != NoticeTurn::Pushed) { return; }
	g_seen.push_back(std::to_string(int(n.kind)) + ":" + n.text + ":" + std::to_string(int(n.error_code)) + ":"
	                 + std::to_string(int(n.string_id)));
}
std::string id(deluge::ui::l10n::TextId s) { return std::to_string(int(s)); }
void reset() {
	Notice drop{};
	while (notices().pop(drop)) {}
	g_seen.clear();
	set_notice_observer(&observe);
}
/// What @p o pushes through a fresh presenter.
std::vector<std::string> shown(const Outcome& o) {
	reset();
	LoadSavePresenter p;
	p.on_outcome(o);
	set_notice_observer(nullptr);
	return g_seen;
}
} // namespace

describe load_save_presenter("services::LoadSavePresenter", $ {
	it("ignores outcomes it does not present", _ {
		reset();
		LoadSavePresenter p;
		p.on_outcome({OutcomeKind::OutputTypeBlink, BlinkOutcome{0, kNoId}});
		expect(g_seen.size()).to_equal(size_t{0});
		set_notice_observer(nullptr);
	});

	it("refuses a name already taken with the same-name popup", _ {
		expect(shown({OutcomeKind::SaveNameTaken, std::monostate{}}))
		    .to_equal(std::vector<std::string>{"1::0:" + id(deluge::ui::l10n::TextId::SameName)});
	});

	it("puts Working up for an import and takes it down at its end, its error first", _ {
		expect(shown({OutcomeKind::ImportBegan, DocumentOutcome{Document::Folder, 0}}))
		    .to_equal(std::vector<std::string>{"3:Working:0:0"});
		expect(shown({OutcomeKind::ImportEnded, DocumentOutcome{Document::Samples, 0}}))
		    .to_equal(std::vector<std::string>{"4::0:0"});
		expect(shown({OutcomeKind::ImportEnded, DocumentOutcome{Document::Folder, int16_t(Error::SD_CARD)}}))
		    .to_equal(std::vector<std::string>{"0::" + std::to_string(int(Error::SD_CARD)) + ":0", "4::0:0"});
	});

	it("shows a save's, a randomize's and a document save's failure as its error", _ {
		const std::string sd = "0::" + std::to_string(int(Error::SD_CARD)) + ":0";
		for (Where where : {Where::PresetSave, Where::DocumentSave, Where::Randomize}) {
			expect(shown({OutcomeKind::Failed, FailureOutcome{int16_t(Error::SD_CARD), where, 0}}))
			    .to_equal(std::vector<std::string>{sd});
		}
	});

	it("shows a multisample's error, or with none the instrument it could not make", _ {
		expect(shown({OutcomeKind::Failed, FailureOutcome{int16_t(Error::INSUFFICIENT_RAM), Where::Multisample, 0}}))
		    .to_equal(std::vector<std::string>{"0::" + std::to_string(int(Error::INSUFFICIENT_RAM)) + ":0"});
		expect(shown({OutcomeKind::Failed, FailureOutcome{0, Where::Multisample, 0}}))
		    .to_equal(std::vector<std::string>{
		        "1::0:" + id(deluge::ui::l10n::TextId::ErrorCreatingMultisampledInstrument)});
	});

	it("says each refused DX7 cartridge's error in its own words", _ {
		using deluge::base::notify::DxCartridgeError;
		using deluge::ui::l10n::TextId;
		const std::array<std::pair<DxCartridgeError, TextId>, 7> words{{
		    {DxCartridgeError::FileTooSmall, TextId::DxErrorFileTooSmall},
		    {DxCartridgeError::NoSysexStart, TextId::DxErrorNoSysexStart},
		    {DxCartridgeError::NoSysexEnd, TextId::DxErrorNoSysexEnd},
		    {DxCartridgeError::InvalidLength, TextId::DxErrorInvalidLen},
		    {DxCartridgeError::ChecksumFail, TextId::DxErrorChecksumFail},
		    {DxCartridgeError::SysexId, TextId::DxErrorSysexId},
		    {DxCartridgeError::ReadError, TextId::DxErrorReadError},
		}};
		for (const auto& [error, text] : words) {
			expect(shown({OutcomeKind::Failed,
			              FailureOutcome{0, Where::Cartridge, static_cast<uint16_t>(std::to_underlying(error))}}))
			    .to_equal(std::vector<std::string>{"1::0:" + id(text)});
		}
	});

	it("does nothing for an outcome whose payload is not its kind's", _ {
		expect(shown({OutcomeKind::Failed, std::monostate{}}).size()).to_equal(size_t{0});
		expect(shown({OutcomeKind::SaveEnded, std::monostate{}}).size()).to_equal(size_t{0});
	});
});
// clang-format on

DELUGE_SPEC(load_save_presenter_spec, load_save_presenter)
