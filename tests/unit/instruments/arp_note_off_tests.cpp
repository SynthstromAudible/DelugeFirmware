// Every note the arpeggiator switches on gets its note-off (modulation/arpeggiator.cpp): whichever held note it's
// playing, in whatever order the notes are released, and when a kit's row below a held one is deleted.
#include "CppUTest/TestHarness.h"
#include "instruments.h"
#include "modulation/arpeggiator.h"
#include <set>

TEST_GROUP(ArpNoteOffTests){};

namespace {
constexpr int32_t kC = 60;
constexpr int32_t kE = 64;
constexpr std::array<int16_t, kNumExpressionDimensions> kNoMPE{};

// The notes the arp's instructions leave sounding: a note-off ends every voice of its note, as a Sound's does
class Sounding {
public:
	std::set<int32_t> notes;

	void handle(ArpReturnInstruction const& instruction) {
		for (int32_t n = 0; n < ARP_MAX_INSTRUCTION_NOTES && instruction.glideNoteCodeOffPostArp[n] != ARP_NOTE_NONE;
		     n++) {
			notes.erase(instruction.glideNoteCodeOffPostArp[n]);
		}
		for (int32_t n = 0; n < ARP_MAX_INSTRUCTION_NOTES && instruction.noteCodeOffPostArp[n] != ARP_NOTE_NONE; n++) {
			notes.erase(instruction.noteCodeOffPostArp[n]);
		}
		if (instruction.arpNoteOn != nullptr) {
			for (int32_t n = 0;
			     n < ARP_MAX_INSTRUCTION_NOTES && instruction.arpNoteOn->noteCodeOnPostArp[n] != ARP_NOTE_NONE; n++) {
				notes.insert(instruction.arpNoteOn->noteCodeOnPostArp[n]);
			}
		}
	}
};

// An arp synced to 16ths, played as the sequencer plays it: its steps on the ticks, the clock simulated
class Played {
public:
	Instruments world; // For the song the arp reads its key from
	ArpeggiatorSettings settings;
	Sounding sounding;

	Played() {
		settings.mode = ArpMode::ARP;
		settings.syncLevel = SYNC_LEVEL_16TH;
		settings.syncType = SYNC_TYPE_EVEN;
		settings.numOctaves = 1;
		settings.octaveMode = ArpOctaveMode::UP;
		settings.noteMode = ArpNoteMode::UP;
	}

	void on(ArpeggiatorBase& arp, int32_t note) {
		arp.setSimulateClock(true); // So the notes wait for the steps
		ArpReturnInstruction instruction;
		arp.noteOn(&settings, settings.ownParams(), note, 100, &instruction, MIDI_CHANNEL_NONE, kNoMPE.data());
		sounding.handle(instruction);
	}
	ArpReturnInstruction off(ArpeggiatorBase& arp, int32_t note) {
		ArpReturnInstruction instruction;
		arp.noteOff(&settings, note, &instruction);
		sounding.handle(instruction);
		return instruction;
	}
	// Steps the arp, a period at a time
	void steps(ArpeggiatorBase& arp, int32_t count) {
		for (int32_t s = 0; s < count; s++) {
			ArpReturnInstruction instruction;
			arp.doTickForward(&settings, settings.ownParams(), &instruction, s * settings.getTicksPerPeriod(), false);
			sounding.handle(instruction);
		}
	}
	// A render after the notes are released, as the sound keeps rendering while a voice sounds
	void render(ArpeggiatorBase& arp) {
		ArpReturnInstruction instruction;
		arp.render(&settings, settings.ownParams(), &instruction, 128, 0x80000000, 0);
		sounding.handle(instruction);
	}
};
} // namespace

// Bass steps play the lowest note whichever note the arp is on. The bass note, released first, then the other one in
// the same tick (as a sequenced chord ends): the bass note is switched off, not left on.
TEST(ArpNoteOffTests, ABassStepsNoteReleasedBeforeTheLastIsSwitchedOff) {
	Played played;
	played.settings.setNonAudioParamUnsigned(deluge::modulation::params::SEQUENCER_ARP_BASS_PROBABILITY,
	                                         std::numeric_limits<uint32_t>::max());
	Arpeggiator arp;
	played.on(arp, kC);
	played.on(arp, kE);
	played.steps(arp, 2); // On the second step the arp is on E, but plays the bass note C
	CHECK((played.sounding.notes == std::set<int32_t>{kC}));

	played.off(arp, kC);
	played.off(arp, kE);
	played.render(arp);

	CHECK(played.sounding.notes.empty());
}

// In the as-played note mode the arp plays the notes in the order they were pressed. E pressed first is the one
// playing; released, then C: E is switched off.
TEST(ArpNoteOffTests, AnAsPlayedNoteReleasedBeforeTheLastIsSwitchedOff) {
	Played played;
	played.settings.noteMode = ArpNoteMode::AS_PLAYED;
	Arpeggiator arp;
	played.on(arp, kE);
	played.on(arp, kC);
	played.steps(arp, 1);
	CHECK((played.sounding.notes == std::set<int32_t>{kE}));

	played.off(arp, kE);
	played.off(arp, kC);
	played.render(arp);

	CHECK(played.sounding.notes.empty());
}

// The note playing released while another is held is switched off then, not left for the next step.
TEST(ArpNoteOffTests, TheNotePlayingReleasedWithAnotherHeldIsSwitchedOff) {
	Played played;
	played.settings.noteMode = ArpNoteMode::AS_PLAYED;
	Arpeggiator arp;
	played.on(arp, kE);
	played.on(arp, kC);
	played.steps(arp, 1);

	played.off(arp, kE);

	CHECK(played.sounding.notes.empty());
}

// The kit arp's notes are row indexes. A row below the held one deleted: the held row, now one lower, stays held, and
// releasing it switches off the row it plays, at its new index.
TEST(ArpNoteOffTests, AKitRowBelowAHeldOneDeletedLeavesItsNoteToBeSwitchedOff) {
	Played played;
	ArpeggiatorForKit arp;
	played.on(arp, 3);
	played.steps(arp, 1);
	CHECK((played.sounding.notes == std::set<int32_t>{3}));

	arp.removeDrumIndex(&played.settings, 1);
	CHECK(arp.hasAnyInputNotesActive());
	ArpReturnInstruction instruction = played.off(arp, 2);

	LONGS_EQUAL(2, instruction.noteCodeOffPostArp[0]);
	CHECK_FALSE(arp.hasAnyInputNotesActive());
}
