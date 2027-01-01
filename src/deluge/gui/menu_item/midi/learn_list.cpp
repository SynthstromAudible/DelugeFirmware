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
#include "util/d_stringbuf.h"
#include "util/exceptions.h"
#include "util/functions.h"

namespace deluge::gui::menu_item::midi {
namespace {
using namespace deluge::modulation;
using enum l10n::String;

constexpr int global = 0, follow = 1, transpose = 2, sections = 3, firstTrack = 4;
constexpr std::array commands{STRING_FOR_RESTART,   STRING_FOR_PLAY,           STRING_FOR_RECORD,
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
			std::array<char, 12> slot{};
			slotToString(channel + 1, midi.channelSuffix, slot.data(), 1);
			return std::string(l10n::get(STRING_FOR_MIDI)) + ' ' + slot.data();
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
		const auto channel = static_cast<NonAudioInstrument&>(track).getChannel();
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
		if (track == nullptr) {
			return l10n::get(STRING_FOR_SONG);
		}
		return formatLabel(STRING_FOR_NAMED_TRACK, trackName(*track, group - firstTrack + 1));
	}
}

enum class Source { COMMAND, CHANNEL, KNOB };

std::string sourceText(const LearnedMIDI& input, Source source) {
	int channel = input.channelOrZone;
	std::string message;
	if (source == Source::COMMAND || (source == Source::CHANNEL && channel >= IS_A_CC)) {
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
		if (source == Source::COMMAND) {
			message += std::to_string(input.noteOrCC) + " ";
		}
	}
	else if (source == Source::KNOB) {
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
	if (input.cable != nullptr) {
		message += " ";
		message += input.cable->getDisplayName();
	}
	return message;
}

// Count, display and remove using the same traversal so a row always corresponds to one binding.
struct Mappings {
	deluge::vector<LearnListRow>* rows = nullptr;
	int remove = -1;
	const LearnedMIDI* selected_mapping = nullptr;
	bool clear_group = false;
	int count = 0;
	Instrument* instrument = nullptr;

	template <class Label>
	void add(LearnedMIDI& input, Source source, Label label, bool mark_edited = false) {
		if (!input.containsSomething()) {
			return;
		}
		if (rows != nullptr) {
			rows->push_back({.text = label() + "  " + sourceText(input, source), .mapping = &input});
		}
		if ((count++ == remove && selected_mapping == &input) || clear_group) {
			if (instrument != nullptr && &input == &instrument->midiInput) {
				instrument->clearMonoExpression();
			}
			input.clear();
			if (mark_edited && instrument != nullptr) {
				instrument->beenEdited(false);
			}
		}
	}

	void knobs(ModControllableAudio& owner, params::Kind kind, const std::string& prefix = {}) {
		auto& knobs = owner.midi_knobs;
		int first = count;
		count += static_cast<int>(knobs.size());
		if (rows != nullptr) {
			for (const auto& knob : knobs) {
				auto desc = knob.paramDescriptor;
				auto id = desc.getJustTheParam();
				std::string label = prefix;
				if (desc.hasSecondSource()) {
					label += getSourceDisplayNameForOLED(desc.getSecondSourceFromTop());
					label += " > ";
				}
				if (!desc.isJustAParam()) {
					label += getSourceDisplayNameForOLED(desc.getTopLevelSource());
					label += " > ";
				}
				if (id >= params::SEQUENCER_START) {
					label += params::getParamDisplayName(params::Kind::SEQUENCER, id - params::SEQUENCER_START, &owner);
				}
				else {
					label += id >= params::UNPATCHED_START
					             ? params::getParamDisplayName(kind, id - params::UNPATCHED_START, &owner)
					             : params::getParamDisplayName(params::Kind::PATCHED, id, &owner);
				}
				rows->push_back(
				    {.text = label + "  " + sourceText(knob.midiInput, Source::KNOB), .mapping = &knob.midiInput});
			}
			return;
		}
		if (knobs.empty()) {
			return;
		}
		if (clear_group) {
			knobs.clear();
		}
		else if (remove >= first && remove < count && selected_mapping == &knobs[remove - first].midiInput) {
			knobs.erase(knobs.begin() + (remove - first));
		}
		else {
			return;
		}
		owner.ensureInaccessibleParamPresetValuesWithoutKnobsAreZero(currentSong);
		if (instrument != nullptr) {
			instrument->beenEdited(false);
		}
	}

	void clipMutes(Output& output) {
		for (auto* clips : {&currentSong->sessionClips, &currentSong->arrangementOnlyClips}) {
			for (int i = 0; i < clips->getNumElements(); ++i) {
				auto* clip = clips->getClipAtIndex(i);
				if (clip->output == &output) {
					add(clip->muteMIDICommand, Source::COMMAND, [&] {
						auto label = clips == &currentSong->sessionClips ? STRING_FOR_CLIP_MUTE
						                                                 : STRING_FOR_ARRANGEMENT_CLIP_MUTE;
						return formatLabel(label, clip->name.isEmpty() ? std::to_string(i + 1) : clip->name.get());
					});
				}
			}
		}
	}

	void track(Output& output) {
		if (output.type != OutputType::AUDIO) {
			instrument = static_cast<Instrument*>(&output);
			add(
			    instrument->midiInput, Source::CHANNEL,
			    [&] {
				    if (output.type == OutputType::KIT) {
					    int root_note = instrument->midiInput.noteOrCC;
					    return formatLabel(STRING_FOR_KIT_INPUT_ROOT, std::to_string(root_note == 255 ? 0 : root_note));
				    }
				    return std::string(l10n::get(STRING_FOR_INPUT));
			    },
			    true);
		}
		clipMutes(output);
		if (output.type == OutputType::SYNTH) {
			knobs(static_cast<SoundInstrument&>(output), params::Kind::UNPATCHED_SOUND);
			return;
		}
		if (output.type == OutputType::AUDIO) {
			knobs(static_cast<AudioOutput&>(output), params::Kind::UNPATCHED_GLOBAL);
			return;
		}
		if (output.type != OutputType::KIT) {
			return;
		}
		auto& kit = static_cast<Kit&>(output);
		knobs(kit, params::Kind::UNPATCHED_GLOBAL);
		for (auto* drum = kit.firstDrum; drum != nullptr; drum = drum->next) {
			add(
			    drum->midiInput, Source::COMMAND,
			    [&] { return formatLabel(STRING_FOR_DRUM_INPUT, drum->getDrumName()); }, true);
			add(
			    drum->muteMIDICommand, Source::COMMAND,
			    [&] { return formatLabel(STRING_FOR_DRUM_MUTE, drum->getDrumName()); }, true);
			if (drum->type == DrumType::SOUND) {
				knobs(static_cast<SoundDrum&>(*drum), params::Kind::UNPATCHED_SOUND,
				      rows != nullptr ? drum->getDrumName() + " " : "");
			}
		}
	}

	void collect(int group, Output* output) {
		if (group == global) {
			for (size_t i = 0; i < commands.size(); ++i) {
				if (i == util::to_underlying(GlobalMIDICommand::TRANSPOSE)) {
					continue;
				}
				add(midiEngine.globalMIDICommands[i], Source::COMMAND,
				    [&] { return std::string(l10n::get(commands[i])); });
			}
		}
		else if (group == follow) {
			for (size_t i = 0; i < kNumMIDIFollowChannelTypesIncludingTracks; ++i) {
				add(midiEngine.midiFollowChannelType[i], Source::CHANNEL, [&] {
					constexpr std::array channels{STRING_FOR_FOLLOW_CHANNEL_A, STRING_FOR_FOLLOW_CHANNEL_B,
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
			add(midiEngine.globalMIDICommands[util::to_underlying(GlobalMIDICommand::TRANSPOSE)], Source::CHANNEL,
			    [] { return std::string(l10n::get(STRING_FOR_CHANNEL)); });
		}
		else if (group == sections) {
			int number = 1;
			for (auto& section : currentSong->sections) {
				add(section.launchMIDICommand, Source::COMMAND,
				    [&] { return formatLabel(STRING_FOR_NUMBERED_SECTION, std::to_string(number)); });
				++number;
			}
		}
		else if (output != nullptr) {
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
	for (auto* output = currentSong->firstOutput; output != nullptr; output = output->next) {
		visit(group++, output);
	}
	if (!currentSong->globalEffectable.midi_knobs.empty()) {
		visit(group, nullptr);
	}
}

bool trackStillExists(Output* track) {
	if (track == nullptr) {
		return true;
	}
	for (auto* output = currentSong->firstOutput; output != nullptr; output = output->next) {
		if (output == track) {
			return true;
		}
	}
	return false;
}

} // namespace

void LearnMenu::beginSession(MenuItem* from) {
	mappings_->updateTotal();
	Submenu::beginSession(from);
}

void LearnList::updateTotal() {
	Mappings mappings;
	forEachGroup([&](int group, Output* output) { mappings.collect(group, output); });
	intToString(mappings.count, total_text_.data());
}

void LearnList::drawName() {
	std::array<char, 32> buffer{};
	StringBuf label{buffer.data(), buffer.size()};
	label.append(l10n::get(name));
	label.append(" ");
	label.append(total_text_.data());
	display->setScrollingText(label.data());
}

int32_t LearnList::getSubmenuItemTypeRenderLength() {
	return hid::display::OLED::main.getStringWidthInPixels(total_text_.data(), kTextSpacingY) + (2 * kTextSpacingX);
}

void LearnList::renderSubmenuItemTypeForOled(int32_t yPixel) {
	hid::display::OLED::main.drawStringAlignRight(total_text_.data(), yPixel, kTextSpacingX, kTextSpacingY,
	                                              OLED_MAIN_WIDTH_PIXELS - kTextSpacingX);
}

void LearnList::beginSession(MenuItem* from) {
	if (details_ != nullptr) {
		song_ = currentSong;
	}
	if (from == nullptr) {
		selected_ = 0;
	}
	refresh();
}

void LearnList::refresh() try {
	rows_.clear();
	if (details_ != nullptr) {
		auto append = [&](int group, Output* output) {
			Mappings mappings;
			mappings.collect(group, output);
			if (mappings.count > 0) {
				rows_.push_back(
				    {.text = groupName(group, output), .track = output, .count = mappings.count, .group = group});
			}
		};
		forEachGroup(append);
	}
	else if (song_ == currentSong && trackStillExists(category_track_)) {
		Mappings{.rows = &rows_}.collect(category_, category_track_);
	}
	selected_ = std::clamp(selected_, 0, std::max(0, static_cast<int>(rows_.size()) - 1));
	redraw();
}

catch (deluge::exception e) {
	if (e != deluge::exception::BAD_ALLOC) {
		throw;
	}
	rows_.clear();
	selected_ = 0;
	display->displayError(Error::INSUFFICIENT_RAM);
}

void LearnList::redraw() {
	if (display->haveOLED()) {
		renderUIsForOled();
	}
	else {
		if (rows_.empty()) {
			display->setText(l10n::get(STRING_FOR_NONE));
			return;
		}
		auto& row = rows_[selected_];
		// The seven-segment scrolling layer stores its position in an int8_t.
		std::array<char, INT8_MAX + 1> line{};
		std::array<char, 12> suffix{};
		if (details_ != nullptr) {
			suffix[0] = ' ';
			intToString(row.count, suffix.data() + 1);
		}
		const size_t suffix_length = strlen(suffix.data());
		const size_t length = std::min(row.text.size(), line.size() - 1 - suffix_length);
		memcpy(line.data(), row.text.data(), length);
		memcpy(line.data() + length, suffix.data(), suffix_length + 1);
		display->setScrollingText(line.data());
	}
}

void LearnList::selectEncoderAction(int32_t offset) {
	selected_ = std::clamp<int32_t>(selected_ + offset, 0, std::max(0, static_cast<int>(rows_.size()) - 1));
	redraw();
}

void LearnList::drawPixelsForOled() {
	std::array<std::string_view, kOLEDMenuNumOptionsVisible> visible;
	if (rows_.empty()) {
		visible[0] = l10n::get(STRING_FOR_NONE);
		drawItemsForOled(std::span(visible).first(1), -1);
		return;
	}
	int start =
	    std::clamp(selected_ - 1, 0, std::max(0, static_cast<int>(rows_.size()) - static_cast<int>(visible.size())));
	int length = std::min(static_cast<int>(rows_.size()) - start, static_cast<int>(visible.size()));
	for (int i = 0; i < length; ++i) {
		visible[i] = rows_[start + i].text;
	}
	if (details_ == nullptr) {
		drawItemsForOled(std::span(visible).first(length), selected_ - start);
		return;
	}
	// Keep counts visible even while the selected track name scrolls.
	auto& canvas = hid::display::OLED::main;
	for (int i = 0; i < length; ++i) {
		auto label = visible[i];
		std::array<char, 12> count{};
		intToString(rows_[start + i].count, count.data());
		int right = OLED_MAIN_WIDTH_PIXELS - kTextSpacingX;
		int label_end = right - canvas.getStringWidthInPixels(count.data(), kTextSpacingY) - kTextSpacingX;
		int y = OLED_MAIN_TOPMOST_PIXEL + (OLED_MAIN_HEIGHT_PIXELS == 64 ? 15 : 14) + (i * kTextSpacingY);
		canvas.drawString(label, kTextSpacingX, y, kTextSpacingX, kTextSpacingY, 0, label_end - kTextSpacingX);
		canvas.drawStringAlignRight(count.data(), y, kTextSpacingX, kTextSpacingY, right);
		if (i + start == selected_) {
			canvas.invertLeftEdgeForMenuHighlighting(0, OLED_MAIN_WIDTH_PIXELS, y, y + 8);
			hid::display::OLED::setupSideScroller(0, label, kTextSpacingX, label_end, y, y + 8, kTextSpacingX,
			                                      kTextSpacingY, true);
		}
	}
}

MenuItem* LearnList::selectButtonPress() {
	if (details_ != nullptr && !rows_.empty()) {
		auto& row = rows_[selected_];
		if (song_ == currentSong && trackStillExists(row.track)) {
			details_->song_ = currentSong;
			details_->category_track_ = row.track;
			details_->category_ = row.group;
			details_->category_title_ = std::move(row.text);
			return details_;
		}
		song_ = currentSong;
		refresh();
	}
	// SoundEditor uses this pointer sentinel to keep the current menu open.
	return NO_NAVIGATION; // NOLINT(cppcoreguidelines-pro-type-cstyle-cast)
}

bool LearnList::allowsLearnMode() {
	return soundEditor.getCurrentMenuItem() == this && !rows_.empty();
}

void LearnList::unlearnAction() {
	if (!allowsLearnMode()) {
		return;
	}
	auto& row = rows_[selected_];
	int group = details_ != nullptr ? row.group : category_;
	Output* track = details_ != nullptr ? row.track : category_track_;
	if (song_ == currentSong && trackStillExists(track)) {
		Mappings{.remove = details_ != nullptr ? -1 : selected_,
		         .selected_mapping = row.mapping,
		         .clear_group = details_ != nullptr}
		    .collect(group, track);
		view.setKnobIndicatorLevels();
	}
	if (details_ != nullptr) {
		song_ = currentSong;
	}
	refresh();
}

std::string_view LearnList::getTitle() const {
	return details_ != nullptr ? MenuItem::getTitle() : std::string_view(category_title_);
}

void LearnList::endSession() {
	deluge::vector<LearnListRow>().swap(rows_);
	MenuItem::endSession();
}
} // namespace deluge::gui::menu_item::midi
