/// @file
/// @brief What a track edit's refusal says: each refusal the track edits port answers, through the scenes' presenter,
///        as the edit that asked words it.

#include "base/error.h"
#include "ui/scenes/bind/ports/session_edits.h"
#include "ui/scenes/services/track_notices.h"

#include "support/popup_capture.h"

#include <string>
#include <utility>
#include <vector>

#include "cppspec.hpp"
#include "support/spec_main.h"

namespace bind = deluge::ui::scenes::bind;
namespace services = deluge::ui::scenes::services;
using bind::EditRefusal;
using services::TrackRefusalFrom;

namespace {

/// @return What @p why says for the edit @p from.
std::vector<std::string> said(EditRefusal why, TrackRefusalFrom from) {
	deluge::ui::scenes::spec::PopupCapture capture;
	services::show_track_refusal(why, from);
	return capture.seen();
}

std::vector<std::string> popup(const char* text) {
	return {std::string{"popup: "} + text};
}

const std::vector<std::string> kNothing{};

} // namespace

// clang-format off
describe track_notices("scenes::services show_track_refusal, the popups a refused track edit raises", $ {
	it("says a type change's refusals, and nothing for a kit to or from a track with notes", _ {
		expect(said(EditRefusal::CantConvertType, TrackRefusalFrom::ChangeType))
		    .to_equal(popup("Can't convert audio/non-audio"));
		expect(said(EditRefusal::RecordingToArrangement, TrackRefusalFrom::ChangeType))
		    .to_equal(popup("Recording to arrangement"));
		expect(said(EditRefusal::NotEmpty, TrackRefusalFrom::ChangeType)).to_equal(kNothing);
		expect(said(EditRefusal::Pending, TrackRefusalFrom::ChangeType)).to_equal(kNothing);
	});

	it("says a conversion to audio's refusals, and nothing for an audio kind a type button never asks for", _ {
		const auto with_clips = popup("Instruments with clips can't be turned into audio tracks");
		expect(said(EditRefusal::InstrumentHasClips, TrackRefusalFrom::BecomeAudio)).to_equal(with_clips);
		expect(said(EditRefusal::NotEmpty, TrackRefusalFrom::BecomeAudio)).to_equal(with_clips);
		expect(said(EditRefusal::RecordingToArrangement, TrackRefusalFrom::BecomeAudio))
		    .to_equal(popup("Recording to arrangement"));
		expect(said(EditRefusal::InsufficientRam, TrackRefusalFrom::BecomeAudio))
		    .to_equal(std::vector<std::string>{
		        "error: " + std::to_string(std::to_underlying(deluge::Error::INSUFFICIENT_RAM))});
		expect(said(EditRefusal::CantConvertType, TrackRefusalFrom::BecomeAudio)).to_equal(kNothing);
		expect(said(EditRefusal::NothingThere, TrackRefusalFrom::BecomeAudio)).to_equal(kNothing);
	});

	it("says a deletion's refusals", _ {
		expect(said(EditRefusal::FinalClip, TrackRefusalFrom::Delete)).to_equal(popup("Can't delete final Clip"));
		expect(said(EditRefusal::InstrumentHasClips, TrackRefusalFrom::Delete))
		    .to_equal(popup("Delete all track's clips first"));
		expect(said(EditRefusal::TrackHasSessionClips, TrackRefusalFrom::Delete))
		    .to_equal(popup("Track still has clips in session"));
		expect(said(EditRefusal::NothingThere, TrackRefusalFrom::Delete)).to_equal(kNothing);
	});
});
// clang-format on

DELUGE_SPEC(track_notices_spec, track_notices)
