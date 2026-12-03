#pragma once
/// @file
/// @brief The automation view's differential rig: a song for each of the view's contexts, the live side that drives
///        the legacy automation view through its hooks, and the digests every side is compared on.
///
/// The rig stands on the note-editing rig (`note_edit_rig.h`): its songs (an instrument clip with notes on three rows,
/// an audio clip after it in the session), its live side (legacy's hooks, held buttons, due timers, the root's render
/// hooks) and its undo and UI readers. This header adds the contexts the automation view has beyond that rig's
/// (a CV clip, the audio clip, the arrangement), entered as the device enters them, and the automation digests.
///
/// The digests read the song, the undo log and the view's public state, never a frame. `lane_digest` holds every
/// automated lane (its owner, collection and key, and each node's position, value and interpolation), the selected
/// param of every clip and of the song, the editor's param type, the undo depth and the last step's type.
/// `ui_digest` holds the mode, the context, the press count and held auditions in the note-edit session, the UI
/// mode's bits, the root and current UI, the interpolation and pad-selection toggles, and the lit LEDs.

#include "support/differential/differential.h"
#include "support/note_edit_rig.h"
#include "support/session_rig.h"

#include "gui/ui/shell_guest_note_session.h"
#include "gui/ui/ui.h"
#include "gui/views/automation_view.h"
#include "model/action/action.h"
#include "model/action/action_logger.h"
#include "model/clip/clip.h"
#include "model/clip/instrument_clip.h"
#include "model/instrument/kit.h"
#include "model/note/note_row.h"
#include "model/song/song.h"
#include "modulation/params/param_collection.h"
#include "modulation/params/param_collection_summary.h"
#include "modulation/params/param_manager.h"
#include "project/param_automation.h"

#include <cstdint>
#include <format>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

namespace deluge::ui::test::automation {

namespace diff = deluge::ui::test::differential;
namespace ne = deluge::ui::test::note_edit;
using deluge::ui::shell::ButtonId;
using deluge::ui::widgets::core::EncoderRole;

/// @brief The context a case plays in. The clip contexts are the instrument clip's kinds (`KIT` with a drum
///        selected, `KIT_AFFECT_ENTIRE` with the clip's affect-entire on), `AUDIO` the session's audio clip, and
///        `ARRANGEMENT` the song's params, entered from the arranger with the instrument clip arranged at its start.
enum class SongKind : uint8_t { SYNTH, KIT, KIT_AFFECT_ENTIRE, MIDI, CV, AUDIO, ARRANGEMENT };

/// @brief The note-editing rig's song a context plays on: its own kind for the instrument clip contexts, the synth
///        song (whose session holds the audio clip) for the audio clip and the arrangement.
[[nodiscard]] constexpr ne::SongKind song_of(SongKind kind) {
	switch (kind) {
	case SongKind::KIT:
		return ne::SongKind::KIT;
	case SongKind::KIT_AFFECT_ENTIRE:
		return ne::SongKind::KIT_AFFECT_ENTIRE;
	case SongKind::MIDI:
		return ne::SongKind::MIDI;
	case SongKind::CV:
		return ne::SongKind::CV;
	case SongKind::SYNTH:
	case SongKind::AUDIO:
	case SongKind::ARRANGEMENT:
		return ne::SongKind::SYNTH;
	}
	return ne::SongKind::SYNTH;
}

/// @brief The session's audio clip the current clip, opening in the automation view, the knobs on it: what a CLIP
///        press over the audio clip in the session leaves before the view opens.
inline void make_audio_clip_current() {
	for (Clip* clip : currentSong->live.clips.session_clips) {
		if (clip->type == ClipType::AUDIO) {
			clip->onAutomationClipView = true;
			currentSong->setCurrentClip(clip);
			view.setActiveModControllableTimelineCounter(clip, false);
			return;
		}
	}
}

/// @brief A song of the case's context, current, the transport stopped and the undo log empty: the note-editing
///        rig's song, set up for the context. `reseed` puts a fresh one in place, so every case starts from the same
///        model.
struct Rig {
	ne::Rig base;
	SongKind kind;
	/// Whether the case's run plays from its start.
	bool playing = false;

	explicit Rig(SongKind k) : base(song_of(k)), kind(k) { reseed(k); }

	/// @brief A fresh song of @p k in place of the last, set up as the context opens on it, in the order the live
	///        side's entry sets it up: the song, the clip opening in the view, the arrangement, the audio clip made
	///        current.
	void reseed(SongKind k) {
		kind = k;
		configure();
		base.reseed();
		base.f.clip->onAutomationClipView = true;
		if (base.start == ne::Start::ARRANGER) {
			base.arrange_clip(*base.f.clip);
		}
		if (base.prepare != nullptr) {
			base.prepare();
		}
	}

	/// @brief Start the song on the internal clock, as PLAY does, with no count-in.
	static void play() { ne::Rig::play(); }

	/// @brief The note-editing rig's settings for the context: its song, where the case starts (the automation view,
	///        or the arranger the arrangement's CLIP leaves from), and the audio clip made current.
	void configure() {
		base.kind = song_of(kind);
		base.start = kind == SongKind::ARRANGEMENT ? ne::Start::ARRANGER : ne::Start::AUTOMATION;
		base.opens_in = ne::ClipOpensIn::AUTOMATION;
		base.prepare = kind == SongKind::AUDIO ? make_audio_clip_current : nullptr;
		base.playing = playing;
		base.record_store = false;
	}
};

namespace detail {

/// @brief Every automated lane of @p params, each `[owner p<collection> k<key> n=<nodes>: pos/value~ ...]`, a node
///        ramped to from the one before marked `~`.
inline void append_lanes(std::string& out, std::string_view owner, ParamManager& params) {
	for (int32_t i = 0; i < PARAM_COLLECTIONS_STORAGE_NUM; ++i) {
		ParamCollection* const collection = params.summaries[i].paramCollection;
		if (collection == nullptr) {
			continue;
		}
		collection->forEachLane([&](int32_t key, const deluge::project::DocAutoParam& lane) {
			if (lane.nodes.empty()) {
				return;
			}
			out += std::format(" [{} p{} k{} n={}:", owner, i, key, lane.nodes.size());
			for (const deluge::project::ParamNode& node : lane.nodes) {
				out += std::format(" {}/{}{}", node.pos, node.value, node.interpolated ? "~" : "");
			}
			out += ']';
		});
	}
}

/// @brief A selected param as `<plugin>:<space>:<id>@x,y` (its shortcut pad), or `-` for none.
inline std::string selection_text(const std::optional<deluge::project::PluginParam>& param, int32_t x, int32_t y) {
	if (!param) {
		return "-";
	}
	return std::format("{}:{}:{}@{},{}", std::to_underlying(param->plugin), std::to_underlying(param->target.space),
	                   param->target.id.value, x, y);
}

/// @brief How many steps the redo log holds.
[[nodiscard]] inline int32_t redo_steps() {
	int32_t n = 0;
	for (const Action* a = actionLogger.firstAction[AFTER]; a != nullptr; a = a->nextAction) {
		n++;
	}
	return n;
}

} // namespace detail

/// @brief The lanes as the automation view edits them: every automated lane of the song, of each session clip and of
///        each of an instrument clip's rows (`song`, `c<i>`, `c<i>r<j>`), the selected param of the song and of each
///        session clip, the editor's param type (`P` a sound's params, `V` note velocity), then the undo and redo
///        depths and the type of the last undo step (`-` for none).
[[nodiscard]] inline std::string lane_digest() {
	std::string out = "lanes:";
	detail::append_lanes(out, "song", currentSong->paramManager);
	const auto& clips = currentSong->live.clips.session_clips;
	for (int32_t i = 0; i < std::ssize(clips); ++i) {
		Clip* const clip = clips[i];
		detail::append_lanes(out, std::format("c{}", i), clip->paramManager);
		if (clip->type == ClipType::INSTRUMENT) {
			auto& rows = static_cast<InstrumentClip*>(clip)->noteRows;
			for (int32_t r = 0; r < std::ssize(rows); ++r) {
				detail::append_lanes(out, std::format("c{}r{}", i, r), rows[r].paramManager);
			}
		}
	}
	out += std::format(" | sel song={}",
	                   detail::selection_text(currentSong->selectedParam, currentSong->lastSelectedParamShortcutX,
	                                          currentSong->lastSelectedParamShortcutY));
	for (int32_t i = 0; i < std::ssize(clips); ++i) {
		const Clip* const clip = clips[i];
		out += std::format(" c{}={}", i,
		                   detail::selection_text(clip->selectedParam, clip->lastSelectedParamShortcutX,
		                                          clip->lastSelectedParamShortcutY));
	}
	const Action* const last = actionLogger.firstAction[BEFORE];
	out += std::format(" | type={} undo={} redo={} last={}",
	                   automationView.automationParamType == AutomationParamType::NOTE_VELOCITY ? 'V' : 'P',
	                   ne::undo_steps(), detail::redo_steps(),
	                   last != nullptr ? std::format("{}", static_cast<int32_t>(last->type)) : std::string{"-"});
	return out;
}

/// @brief The context the view shows: `arr` the arrangement, `audio` an audio clip, else the instrument clip's kind
///        (`synth`, `kit`, `kit_entire`, `midi`, `cv`).
[[nodiscard]] inline std::string_view context_text() {
	if (automationView.onArrangerView) {
		return "arr";
	}
	const Clip* const clip = currentSong->getCurrentClip();
	if (clip == nullptr) {
		return "-";
	}
	if (clip->type == ClipType::AUDIO) {
		return "audio";
	}
	switch (clip->output->type) {
	case OutputType::SYNTH:
		return "synth";
	case OutputType::KIT:
		return static_cast<const InstrumentClip*>(clip)->affectEntire ? "kit_entire" : "kit";
	case OutputType::MIDI_OUT:
		return "midi";
	case OutputType::CV:
		return "cv";
	default:
		return "?";
	}
}

/// @brief The view's state around the lanes: the mode while the view is the root (`o` overview, `p` param editor,
///        `n` note editor, `-` another root), the context, the note-edit session's press count and held audition rows
///        (a bit each, row 0 lowest), the UI mode's bits, the root and current UI (`note_edit::ui_letter`), the
///        interpolation and pad-selection toggles and whether the view sits under the menu, and the lit LEDs.
[[nodiscard]] inline std::string ui_digest() {
	const auto& session = deluge::gui::ui::shared_note_edit_session();
	char mode = '-';
	if (getRootUI() == &automationView) {
		mode = automationView.inNoteEditor() ? 'n' : automationView.inAutomationEditor() ? 'p' : 'o';
	}
	return std::format(
	    "mode={} ctx={} presses={} held={:02x} uimode={:x} root={} ui={} interp={} padsel={} menu={} "
	    "leds={}",
	    mode, context_text(), session.count(), static_cast<uint32_t>(session.auditioned_rows().to_ulong()),
	    currentUIMode, ne::ui_letter(getRootUI()), ne::ui_letter(getCurrentUI()), automationView.interpolation ? 1 : 0,
	    automationView.padSelectionOn ? 1 : 0, automationView.onMenuView ? 1 : 0, session::legacy_leds());
}

/// @brief The legacy automation view, live: the note-editing rig's live side opened on the case's context, its gold
///        knobs' pushes delivered to the current UI as the encoder routine delivers them, and each frame's model the
///        automation digests.
class LegacySide final : public diff::Side {
public:
	explicit LegacySide(Rig& rig) : rig_(rig), live_(rig.base) {}

	/// @brief The popups this side records.
	[[nodiscard]] deluge::ui::scenes::spec::PopupCapture& popups() { return live_.popups(); }

	void enter() override {
		rig_.configure();
		live_.enter();
		if (rig_.kind == SongKind::ARRANGEMENT) {
			// The arranger's CLIP with no UI mode: the song's lanes in the automation view.
			live_.feed(diff::Step::press(ButtonId::Clip, true), 0);
			live_.feed(diff::Step::press(ButtonId::Clip, false), 0);
		}
	}

	void feed(const diff::Step& s, uint32_t at_ms) override {
		if (s.kind == diff::Step::Kind::Button && (s.button == ButtonId::ModEnc0 || s.button == ButtonId::ModEnc1)) {
			// No matrix button: the encoder routine hands a gold knob's push to the current UI.
			getCurrentUI()->modEncoderButtonAction(s.button == ButtonId::ModEnc0 ? 0 : 1, s.down);
			return;
		}
		live_.feed(s, at_ms);
	}

	[[nodiscard]] diff::Frame frame(uint32_t at_ms) override {
		diff::Frame out = live_.frame(at_ms);
		out.model = lane_digest() + " | " + ui_digest();
		return out;
	}

private:
	Rig& rig_;
	ne::LiveSide live_;
};

} // namespace deluge::ui::test::automation
