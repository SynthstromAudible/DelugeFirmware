#pragma once

import std.compat;

/// @file
/// @brief What an engine reports when something happened that the user may need to see: typed outcomes, presented
///        by the shell's services and the shell-host's engine host. Engines never pick wording, popups or LEDs.
///
/// A leaf like the rest of `base/notify`: errors travel as `int16_t` codes (`static_cast` of `::Error`) and model
/// objects as the underlying value of their durable id (`Clip::id()`, `Output::id()`), never as pointers.
/// `util/outcome.h` is the typed layer `src/deluge` raises through.

namespace deluge::base::notify {

/// No clip or output: an id slot left empty.
inline constexpr uint32_t kNoId = 0xFFFF'FFFF;

/// The kind of document a load or save names.
enum class Document : uint8_t { Song, Instrument, Pattern, MidiDevice, Samples, Folder };

enum class OutcomeKind : uint8_t {
	// Load
	LoadBegan,      ///< DocumentOutcome
	LoadEnded,      ///< DocumentOutcome; error_code 0 when it loaded
	ListBegan,      ///< the next-song listing started (no payload)
	ListEnded,      ///< the next-song listing ended (no payload)
	SongReleasing,  ///< the old song is about to go (no payload)
	SongSwapped,    ///< the new song is current; its finishing samples load next (no payload)
	SongLoaded,     ///< the swap finished (no payload)
	SongFellBack,   ///< FlagOutcome: on = a blank song replaced a lost one, off = the old song stays
	SongHeld,       ///< loaded while LOAD is held: waiting for its release (no payload)
	SongWillBegin,  ///< LoopsOutcome: 0 = at the next launch
	SongArmChanged, ///< ArmOutcome
	// Save
	SaveBegan,     ///< DocumentOutcome
	SaveEnded,     ///< DocumentOutcome; error_code 0 when it saved
	SaveNameTaken, ///< DocumentOutcome
	Saved,         ///< DocumentOutcome: the job's bookkeeping after a good write is done
	// Import, claim and the loading gate
	ImportBegan,  ///< DocumentOutcome
	ImportEnded,  ///< DocumentOutcome
	ClaimRefused, ///< RefusalOutcome
	GateChanged,  ///< GateOutcome
	// Instrument and output
	InstrumentReplaced,   ///< InstrumentOutcome
	OutputChannelChanged, ///< ChannelOutcome
	OutputTypeBlink,      ///< BlinkOutcome
	OutputRefused,        ///< RefusalOutcome
	ViewFollowUp,         ///< FollowUpOutcome: a step the engine host performs on a legacy view
	RowsRandomized,       ///< RandomizedOutcome
	// Session edits
	SessionEditRefused, ///< RefusalOutcome (why = the port's EditRefusal value)
	SessionEditNoted,   ///< RefusalOutcome (why = Refusal::SwitchingToTrackFailed / Refusal::Copied)
	SyncScalingChanged, ///< the sync-scaling clip refused an edit (no payload)
	RecordArmChanged,   ///< FlagOutcome
	// Readouts of the song
	TempoShown, ///< TempoOutcome: the tempo was set or asked for; the screen on top shows it, or a popup does
	ScaleShown, ///< ScaleOutcome: the song's key was asked for or may have moved; the screen on top shows it, or a
	            ///< popup
	// Takes
	TakeBegan, ///< ClipOutcome: a clip began recording linearly (session or arrangement); outside a clip view the UI
	           ///< makes it the current clip
	SessionTakeBegan, ///< SessionTakeOutcome: a session clip began recording linearly; the UI follows it or repaints
	                  ///< its row
	TakeUndone, ///< ClipOutcome: undoing a take's start left its clip active and current; the UI keeps it active when
	            ///< it shows the clip, and deactivates it otherwise
	// Card files
	FileDeleteEnded, ///< FlagOutcome: on = the card removed the file, off = it refused or stalled
	// The USB host port
	UsbHostChanged, ///< UsbHostOutcome: a device on the host port came, went or was refused, past the boot
	// Failure
	Failed, ///< FailureOutcome
};

enum class ArmState : uint8_t { Unarmed, Armed, NewSongPlaying };

/// Who closed the loading gate (the shell keeps it as `UI_MODE_LOADING_SONG_ESSENTIAL_SAMPLES`).
enum class GateOwner : uint8_t { SongLoad, InstrumentLoad, FolderImport, SampleClaim, RandomizeDrums, ClearSong };

enum class Refusal : uint8_t {
	ClipRecording,
	NoUnusedChannels,
	ClipInArranger,
	SwitchingToTrackFailed,
	Copied,
};

enum class Replacement : uint8_t { PresetStep, TypeChange, NewInstrument, SwitchedToCv };

/// A step on a legacy view or adapter, which the engine host performs.
enum class FollowUp : uint8_t {
	KnobsOnClip,              ///< clip
	KnobsOnSong,              ///<
	EndKnobsStutter,          ///<
	RewriteViewLeds,          ///<
	RefreshKnobIndicators,    ///<
	KeyboardLayout,           ///< clip: refresh when it is the current instrument clip
	KeyboardInstrument,       ///< output
	SessionRows,              ///<
	MinderLeds,               ///<
	ClipRootRedraw,           ///<
	RowColoursIfClipRoot,     ///<
	PadsIfClipRoot,           ///<
	OutputChangedUnderRoot,   ///<
	ClearWorkingNow,          ///< the working animation comes down at once
	ClearLoadingNow,          ///< the loading animation comes down at once
	ArmTickSoon,              ///< the shell's tick asked for soon, to take what the completion left
	ArrangementPlaybackBegan, ///< id = the arrangement's x scroll the playback began at (two's complement)
	ArrangerFollowReassess,   ///< whether the screen follows the play cursor, judged again at the arrangement's live
	                          ///< position
	ArrangerFollowReassessAt, ///< the same, at the position the id carries
	ArrangerPressUsed,        ///< the arranger's held instance has acted: its release does nothing more
	ReleaseUis,               ///< every UI taken down (`nullifyUIs`), the song about to be replaced
	UiForNewSong,             ///< the new song's root UI set up (`setUIForNewSong`)
	EndHeldPresses,           ///< every held pad's press ended through the UI that started it, before the UIs go
};

/// Why a DX7 cartridge was refused. The UI says each in the user's language.
enum class DxCartridgeError : uint8_t {
	None, ///< the file parsed
	FileTooSmall,
	NoSysexStart,
	NoSysexEnd,
	InvalidLength,
	ChecksumFail,
	SysexId,
	ReadError, ///< the card could not be read
};

/// Where a one-off failure happened, so its presenter can word it.
enum class Where : uint8_t {
	PresetSave,
	DocumentSave, ///< a pattern, preset or device definition the save seam failed
	OutputSwap,
	SessionEdit,
	Preview,
	Cartridge,   ///< detail = the `DxCartridgeError` the parser chose
	Multisample, ///< a folder import's finish: its error, or with none "error creating multisampled instrument"
	SliceAudition,
	Randomize,
};

enum class RandomScope : uint8_t { OneRow, ActiveRows, SelectedRows };

struct DocumentOutcome {
	Document what;
	int16_t error_code; ///< `static_cast<int16_t>(::Error)`; 0 = none
};
struct LoopsOutcome {
	int32_t loops_remaining;
};
struct ArmOutcome {
	ArmState state;
};
struct GateOutcome {
	bool closed;
	GateOwner owner;
};
struct RefusalOutcome {
	uint8_t why;
};
struct InstrumentOutcome {
	uint32_t clip;   ///< Clip::id(), or kNoId
	uint32_t output; ///< Output::id(), or kNoId
	Replacement how;
	bool clip_screen; ///< the request came from a clip screen (the adapter's fact, passed in)
};
struct ChannelOutcome {
	uint32_t output;
	int16_t channel; ///< 0-15, or the MPE zone / transpose sentinels of `definitions_cxx.hpp`
	char suffix;     ///< the channel's sub-slot letter, or '\0'
};
struct BlinkOutcome {
	uint8_t output_type; ///< `static_cast<uint8_t>(OutputType)`
	uint32_t clip;       ///< kNoId = no clip
};
struct FollowUpOutcome {
	FollowUp what;
	uint32_t id; ///< the clip or output the follow-up names, or kNoId
};
struct RandomizedOutcome {
	RandomScope scope;
	/// OneRow: the sample's file name, NUL-terminated, cut to what a popup notice's text holds.
	std::array<char, 48> name;
};
struct FlagOutcome {
	bool on;
};
/// A tempo to show. The popup's wording and the choice of screen or popup are the scenes'.
struct TempoOutcome {
	float bpm;      ///< beats per minute, as the engine would show it (an arranger's held position included)
	uint16_t token; ///< the popup's token (`NoticeQueue::next_token`), which the raiser asks `popup_up` about
};
/// The song's key, to show. Its wording depends on the song's note spelling, so the host reads the name from the song.
struct ScaleOutcome {
	int16_t root;      ///< the song's root note now
	bool when_changed; ///< shown only when the root is not the one a song screen last showed (a transposing MIDI note)
};
/// A clip a take names.
struct ClipOutcome {
	uint32_t clip; ///< Clip::id()
};
/// A session take that began.
struct SessionTakeOutcome {
	uint32_t clip;              ///< Clip::id()
	bool current_shares_output; ///< the song's current clip, before the take's own clone, played the take's output
};
/// What the USB host stack did.
enum class UsbHostEvent : uint8_t { HubAttached, DeviceDetached, DeviceNotRecognized, DevicesMax };
struct UsbHostOutcome {
	UsbHostEvent event;
};
struct FailureOutcome {
	int16_t error_code;
	Where where;
	uint16_t detail; ///< Where::Cartridge: a `DxCartridgeError`; else 0
};

using Payload =
    std::variant<std::monostate, DocumentOutcome, LoopsOutcome, ArmOutcome, GateOutcome, RefusalOutcome,
	             InstrumentOutcome, ChannelOutcome, BlinkOutcome, FollowUpOutcome, RandomizedOutcome, FlagOutcome,
	             TempoOutcome, ScaleOutcome, ClipOutcome, SessionTakeOutcome, UsbHostOutcome, FailureOutcome>;

struct Outcome {
	OutcomeKind kind = OutcomeKind::Failed;
	Payload payload;
};
static_assert(std::is_trivially_copyable_v<Outcome>);

/// @return @p outcome's payload as a @p T, or null when it carries another: a handler returns rather than throw.
template <class T>
[[nodiscard]] const T* payload_of(const Outcome& outcome) {
	return std::get_if<T>(&outcome.payload);
}

/// @return Whether @p kind is acted on only by the host, at the raise: no service reads it, so it takes no ring slot.
[[nodiscard]] constexpr bool host_only(OutcomeKind kind) {
	return kind == OutcomeKind::TakeBegan || kind == OutcomeKind::SessionTakeBegan || kind == OutcomeKind::TakeUndone;
}

/// Room for a load's or swap's whole burst, the host-only kinds included, so none pushes out a presenter's
/// begin before the shell drains.
inline constexpr size_t kOutcomeCapacity = 32;

/// @brief The outcome ring: raised from the interaction tier, popped by the shell's tick. Overwrites the oldest
///        when full, as `NoticeQueue` does.
class OutcomeQueue {
public:
	[[nodiscard]] bool raise(const Outcome& o);
	bool pop(Outcome& out);
	[[nodiscard]] size_t size() const {
		return head_.load(std::memory_order_acquire) - tail_.load(std::memory_order_acquire);
	}
	/// A load, save or import has begun and not yet ended.
	[[nodiscard]] bool working_up() const { return working_up_.load(std::memory_order_relaxed); }

private:
	std::array<Outcome, kOutcomeCapacity> ring_{};
	std::atomic<uint32_t> head_{0};
	std::atomic<uint32_t> tail_{0};
	std::atomic<bool> working_up_{false};
};

OutcomeQueue& outcomes();

using OutcomeHost = void (*)(const Outcome&);
/// The shell-host's synchronous handler; called on the raising tier just after the ring takes the outcome.
void set_outcome_host(OutcomeHost host);
/// @return Whether a host is installed: the raiser of an outcome whose act is the host's takes its own no-UI branch
///         when none is (a render or export with no UI).
[[nodiscard]] bool outcome_host_installed();
/// A spec's observer, called before the host.
void set_outcome_observer(OutcomeHost observer);

/// Observer, then host, then the ring; counts a drop.
void raise_outcome(const Outcome& o);
uint32_t dropped_outcomes();

} // namespace deluge::base::notify
