// What the tests of loading a song have in common: setting one up, loading its saved text, and looking at the result.
#pragma once
#include "CppUTest/TestHarness.h"
#include "instruments.h"
#include "modulation/patch/unipolar_cable.h"
#include "song_files.h"
#include "util/functions.h"
#include <string>
#include <utility>
#include <vector>

// The production JSON writer, keeping what it writes instead of writing a file.
class CapturedJsonSerializer final : public JsonSerializer {
public:
	std::string bytes;
	void write(char const* output) override { bytes += output; }
};

inline size_t occurrences(std::string const& text, std::string const& part) {
	size_t count = 0;
	for (size_t at = text.find(part); at != std::string::npos; at = text.find(part, at + 1)) {
		++count;
	}
	return count;
}

// The text with every one of an attribute removed, as a file from before the attribute has it.
inline std::string without(std::string text, std::string const& attribute) {
	for (size_t at = text.find(attribute); at != std::string::npos; at = text.find(attribute, at)) {
		text.erase(at, attribute.size());
	}
	return text;
}

inline void turn(ParamManager& manager, int32_t p, int32_t userValue) {
	manager.getPatchedParamSet()->params[p].setCurrentValueBasicForSetup(getParamFromUserValue(p, userValue));
}

// Sets a knob in a sound's preset and in one of its ParamManagers, which follows it.
inline void turnPreset(ModControllableAudio& sound, ParamManager& manager, int32_t p, int32_t userValue) {
	*sound.getPresetValueStorage(params::Kind::PATCHED, p) = getParamFromUserValue(p, userValue);
	parameterBaselinesChanged();
	turn(manager, p, userValue);
}

// A song loaded from a file's text, and destroyed with this.
class Loaded {
public:
	explicit Loaded(std::string text) : song(load(text)) {}
	~Loaded() {
		song->~Song();
		delugeDealloc(song);
	}
	Loaded(const Loaded&) = delete;
	Loaded& operator=(const Loaded&) = delete;
	Loaded(Loaded&&) = delete;
	Loaded& operator=(Loaded&&) = delete;

	Song* song;

	// The song's clips of one type of output, in order.
	[[nodiscard]] InstrumentClip* clip(OutputType type, int32_t index = 0) const {
		for (int32_t c = 0; c < song->sessionClips.getNumElements(); ++c) {
			Clip* clip = song->sessionClips.getClipAtIndex(c);
			if (clip->output->type == type && index-- == 0) {
				return static_cast<InstrumentClip*>(clip);
			}
		}
		FAIL("no such clip");
		return nullptr;
	}
	[[nodiscard]] SoundInstrument* synth() const {
		return static_cast<SoundInstrument*>(clip(OutputType::SYNTH)->output);
	}
	[[nodiscard]] ParamManager& synthParams(int32_t index = 0) const {
		return clip(OutputType::SYNTH, index)->paramManager;
	}
	[[nodiscard]] InstrumentClip* kitClip() const { return clip(OutputType::KIT); }
	[[nodiscard]] AudioClip* audioClip() const {
		for (int32_t c = 0; c < song->sessionClips.getNumElements(); ++c) {
			Clip* clip = song->sessionClips.getClipAtIndex(c);
			if (clip->type == ClipType::AUDIO) {
				return static_cast<AudioClip*>(clip);
			}
		}
		FAIL("no audio clip");
		return nullptr;
	}
	[[nodiscard]] NoteRow* row() const { return clip(OutputType::KIT)->noteRows.getElement(0); }
	// Saves the song again, as the current one, as saving one always is.
	[[nodiscard]] std::string saveAgain() const {
		Song* const current = currentSong;
		currentSong = song;
		std::string text = save(*song);
		currentSong = current;
		return text;
	}
};

using deluge::modulation::unipolar::Node;

inline void addNodes(AutoParam& param, std::vector<Node> const& nodes) {
	for (Node const& node : nodes) {
		CHECK(param.setNodeAtPos(node.pos, node.value, node.interpolated) >= 0);
	}
}

inline void checkNodes(std::vector<Node> const& expected, AutoParam const& param) {
	CHECK_EQUAL(expected.size(), static_cast<size_t>(param.nodeCount()));
	for (size_t i = 0; i < expected.size(); ++i) {
		const ParamNode* node = param.nodeAt(static_cast<int32_t>(i));
		CHECK_EQUAL(expected[i].pos, node->pos);
		CHECK_EQUAL(expected[i].value, param.getNodeValue(node));
		CHECK_EQUAL(expected[i].interpolated, node->interpolated);
	}
}
