export module deluge.ui.shell.gesture;
import std.compat;

export namespace deluge::ui::shell {

/// @brief Something a scene or service is in the middle of, which other parts of the UI and the engine's decisions
///        ask about: an audition held, a stutter running, a button held for its chord.
///
/// Each is owned by the one scene or service whose state it is, which answers it from that state
/// (`Scene::gestures`, `Service::gestures`); the shell gathers them (`Shell::gestures`). Nothing in the app sets one
/// from outside its owner, so none outlives the state it describes; only a spec stages one (`ports::view::stage`).
enum class Gesture : uint8_t {
	Auditioning,         ///< a clip view's or the keyboard's audition pads held
	Stuttering,          ///< a stutter running
	Quantizing,          ///< a clip's notes being quantized by a held turn
	XEncoderHeld,        ///< the horizontal encoder's button held on a clip or automation view
	NotesHeld,           ///< a clip view's note pads held for editing
	ScaleButtonHeld,     ///< SCALE held on a clip view, for its chord
	SelectingMidiCc,     ///< a MIDI clip's CC being chosen with the select encoder
	DraggingKitRow,      ///< a kit's row held and dragged
	AddingDrumRow,       ///< a new drum row being added below a kit's rows
	SaveHeld,            ///< SAVE held, for its chord
	LoadHeld,            ///< LOAD held, for its chord
	MidiLearn,           ///< MIDI learn on
	AffectEntireHeld,    ///< AFFECT ENTIRE held in a kit row's menu
	ArrangementRowHeld,  ///< an arrangement row's audition pad held
	ViewingRecordArming, ///< RECORD held on the arrangement, showing which tracks are armed
	ClipTransition,      ///< a clip opening or closing with its animation
	Loading,             ///< a song's, instrument's or samples' load holding the UI
	ClipHeld,            ///< a session clip's pad held
	Count,
};

/// @brief A set of gestures.
class Gestures {
public:
	constexpr Gestures() = default;
	constexpr Gestures(std::initializer_list<Gesture> gestures) {
		for (const Gesture g : gestures) {
			set(g);
		}
	}

	/// @return Whether @p g is in the set.
	[[nodiscard]] constexpr bool has(Gesture g) const { return (bits_ & bit(g)) != 0; }
	/// @return The set as a word, gesture `g` at bit `g`: for a log line or a digest.
	[[nodiscard]] constexpr uint32_t bits() const { return bits_; }
	/// @return Whether the set is empty.
	[[nodiscard]] constexpr bool none() const { return bits_ == 0; }
	/// @return Whether every gesture in the set is one of @p allowed: true for the empty set.
	[[nodiscard]] constexpr bool within(Gestures allowed) const { return (bits_ & ~allowed.bits_) == 0; }

	/// @brief Put @p g in the set, or take it out.
	constexpr void set(Gesture g, bool on = true) {
		if (on) {
			bits_ |= bit(g);
		}
		else {
			bits_ &= ~bit(g);
		}
	}

	constexpr Gestures& operator|=(Gestures other) {
		bits_ |= other.bits_;
		return *this;
	}
	[[nodiscard]] friend constexpr Gestures operator|(Gestures a, Gestures b) { return a |= b; }
	[[nodiscard]] friend constexpr bool operator==(Gestures a, Gestures b) = default;

private:
	[[nodiscard]] static constexpr uint32_t bit(Gesture g) { return uint32_t{1} << std::to_underlying(g); }

	uint32_t bits_ = 0;
	static_assert(std::to_underlying(Gesture::Count) <= 32);
};

} // namespace deluge::ui::shell
