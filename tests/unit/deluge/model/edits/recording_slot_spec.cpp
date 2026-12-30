#include "model/edits/recording.h"
#include "model/edits/write_recorder.h"
#include "project/capture_stores.h"
#include "project/lane_write_scope.h"
#include "project/recorder.h"
#include "project/song.h"
#include "support/matchers/contract_matchers.h"

#include <cppspec.hpp>

import std;
import deluge.project.transaction;

using deluge::edits::ParamStoresShield;
using deluge::edits::PastShields;
using deluge::edits::recording;
using deluge::edits::recording_open;
using deluge::edits::recording_past_shields;
using deluge::edits::RecordInto;
using deluge::edits::RecordNothing;
using deluge::project::ClipParamRecords;
using deluge::project::LaneWrite;
using deluge::project::LaneWriteScope;
using deluge::project::OutputRecords;
using deluge::project::Transaction;
using deluge::test::matchers::calling;

namespace {

constexpr uint32_t kOutput = 1;

/// @return Whether the open transaction is given to an output write under a scope of @p kind.
bool given_under(LaneWrite kind) {
	deluge::project::Song song;
	Transaction tx{song};
	const RecordInto into{tx};
	const LaneWriteScope scope{kind};
	return recording<OutputRecords>() == &tx;
}

bool g_on_render = false;
bool on_render() {
	return g_on_render;
}

} // namespace

// clang-format off
describe recording_slot("the interaction tier's open transaction, as the engine's writers find it", ${
	it("gives each store the open transaction", _ {
		expect(given_under(LaneWrite::Edit)).to_be_true();
	});

	it("gives a recording's commit the open transaction", _ {
		expect(given_under(LaneWrite::RecordingCommit)).to_be_true();
	});

	it("gives none under a load, a fresh record, an undo, a runtime write or an unrecorded one", _ {
		const std::array kinds{LaneWrite::Load, LaneWrite::Fresh, LaneWrite::Undo, LaneWrite::Runtime, LaneWrite::Unrecorded};
		std::vector<bool> given;
		for (const LaneWrite kind : kinds) {
			given.push_back(given_under(kind));
		}
		expect(given).to_equal(std::vector<bool>(kinds.size(), false));
	});

	it("gives a shielded store none", _ {
		deluge::project::Song song;
		Transaction tx{song};
		const RecordInto into{tx};
		const ParamStoresShield shield{song};
		const LaneWriteScope edit{LaneWrite::Edit};
		expect(recording<ClipParamRecords>()).to_be_null();
	});

	it("gives a store its shield leaves the open transaction", _ {
		deluge::project::Song song;
		Transaction tx{song};
		const RecordInto into{tx};
		const ParamStoresShield shield{song};
		const LaneWriteScope edit{LaneWrite::Edit};
		expect(recording<OutputRecords>()).to_equal(&tx);
	});

	it("gives the transaction past the shields when asked", _ {
		deluge::project::Song song;
		Transaction tx{song};
		const RecordInto into{tx};
		const ParamStoresShield shield{song};
		const RecordNothing nothing{song};
		const LaneWriteScope edit{LaneWrite::Edit};
		expect(recording_past_shields()).to_equal(&tx);
	});

	it("gives a store lifted past the shields the open transaction", _ {
		deluge::project::Song song;
		Transaction tx{song};
		const RecordInto into{tx};
		const ParamStoresShield shield{song};
		const RecordNothing nothing{song};
		const PastShields<ClipParamRecords> lifted;
		const LaneWriteScope edit{LaneWrite::Edit};
		expect(recording<ClipParamRecords>()).to_equal(&tx);
	});

	it("gives every store none under RecordNothing", _ {
		deluge::project::Song song;
		Transaction tx{song};
		const RecordInto into{tx};
		const RecordNothing nothing{song};
		const LaneWriteScope edit{LaneWrite::Edit};
		expect(recording<OutputRecords>()).to_be_null();
	});

	it("restores the outer transaction after a nested one", _ {
		deluge::project::Song song;
		Transaction outer{song};
		const RecordInto into{outer};
		{
			Transaction inner{song};
			const RecordInto nested = RecordInto::nested(inner);
		}
		const LaneWriteScope edit{LaneWrite::Edit};
		expect(recording<OutputRecords>()).to_equal(&outer);
	});

	it("notes nothing of a render-tier write while a transaction is open", _ {
		deluge::project::Song song;
		Transaction tx{song};
		const RecordInto into{tx};
		const LaneWriteScope edit{LaneWrite::Edit};
		g_on_render = true;
		deluge::project::set_render_tier_query(on_render);
		Transaction* const given = recording<OutputRecords>();
		song.output_structure.write(kOutput, deluge::edits::sink<OutputRecords>(song))->identity.write().name = "a";
		g_on_render = false;
		deluge::project::set_render_tier_query(nullptr);
		expect(given).to_equal(nullptr);
		expect(tx.empty()).to_be_true();
	});

	it("refuses a shield of another model inside a transaction", _ {
		deluge::project::Song song;
		deluge::project::Song other;
		Transaction tx{song};
		const RecordInto into{tx};
		to_violate_contract(expect(calling([&] { const ParamStoresShield shield{other}; })), "RcMd");
	});

	it("refuses a record-nothing scope of another model inside a transaction", _ {
		deluge::project::Song song;
		deluge::project::Song other;
		Transaction tx{song};
		const RecordInto into{tx};
		to_violate_contract(expect(calling([&] { const RecordNothing nothing{other}; })), "RcMd");
	});

	it("notes a write into the open transaction", _ {
		deluge::project::Song song;
		Transaction tx{song};
		const RecordInto into{tx};
		const LaneWriteScope edit{LaneWrite::Edit};
		song.output_structure.write(kOutput, deluge::edits::sink<OutputRecords>(song))->identity.write().name = "a";
		expect(tx.pairs().of<OutputRecords>().size()).to_equal(1UZ);
	});

	it("counts a shielded write as no unheld edit", _ {
		deluge::project::Song song;
		const ParamStoresShield shield{song};
		deluge::project::reset_unheld_record_edits();
		const LaneWriteScope edit{LaneWrite::Edit};
		(void)song.clip_params.write(kOutput, deluge::edits::sink<ClipParamRecords>(song));
		expect(deluge::project::unheld_record_edits()).to_equal(0U);
	});

	it("notes nothing of a write outside a recorded scope under a transaction", _ {
		deluge::project::Song song;
		Transaction tx{song};
		const RecordInto into{tx};
		const LaneWriteScope unrecorded{LaneWrite::Unrecorded};
		song.output_structure.write(kOutput, deluge::edits::sink<OutputRecords>(song))->identity.write().name = "a";
		expect(tx.empty()).to_be_true();
	});

	it("counts an edit's write with no transaction open as an unheld edit", _ {
		deluge::project::Song song;
		deluge::project::reset_unheld_record_edits();
		const LaneWriteScope edit{LaneWrite::Edit};
		song.output_structure.write(kOutput, deluge::edits::sink<OutputRecords>(song))->identity.write().name = "a";
		expect(deluge::project::unheld_record_edits()).to_equal(1U);
	});

	it("is open under a RecordInto", _ {
		deluge::project::Song song;
		Transaction tx{song};
		const RecordInto into{tx};
		expect(recording_open()).to_be_true();
	});

	it("is open under a RecordNothing", _ {
		const deluge::project::Song song;
		const RecordNothing nothing{song};
		expect(recording_open()).to_be_true();
	});

	it("is not open under a shield alone", _ {
		const deluge::project::Song song;
		const ParamStoresShield shield{song};
		expect(recording_open()).to_be_false();
	});
});
// clang-format on

CPPSPEC_SPEC(recording_slot)
