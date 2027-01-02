// The layer a control edits, in #5425's order (`controlLayer`): a region or a held pad edits the region; an expression
// or arp lane, a note lock, a performance pad and a clip recording automation edit live; a clip's set of a linked
// track edits its baseline, unless it is the stutter rate under a quantized stutter; anything else its clip value.

#include "host/chains/params.h"
#include "model/clip/clip.h"
#include "model/control_layer.h"
#include "model/edits/change_effect.h"
#include "model/edits/write_recorder.h"
#include "model/lane_owner.h"
#include "model/project_bridge/param_stack.h"
#include "model/song/song.h"
#include "playback/playback_handler.h"
#include "project/capture_stores.h"
#include "project/doc_output.h"
#include "project/lane_write_scope.h"
#include "project/param_address.h"

#include "support/held_gestures.h"
#include "support/layered_songs.h"
#include "support/song_fixture.h"

#include <cstdint>

#include "cppspec.hpp"

import deluge.instruments.classic.params;
import deluge.serialization.value;
import deluge.ui.shell.gesture;

using namespace deluge::ui::scenes;
using namespace deluge::ui::scenes::spec::layered;
namespace project = deluge::project;
namespace ip = deluge::instruments::classic::params;
using deluge::model::ControlContext;
using deluge::model::ControlLayer;

namespace {

void link(Song& song, const Output& output) {
	{
		const deluge::project::LaneWriteScope seed{deluge::project::LaneWrite::Fresh}; // the spec's seed
		song.project.output_structure
		    .write(*output.id(), deluge::edits::sink<deluge::project::OutputRecords>(song.project))
		    ->track_link = true;
	}
}

project::ParamAddress lpf_of(const project::OwnerId& owner, const Clip* clip) {
	return {.owner = owner, .space = project::ParamSpace::ENGINE, .id = ip::kLpfFrequency, .clip_id = clip->id()};
}

/// The layer @p address's control edits in @p song, the control knowing @p knows.
ControlLayer layer(Song& song, const project::ParamAddress& address, ControlContext knows = {}) {
	return deluge::model::control_layer(song, address, knows);
}

/// Saves and restores the transport and UI state a case changes.
struct Transport {
	uint8_t state = playbackHandler.playbackState;
	RecordingMode recording = playbackHandler.recording;
	const deluge::ui::shell::Gestures ui_mode = deluge::ui::scenes::spec::staged();
	~Transport() {
		playbackHandler.playbackState = state;
		playbackHandler.recording = recording;
		deluge::ui::scenes::spec::stage(ui_mode);
	}
};

} // namespace

// clang-format off
describe control_layer("the layer a control edits", ${
	it("a linked clip's set is Baseline, an unlinked one's ClipValue", _ {
		Loaded loaded = load({lpf(0x20000000)});
		if (loaded.clips.empty()) {
			return;
		}
		const project::ParamAddress address = lpf_of(loaded.owner, loaded.clips[0]);
		expect(layer(*loaded.song, address)).to_equal(ControlLayer::ClipValue);
		link(*loaded.song, *loaded.synth);
		expect(layer(*loaded.song, address)).to_equal(ControlLayer::Baseline);
		spec::make_current(nullptr);
	});

	it("a region length is Region even linked", _ {
		Loaded loaded = load({lpf(0x20000000)});
		if (loaded.clips.empty()) {
			return;
		}
		link(*loaded.song, *loaded.synth);
		expect(layer(*loaded.song, lpf_of(loaded.owner, loaded.clips[0]), {.region_length = 24}))
		    .to_equal(ControlLayer::Region);
		spec::make_current(nullptr);
	});

	it("a held pad is Region even linked", _ {
		Loaded loaded = load({lpf(0x20000000)});
		if (loaded.clips.empty()) {
			return;
		}
		link(*loaded.song, *loaded.synth);
		expect(layer(*loaded.song, lpf_of(loaded.owner, loaded.clips[0]), {.pad_selected = true}))
		    .to_equal(ControlLayer::Region);
		spec::make_current(nullptr);
	});

	it("an expression or arp lane is Live even linked", _ {
		Loaded loaded = load({lpf(0x20000000)});
		if (loaded.clips.empty()) {
			return;
		}
		link(*loaded.song, *loaded.synth);
		project::ParamAddress expression = lpf_of(loaded.owner, loaded.clips[0]);
		expression.space = project::ParamSpace::EXPRESSION;
		expression.id = deluge::plugin::ParamId{0};
		expect(layer(*loaded.song, expression)).to_equal(ControlLayer::Live);
		project::ParamAddress arp = expression;
		arp.space = project::ParamSpace::ARP;
		expect(layer(*loaded.song, arp)).to_equal(ControlLayer::Live);
		spec::make_current(nullptr);
	});

	it("a note lock or a performance pad is Live even linked", _ {
		Loaded loaded = load({lpf(0x20000000)});
		if (loaded.clips.empty()) {
			return;
		}
		link(*loaded.song, *loaded.synth);
		const project::ParamAddress address = lpf_of(loaded.owner, loaded.clips[0]);
		expect(layer(*loaded.song, address, {.note_lock = true})).to_equal(ControlLayer::Live);
		expect(layer(*loaded.song, address, {.performance = true})).to_equal(ControlLayer::Live);
		spec::make_current(nullptr);
	});

	it("recording into the clip is Live even linked", _ {
		Loaded loaded = load({lpf(0x20000000)});
		if (loaded.clips.empty()) {
			return;
		}
		link(*loaded.song, *loaded.synth);
		Clip& clip = *loaded.clips[0];
		const Transport saved;
		clip.armedForRecording = true;
		clip.activeIfNoSolo = true;
		playbackHandler.playbackState = PLAYBACK_SWITCHED_ON | PLAYBACK_CLOCK_INTERNAL_ACTIVE;
		playbackHandler.recording = RecordingMode::NORMAL;
		expect(layer(*loaded.song, lpf_of(loaded.owner, &clip))).to_equal(ControlLayer::Live);
		playbackHandler.recording = RecordingMode::OFF;
		expect(layer(*loaded.song, lpf_of(loaded.owner, &clip))).to_equal(ControlLayer::Baseline);
		clip.armedForRecording = false;
		spec::make_current(nullptr);
	});

	it("the song's set is ClipValue even with every output linked", _ {
		Loaded loaded = load({lpf(0x20000000)});
		if (loaded.clips.empty()) {
			return;
		}
		for (Output* output = loaded.song->live.media.first_output; output != nullptr; output = output->next) {
			link(*loaded.song, *output);
		}
		const project::ParamAddress volume{.owner = project::OwnerId::song(),
		                                   .space = project::ParamSpace::ENGINE,
		                                   .id = deluge::host::chains::param::kVolume};
		expect(layer(*loaded.song, volume)).to_equal(ControlLayer::ClipValue);
		spec::make_current(nullptr);
	});

	// #5425 asks the song's timeline too (ParamCollection::recordsAutomation): an arrangement recording records a song
	// param's turn into the arranger's automation, not into its clip value.
	it("the song's set is Live while the arrangement records", _ {
		Loaded loaded = load({lpf(0x20000000)});
		if (loaded.clips.empty()) {
			return;
		}
		const project::ParamAddress volume{.owner = project::OwnerId::song(),
		                                   .space = project::ParamSpace::ENGINE,
		                                   .id = deluge::host::chains::param::kVolume};
		const Transport saved;
		const bool armed = loaded.song->armedForRecording;
		loaded.song->armedForRecording = true;
		playbackHandler.playbackState = PLAYBACK_SWITCHED_ON | PLAYBACK_CLOCK_INTERNAL_ACTIVE;
		playbackHandler.recording = RecordingMode::ARRANGEMENT;
		expect(layer(*loaded.song, volume)).to_equal(ControlLayer::Live);
		playbackHandler.recording = RecordingMode::OFF;
		expect(layer(*loaded.song, volume)).to_equal(ControlLayer::ClipValue);
		loaded.song->armedForRecording = armed;
		spec::make_current(nullptr);
	});

	it("an owner's set of no clip is ClipValue even linked", _ {
		Loaded loaded = load({lpf(0x20000000)});
		if (loaded.clips.empty()) {
			return;
		}
		link(*loaded.song, *loaded.synth);
		project::ParamAddress clipless = lpf_of(loaded.owner, loaded.clips[0]);
		clipless.clip_id.reset();
		expect(layer(*loaded.song, clipless)).to_equal(ControlLayer::ClipValue);
		spec::make_current(nullptr);
	});

	it("the stutter rate under a quantized stutter is ClipValue even linked", _ {
		Loaded loaded = load({lpf(0x20000000)});
		if (loaded.clips.empty()) {
			return;
		}
		Song& song = *loaded.song;
		link(song, *loaded.synth);
		const project::ParamAddress rate{.owner = loaded.owner,
		                                 .space = project::ParamSpace::ENGINE,
		                                 .id = ip::kStutterRate,
		                                 .clip_id = loaded.clips[0]->id()};
		const Transport saved;
		const auto owner = deluge::model::owner_of(*loaded.synth);
		using deluge::serialization::Value;
		deluge::edits::changeEffect(song, owner, "stutter/useSongStutter", Value::make_integer(0));
		deluge::edits::changeEffect(song, owner, "stutter/quantized", Value::make_integer(1));
		expect(layer(song, rate)).to_equal(ControlLayer::Baseline);
		deluge::ui::scenes::spec::stage({});
		expect(deluge::bridge::stutterAt(song, rate, true)).to_be_true();
		expect(layer(song, rate)).to_equal(ControlLayer::ClipValue);
		expect(layer(song, lpf_of(loaded.owner, loaded.clips[0]))).to_equal(ControlLayer::Baseline);
		expect(deluge::bridge::stutterAt(song, rate, false)).to_be_true();
		deluge::edits::changeEffect(song, owner, "stutter/quantized", Value::make_integer(0));
		spec::make_current(nullptr);
	});
});

// clang-format on

CPPSPEC_SPEC(control_layer)
