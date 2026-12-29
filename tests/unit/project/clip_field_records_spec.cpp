#include "project/capture_stores.h"
#include "project/captured_versions.h"
#include "project/doc_clip.h"
#include "project/doc_clip_fields.h"
#include "project/lane_write_scope.h"
#include "project/shared.h"
#include "project/song.h"
#include "project/topology/ids.h"
#include "project/unrecorded.h"

#include <cstdint>
#include <string>
#include <utility>

#include <cppspec.hpp>

import deluge.project.transaction;

using deluge::project::ClipFieldRecords;
using deluge::project::ClipId;
using deluge::project::DocClip;
using deluge::project::DocClipFields;
using deluge::project::LaneWrite;
using deluge::project::LaneWriteScope;
using deluge::project::Shared;

namespace {

constexpr uint32_t kClip = 7;

/// @return The clip kClip's record in @p song, named "a", made outside any transaction.
DocClip& clip_named_a(deluge::project::Song& song) {
	const LaneWriteScope fresh{LaneWrite::Fresh};
	DocClip& clip = song.getOrCreateDocClip({.clip_id = kClip});
	clip.fields.name = "a";
	return clip;
}

/// @return A version of @p fields with @p section.
Shared<DocClipFields> with_section(const DocClipFields& fields, uint8_t section) {
	DocClipFields copy = fields;
	copy.section = section;
	return Shared<DocClipFields>::make(std::move(copy));
}

} // namespace

// clang-format off
describe clip_field_records("a clip's fields as a captured record", ${
	it("reads a clip's fields as a copy that shares nothing with the live record", _ {
		deluge::project::Song song;
		DocClip& clip = clip_named_a(song);
		const Shared<DocClipFields> version = song.clip_fields_version(ClipId{kClip});
		expect(static_cast<bool>(version)).to_be_true();
		expect(*version).to_equal(clip.fields);
		{
			const LaneWriteScope fresh{LaneWrite::Fresh};
			song.write_clip_fields(ClipId{kClip}, deluge::project::kUnrecorded)->name = "b";
		}
		expect(version->name).to_equal(std::string{"a"});
	});

	it("puts a version back into the live record in place", _ {
		deluge::project::Song song;
		DocClip& clip = clip_named_a(song);
		const DocClipFields* const before = &clip.fields;
		{
			const LaneWriteScope undo{LaneWrite::Undo};
			ClipFieldRecords::restore(song, kClip, with_section(clip.fields, 3), {});
		}
		expect(clip.fields.section).to_equal(uint8_t{3});
		expect(&clip.fields).to_equal(before);
	});

	it("leaves a clip that is gone alone on restore", _ {
		deluge::project::Song song;
		DocClip& clip = clip_named_a(song);
		{
			const LaneWriteScope undo{LaneWrite::Undo};
			ClipFieldRecords::restore(song, 99, with_section(clip.fields, 3), {});
		}
		expect(clip.fields.section).to_equal(uint8_t{0});
		expect(song.resolveClip({.clip_id = 99})).to_be_null();
	});

	it("notes a clip's fields once per transaction, before its first write", _ {
		deluge::project::Song song;
		(void)clip_named_a(song);
		deluge::project::Transaction transaction{song};
		{
			const LaneWriteScope edit{LaneWrite::Edit};
			song.write_clip_fields(ClipId{kClip}, transaction)->name = "b";
			song.write_clip_fields(ClipId{kClip}, transaction)->colour_offset = 5;
		}
		const deluge::project::CapturedVersions got = transaction.take();
		const auto& pairs = got.of<ClipFieldRecords>();
		expect(pairs.size()).to_equal(1UZ);
		expect(std::pair{pairs[0].before->name, pairs[0].after->colour_offset})
		    .to_equal(std::pair{std::string{"a"}, int16_t{5}});
	});

	it("counts a write no transaction holds as an unheld record edit", _ {
		deluge::project::Song song;
		(void)clip_named_a(song);
		const uint32_t before = deluge::project::unheld_record_edits();
		{
			const LaneWriteScope edit{LaneWrite::Edit};
			song.write_clip_fields(ClipId{kClip}, deluge::project::kUnrecorded)->name = "b";
		}
		expect(deluge::project::unheld_record_edits()).to_equal(before + 1);
	});
});
// clang-format on

CPPSPEC_SPEC(clip_field_records)
