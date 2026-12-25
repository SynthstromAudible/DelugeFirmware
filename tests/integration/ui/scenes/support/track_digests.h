#pragma once
/// @file
/// @brief A track's own state and a song's clip rows as text, to compare a song before a replace, after it, after its
/// undo and after its redo.

#include "definitions_cxx.hpp"
#include "model/clip/clip.h"
#include "model/clip/instrument_clip.h"
#include "model/drum/drum.h"
#include "model/instrument/instrument.h"
#include "model/note/note.h"
#include "model/note/note_row.h"
#include "model/output.h"
#include "model/song/output_pool.h"
#include "model/song/song.h"
#include "project/doc_output.h"
#include "project/topology/ids.h"

#include <cstdint>
#include <format>
#include <string>

namespace deluge::ui::scenes::spec {

/// @return The output @p id names, listed or parked; null for none.
inline Output* output_anywhere(Song& song, uint32_t id) {
	if (Output* listed = song.outputForId(id); listed != nullptr) {
		return listed;
	}
	return song.live.parked.find(project::TrackId{id});
}

/// @return The engine fields of the output @p id names that are the track's rather than its instrument's (colour,
///         default velocity, arranger mute, solo and arm, Track Link, MIDI input), with its name; "none" when there
///         is no such output.
inline std::string track_state_digest(Song& song, uint32_t id) {
	Output* output = output_anywhere(song, id);
	if (output == nullptr) {
		return "none";
	}
	const bool linked = output->doc() != nullptr ? output->doc()->track_link : output->trackLinkPending;
	std::string text = std::format("{} colour={} muted={} solo={} armed={} link={}", output->name, output->colour,
	                               output->mutedInArrangementMode, output->soloingInArrangementMode,
	                               output->armedForRecording, linked);
	if (output->type != OutputType::AUDIO) {
		const auto& instrument = static_cast<const Instrument&>(*output);
		text += std::format(" velocity={} input={}/{}", instrument.defaultVelocity, instrument.midiInput.channelOrZone,
		                    instrument.midiInput.noteOrCC);
	}
	return text;
}

/// @return Each clip of @p song's two lists, in order: its id, its output's id and type, and for an instrument clip
///         each row's y or drum name with its notes' positions and lengths.
inline std::string clip_rows_digest(Song& song) {
	std::string text;
	const auto append = [&](Clip& clip) {
		text += std::format("clip {} on {}:{}", clip.id(), clip.output != nullptr ? clip.output->id().value_or(0) : 0,
		                    clip.output != nullptr ? static_cast<int>(clip.output->type) : -1);
		if (clip.type == ClipType::INSTRUMENT) {
			for (const NoteRow& row : static_cast<InstrumentClip&>(clip).noteRows) {
				text += row.drum != nullptr ? std::format(" [{}", row.drum->name()) : std::format(" [y{}", row.y());
				for (const Note& note : row.notes()) {
					text += std::format(" {}+{}", note.pos, note.length);
				}
				text += "]";
			}
		}
		text += "\n";
	};
	for (Clip* clip : song.live.clips.session_clips) {
		append(*clip);
	}
	for (Clip* clip : song.live.clips.arrangement_only_clips) {
		append(*clip);
	}
	return text;
}

} // namespace deluge::ui::scenes::spec
