// SPDX-License-Identifier: GPL-3.0-or-later
#include "learn_list.h"

#include "gui/ui/sound_editor.h"
#include "gui/views/view.h"
#include "hid/display/oled.h"
#include "io/midi/midi_engine.h"
#include "model/clip/clip.h"
#include "model/instrument/kit.h"
#include "model/instrument/midi_instrument.h"
#include "model/song/song.h"
#include "processing/audio_output.h"
#include "processing/sound/sound_drum.h"
#include "processing/sound/sound_instrument.h"
#include "util/exceptions.h"
#include "util/functions.h"

namespace deluge::gui::menu_item::midi {
namespace {
using namespace deluge::modulation;
using enum l10n::String;

constexpr int global = 0, follow = 1, transpose = 2, sections = 3, firstTrack = 4;
constexpr l10n::String commands[] = {STRING_FOR_RESTART,   STRING_FOR_PLAY,           STRING_FOR_RECORD,
                                     STRING_FOR_TAP_TEMPO, STRING_FOR_LOOP,           STRING_FOR_LAYERING_LOOP,
                                     STRING_FOR_UNDO,      STRING_FOR_REDO,           STRING_FOR_FILL,
                                     STRING_FOR_TRANSPOSE, STRING_FOR_SONG_LOAD_NEXT, STRING_FOR_SHIFT};
static_assert(std::size(commands) == util::to_underlying(GlobalMIDICommand::LAST));

// Use the same * placeholder as formatted menu titles, also allowing named clips and drums.
std::string formatLabel(l10n::String label, std::string_view value) {
	std::string text = l10n::get(label);
	auto placeholder = text.find('*');
	if (placeholder != std::string::npos) {
		text.replace(placeholder, 1, value);
	}
	return text;
}

std::string trackName(Output& track, int number) {
	if (!track.name.isEmpty()) {
		return track.name.get();
	}
	if (track.type == OutputType::MIDI_OUT) {
		auto& midi = static_cast<MIDIInstrument&>(track);
		int channel = midi.getChannel();
		if (channel < 16) {
			char slot[12];
			slotToString(channel + 1, midi.channelSuffix, slot, 1);
			return std::string(l10n::get(STRING_FOR_MIDI)) + ' ' + slot;
		}
		if (channel == MIDI_CHANNEL_MPE_LOWER_ZONE) {
			return l10n::get(STRING_FOR_MPE_LOWER_SHORT);
		}
		if (channel == MIDI_CHANNEL_MPE_UPPER_ZONE) {
			return l10n::get(STRING_FOR_MPE_UPPER_SHORT);
		}
		return l10n::get(STRING_FOR_TRANSPOSE);
	}
	if (track.type == OutputType::CV) {
		int channel = static_cast<NonAudioInstrument&>(track).getChannel();
		if (channel >= 2) {
			return l10n::get(STRING_FOR_CV_BOTH);
		}
		return std::string(l10n::get(STRING_FOR_CV)) + ' ' + std::to_string(channel + 1);
	}
	auto label = STRING_FOR_NONE;
	switch (track.type) {
	case OutputType::SYNTH:
		label = STRING_FOR_SYNTH;
		break;
	case OutputType::KIT:
		label = STRING_FOR_KIT;
		break;
	case OutputType::AUDIO:
		label = STRING_FOR_AUDIO_PLAYER;
		break;
	default:
		break;
	}
	return std::string(l10n::get(label)) + ' ' + std::to_string(number);
}

std::string groupName(int group, Output* track) {
	switch (group) {
	case global:
		return l10n::get(STRING_FOR_COMMANDS);
	case follow:
		return l10n::get(STRING_FOR_FOLLOW_TITLE);
	case transpose:
		return l10n::get(STRING_FOR_TRANSPOSE);
	case sections:
		return l10n::get(STRING_FOR_SECTIONS);
	default:
		if (!track) {
			return l10n::get(STRING_FOR_SONG);
		}
		return formatLabel(STRING_FOR_NAMED_TRACK, trackName(*track, group - firstTrack + 1));
	}
}

enum class Source { Command, Channel, Knob };

std::string sourceText(const LearnedMIDI& input, Source source) {
	int channel = input.channelOrZone;
	std::string message;
	if (source == Source::Command || (source == Source::Channel && channel >= IS_A_CC)) {
		auto type = STRING_FOR_NOTE;
		if (channel >= IS_A_PC) {
			channel -= IS_A_PC;
			type = STRING_FOR_MIDI_PC_SHORT;
		}
		else if (channel >= IS_A_CC) {
			channel -= IS_A_CC;
			type = STRING_FOR_MIDI_CC_SHORT;
		}
		message = l10n::get(type);
		message += ' ';
		if (source == Source::Command) {
			message += std::to_string(input.noteOrCC) + " ";
		}
	}
	else if (source == Source::Knob) {
		message = input.noteOrCC == 128
		              ? std::string(l10n::get(STRING_FOR_PITCH_BEND))
		              : std::string(l10n::get(STRING_FOR_MIDI_CC_SHORT)) + ' ' + std::to_string(input.noteOrCC);
		message += ' ';
	}
	if (channel == MIDI_CHANNEL_MPE_LOWER_ZONE) {
		message += l10n::get(STRING_FOR_MPE_LOWER_SHORT);
	}
	else if (channel == MIDI_CHANNEL_MPE_UPPER_ZONE) {
		message += l10n::get(STRING_FOR_MPE_UPPER_SHORT);
	}
	else {
		message += l10n::get(STRING_FOR_MIDI_CHANNEL_SHORT);
		message += ' ' + std::to_string(channel + 1);
	}
	if (input.cable) {
		message += " ";
		message += input.cable->getDisplayName();
	}
	return message;
}

// Count, display and remove using the same traversal so a row always corresponds to one binding.
struct Mappings {
	deluge::vector<LearnListRow>* rows = nullptr;
	int remove = -1;
	const LearnedMIDI* selectedMapping = nullptr;
	bool clearGroup = false;
	int count = 0;
	Instrument* instrument = nullptr;

	template <class Label>
	void add(LearnedMIDI& input, Source source, Label label, bool markEdited = false) {
		if (!input.containsSomething()) {
			return;
		}
		if (rows) {
			rows->push_back({label() + "  " + sourceText(input, source), &input});
		}
		if ((count++ == remove && selectedMapping == &input) || clearGroup) {
			if (instrument && &input == &instrument->midiInput) {
				instrument->clearMonoExpression();
			}
			input.clear();
			if (markEdited && instrument) {
				instrument->beenEdited(false);
			}
		}
	}

	void knobs(ModControllableAudio& owner, params::Kind kind, const std::string& prefix = {}) {
		auto& knobs = owner.midi_knobs;
		int first = count;
		count += knobs.size();
		if (knobs.empty()) {
			return;
		}
		if (clearGroup) {
			knobs.clear();
		}
		else if (remove >= first && remove < count && selectedMapping == &knobs[remove - first].midiInput) {
			knobs.erase(knobs.begin() + (remove - first));
		}
		else if (rows) {
			for (const auto& knob : knobs) {
				auto desc = knob.paramDescriptor;
				int id = desc.getJustTheParam();
				std::string label = prefix;
				if (desc.hasSecondSource()) {
					label += getSourceDisplayNameForOLED(desc.getSecondSourceFromTop());
					label += " > ";
				}
				if (!desc.isJustAParam()) {
					label += getSourceDisplayNameForOLED(desc.getTopLevelSource());
					label += " > ";
				}
				label += id >= params::UNPATCHED_START
				             ? params::getParamDisplayName(kind, id - params::UNPATCHED_START, &owner)
				             : params::getParamDisplayName(params::Kind::PATCHED, id, &owner);
				rows->push_back({label + "  " + sourceText(knob.midiInput, Source::Knob), &knob.midiInput});
			}
			return;
		}
		else {
			return;
		}
		owner.ensureInaccessibleParamPresetValuesWithoutKnobsAreZero(currentSong);
		if (instrument) {
			instrument->beenEdited(false);
		}
	}

	void track(Output& output) {
		if (output.type != OutputType::AUDIO) {
			instrument = static_cast<Instrument*>(&output);
			add(
			    instrument->midiInput, Source::Channel,
			    [&] {
				    if (output.type == OutputType::KIT) {
					    int rootNote = instrument->midiInput.noteOrCC;
					    return formatLabel(STRING_FOR_KIT_INPUT_ROOT, std::to_string(rootNote == 255 ? 0 : rootNote));
				    }
				    return std::string(l10n::get(STRING_FOR_INPUT));
			    },
			    true);
		}
		for (auto* clips : {&currentSong->sessionClips, &currentSong->arrangementOnlyClips}) {
			for (int i = 0; i < clips->getNumElements(); ++i) {
				auto* clip = clips->getClipAtIndex(i);
				if (clip->output == &output) {
					add(clip->muteMIDICommand, Source::Command, [&] {
						auto label = clips == &currentSong->sessionClips ? STRING_FOR_CLIP_MUTE
						                                                 : STRING_FOR_ARRANGEMENT_CLIP_MUTE;
						return formatLabel(label, clip->name.isEmpty() ? std::to_string(i + 1) : clip->name.get());
					});
				}
			}
		}
		switch (output.type) {
		case OutputType::SYNTH:
			knobs(static_cast<SoundInstrument&>(output), params::Kind::UNPATCHED_SOUND);
			break;
		case OutputType::AUDIO:
			knobs(static_cast<AudioOutput&>(output), params::Kind::UNPATCHED_GLOBAL);
			break;
		case OutputType::KIT: {
			auto& kit = static_cast<Kit&>(output);
			knobs(kit, params::Kind::UNPATCHED_GLOBAL);
			for (auto* drum = kit.firstDrum; drum; drum = drum->next) {
				add(
				    drum->midiInput, Source::Command,
				    [&] { return formatLabel(STRING_FOR_DRUM_INPUT, drum->getDrumName()); }, true);
				add(
				    drum->muteMIDICommand, Source::Command,
				    [&] { return formatLabel(STRING_FOR_DRUM_MUTE, drum->getDrumName()); }, true);
				if (drum->type == DrumType::SOUND) {
					knobs(static_cast<SoundDrum&>(*drum), params::Kind::UNPATCHED_SOUND,
					      rows ? drum->getDrumName() + " " : "");
				}
			}
			break;
		}
		default:
			break;
		}
	}

	void collect(int group, Output* output) {
		if (group == global) {
			for (int i = 0; i < std::size(commands); ++i) {
				if (i == util::to_underlying(GlobalMIDICommand::TRANSPOSE)) {
					continue;
				}
				add(midiEngine.globalMIDICommands[i], Source::Command,
				    [&] { return std::string(l10n::get(commands[i])); });
			}
		}
		else if (group == follow) {
			for (int i = 0; i < kNumMIDIFollowChannelTypesIncludingTracks; ++i) {
				add(midiEngine.midiFollowChannelType[i], Source::Channel, [&] {
					constexpr l10n::String channels[] = {STRING_FOR_FOLLOW_CHANNEL_A, STRING_FOR_FOLLOW_CHANNEL_B,
					                                     STRING_FOR_FOLLOW_CHANNEL_C};
					static_assert(std::size(channels) == kNumMIDIFollowChannelTypes);
					if (i < kNumMIDIFollowChannelTypes) {
						return std::string(l10n::get(channels[i]));
					}
					return formatLabel(STRING_FOR_NUMBERED_TRACK, std::to_string(i - kNumMIDIFollowChannelTypes + 1));
				});
			}
		}
		else if (group == transpose) {
			add(midiEngine.globalMIDICommands[util::to_underlying(GlobalMIDICommand::TRANSPOSE)], Source::Channel,
			    [] { return std::string(l10n::get(STRING_FOR_CHANNEL)); });
		}
		else if (group == sections) {
			for (int i = 0; i < kMaxNumSections; ++i) {
				add(currentSong->sections[i].launchMIDICommand, Source::Command,
				    [&] { return formatLabel(STRING_FOR_NUMBERED_SECTION, std::to_string(i + 1)); });
			}
		}
		else if (output) {
			track(*output);
		}
		else {
			knobs(currentSong->globalEffectable, params::Kind::UNPATCHED_GLOBAL);
		}
	}
};

template <typename Visitor>
void forEachGroup(Visitor visit) {
	for (int group = global; group < firstTrack; ++group) {
		visit(group, nullptr);
	}
	int group = firstTrack;
	for (auto* output = currentSong->firstOutput; output; output = output->next) {
		visit(group++, output);
	}
	if (!currentSong->globalEffectable.midi_knobs.empty()) {
		visit(group, nullptr);
	}
}

bool trackStillExists(Output* track) {
	if (!track) {
		return true;
	}
	for (auto* output = currentSong->firstOutput; output; output = output->next) {
		if (output == track) {
			return true;
		}
	}
	return false;
}

LearnList detailsMenu;
} // namespace

LearnList learnListMenu{&detailsMenu};

void LearnMenu::beginSession(MenuItem* from) {
	learnListMenu.updateTotal();
	Submenu::beginSession(from);
}

void LearnList::updateTotal() {
	Mappings mappings;
	forEachGroup([&](int group, Output* output) { mappings.collect(group, output); });
	intToString(mappings.count, totalText);
}

void LearnList::drawName() {
	char label[32];
	snprintf(label, sizeof(label), "%s %s", l10n::get(name), totalText);
	display->setScrollingText(label);
}

int32_t LearnList::getSubmenuItemTypeRenderLength() {
	return hid::display::OLED::main.getStringWidthInPixels(totalText, kTextSpacingY) + 2 * kTextSpacingX;
}

void LearnList::renderSubmenuItemTypeForOled(int32_t yPixel) {
	hid::display::OLED::main.drawStringAlignRight(totalText, yPixel, kTextSpacingX, kTextSpacingY,
	                                              OLED_MAIN_WIDTH_PIXELS - kTextSpacingX);
}

void LearnList::beginSession(MenuItem* from) {
	if (details) {
		song = currentSong;
	}
	if (!from) {
		selected = 0;
	}
	refresh();
}

void LearnList::refresh() try {
	rows.clear();
	if (details) {
		auto append = [&](int group, Output* output) {
			Mappings mappings;
			mappings.collect(group, output);
			if (mappings.count > 0) {
				rows.push_back(
				    {.text = groupName(group, output), .track = output, .count = mappings.count, .group = group});
			}
		};
		forEachGroup(append);
	}
	else if (song == currentSong && trackStillExists(categoryTrack)) {
		Mappings{.rows = &rows}.collect(category, categoryTrack);
	}
	selected = std::clamp(selected, 0, std::max(0, int(rows.size()) - 1));
	redraw();
}

catch (deluge::exception e) {
	if (e != deluge::exception::BAD_ALLOC) {
		throw;
	}
	rows.clear();
	selected = 0;
	display->displayError(Error::INSUFFICIENT_RAM);
}

void LearnList::redraw() {
	if (display->haveOLED()) {
		renderUIsForOled();
	}
	else {
		if (rows.empty()) {
			display->setText(l10n::get(STRING_FOR_NONE));
			return;
		}
		auto& row = rows[selected];
		// The seven-segment scrolling layer stores its position in an int8_t.
		char line[INT8_MAX + 1];
		char suffix[12] = {};
		if (details) {
			suffix[0] = ' ';
			intToString(row.count, suffix + 1);
		}
		int length = std::min(row.text.size(), INT8_MAX - strlen(suffix));
		memcpy(line, row.text.data(), length);
		strcpy(line + length, suffix);
		display->setScrollingText(line);
	}
}

void LearnList::selectEncoderAction(int32_t offset) {
	selected = std::clamp<int32_t>(selected + offset, 0, std::max(0, int(rows.size()) - 1));
	redraw();
}

void LearnList::drawPixelsForOled() {
	std::array<std::string_view, kOLEDMenuNumOptionsVisible> visible;
	if (rows.empty()) {
		visible[0] = l10n::get(STRING_FOR_NONE);
		drawItemsForOled(std::span(visible).first(1), -1);
		return;
	}
	int start = std::clamp(selected - 1, 0, std::max(0, int(rows.size()) - int(visible.size())));
	int length = std::min(int(rows.size()) - start, int(visible.size()));
	for (int i = 0; i < length; ++i) {
		visible[i] = rows[start + i].text;
	}
	if (!details) {
		drawItemsForOled(std::span(visible).first(length), selected - start);
		return;
	}
	// Keep counts visible even while the selected track name scrolls.
	auto& canvas = hid::display::OLED::main;
	for (int i = 0; i < length; ++i) {
		auto label = visible[i];
		char count[12];
		intToString(rows[start + i].count, count);
		int right = OLED_MAIN_WIDTH_PIXELS - kTextSpacingX;
		int labelEnd = right - canvas.getStringWidthInPixels(count, kTextSpacingY) - kTextSpacingX;
		int y = OLED_MAIN_TOPMOST_PIXEL + (OLED_MAIN_HEIGHT_PIXELS == 64 ? 15 : 14) + i * kTextSpacingY;
		canvas.drawString(label, kTextSpacingX, y, kTextSpacingX, kTextSpacingY, 0, labelEnd - kTextSpacingX);
		canvas.drawStringAlignRight(count, y, kTextSpacingX, kTextSpacingY, right);
		if (i + start == selected) {
			canvas.invertLeftEdgeForMenuHighlighting(0, OLED_MAIN_WIDTH_PIXELS, y, y + 8);
			hid::display::OLED::setupSideScroller(0, label, kTextSpacingX, labelEnd, y, y + 8, kTextSpacingX,
			                                      kTextSpacingY, true);
		}
	}
}

MenuItem* LearnList::selectButtonPress() {
	if (!details || rows.empty()) {
		return NO_NAVIGATION;
	}
	if (song != currentSong || !trackStillExists(rows[selected].track)) {
		song = currentSong;
		refresh();
		return NO_NAVIGATION;
	}
	details->song = currentSong;
	details->categoryTrack = rows[selected].track;
	details->category = rows[selected].group;
	details->categoryTitle = std::move(rows[selected].text);
	return details;
}

bool LearnList::allowsLearnMode() {
	return soundEditor.getCurrentMenuItem() == this && !rows.empty();
}

void LearnList::unlearnAction() {
	if (!allowsLearnMode()) {
		return;
	}
	auto& row = rows[selected];
	int group = details ? row.group : category;
	Output* track = details ? row.track : categoryTrack;
	if (song == currentSong && trackStillExists(track)) {
		Mappings{.remove = details ? -1 : selected, .selectedMapping = row.mapping, .clearGroup = details != nullptr}
		    .collect(group, track);
		view.setKnobIndicatorLevels();
	}
	if (details) {
		song = currentSong;
	}
	refresh();
}

std::string_view LearnList::getTitle() const {
	return details ? MenuItem::getTitle() : std::string_view(categoryTitle);
}

void LearnList::endSession() {
	deluge::vector<LearnListRow>().swap(rows);
	MenuItem::endSession();
}
} // namespace deluge::gui::menu_item::midi
