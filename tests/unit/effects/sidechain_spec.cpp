#include "dsp/core/fixed_point_names.h"
#include "effects/sidechain.h"

#include "dsp/core/control.h"
#include "dsp/fixed/dynamics/duck_envelope.h"
#include "dsp/fixed/dynamics/duck_gain.h"
#include "effects/state.h"
#include "plugin/types/sync.h"
#include "util/lookuptables/lookuptables.h"

#include <cstdint>
#include <vector>

#include <cppspec.hpp>

using deluge::dsp::Q;
using namespace deluge::effects;
using deluge::dsp::Control;
using deluge::dsp::fixed::DuckEnvelope;
using deluge::plugin::SyncLevel;

namespace {

/// attackRateTable[20] << 2: 222 samples unsynced.
constexpr int32_t kAttack = 37640;
/// releaseRateTable[10] << 3: 2279 samples unsynced.
constexpr int32_t kRelease = 3680;
/// Two tick inverses, a faster tempo and a slower one.
constexpr uint32_t kFastInverse = 6492772;
constexpr uint32_t kSlowInverse = 2597109;
constexpr Q<31> kHit = Q<31>::from_raw(0x60000000);
/// The straightest release shape.
constexpr deluge::dsp::Q<31> kStraightShape = deluge::dsp::Q<31>::min();
/// A late hit's age that lands it in the release at the eighth level and the fast inverse, where the shape bends the
/// level: the attack lasts 575 samples there.
constexpr uint32_t kReleaseAge = 1000;

/// The resolved {attack, release} at each inverse, at the eighth level (the attack shifted right by 3) and at the
/// 1/256 level (the attack shifted left by 2).
const std::vector<int32_t> kFastEighth{14566, 1424};
const std::vector<int32_t> kFastTwoFiftySixth{466132, 45573};
const std::vector<int32_t> kSlowEighth{5826, 569};
const std::vector<int32_t> kSlowTwoFiftySixth{186452, 18229};

/// One hit, then 50 blocks of 128 at the eighth level and the fast inverse.
const std::vector<int32_t> kSyncedRender{
    -91475906,   -260876546,  -574626050,  -1155640322, -1609082976, -1605972528, -1601241852, -1594900560, -1586958264,
    -1577424576, -1566267432, -1553499648, -1539094500, -1523029536, -1505361384, -1485960720, -1464926916, -1442248200,
    -1417850808, -1391737920, -1363947984, -1334459592, -1303231020, -1270288944, -1235584140, -1199187096, -1161045360,
    -1121174880, -1079581968, -1036290024, -991339536,  -944749584,  -896528520,  -846787320,  -795541740,  -742929408,
    -689030136,  -634000680,  -578005200,  -521231280,  -463954128,  -406465920,  -349125000,  -292360128,  -236702592,
    -182747544,  -131240796,  -83034720,   -39150384,   -788184};
/// A late hit 300 samples ago at the same settings (in its attack), then four blocks of 128.
const std::vector<int32_t> kSyncedLate{-735523898, -1453628270, -1609082976, -1605972528};

/// The largest tick inverse at which the longest attack and release, synced at the whole level, resolve to 0.
constexpr uint32_t kZeroRateInverse = (uint32_t{1} << 19) - 1;
/// The first block of 128 after a hit at kAttack and kRelease, unsynced.
constexpr Q<31> kUnsyncedFirstBlock = Q<31>::from_raw(-420429314);
/// The attack's level at its start, less kOneQ31, Q31: two LSBs under no duck, from the curve's rounding.
constexpr Q<31> kAttackStart = Q<31>::from_raw(-2);

SidechainState state(SyncLevel level, int32_t attack = kAttack) {
	return {.attack = attack, .release = kRelease, .sync_level = level};
}

std::vector<int32_t> attack_and_release(const DuckEnvelope::Settings& settings) {
	return {settings.attack, settings.release};
}

/// Three blocks of 128 at @p shape, a hit kReleaseAge samples ago, three more at @p shape: through a Sidechain.
std::vector<int32_t> late_hit_between_blocks(Q<31> shape) {
	const SidechainState synced = state(SyncLevel::Eighth);
	Sidechain sidechain;
	std::vector<int32_t> out;
	for (int i = 0; i < 3; i++) {
		out.push_back(sidechain.render(128, shape, synced, kFastInverse).raw());
	}
	sidechain.register_hit_retrospectively(kHit, kReleaseAge, synced, kFastInverse);
	for (int i = 0; i < 3; i++) {
		out.push_back(sidechain.render(128, shape, synced, kFastInverse).raw());
	}
	return out;
}

} // namespace

// clang-format off
describe sidechain("an owner's sidechain on the DSP library duck envelope", ${
	it("passes the attack and release through unsynced, whatever the tempo", _ {
		const DuckEnvelope::Settings settings = Sidechain::settings(state(SyncLevel::None), kFastInverse, deluge::dsp::Q<31>{});
		expect(settings.attack).to_equal(kAttack);
		expect(settings.release).to_equal(kRelease);
		expect(settings.instant_attack).to_be_false();
		expect(attack_and_release(Sidechain::settings(state(SyncLevel::None), kSlowInverse, deluge::dsp::Q<31>{})))
		    .to_equal(std::vector<int32_t>{kAttack, kRelease});
	});

	it("follows the tempo synced, the attack shifted right at the eighth level", _ {
		expect(attack_and_release(Sidechain::settings(state(SyncLevel::Eighth), kFastInverse, deluge::dsp::Q<31>{}))).to_equal(kFastEighth);
		expect(attack_and_release(Sidechain::settings(state(SyncLevel::Eighth), kSlowInverse, deluge::dsp::Q<31>{}))).to_equal(kSlowEighth);
	});

	it("follows the tempo synced, the attack shifted left at the 1/256 level", _ {
		expect(attack_and_release(Sidechain::settings(state(SyncLevel::TwoHundredFiftySixth), kFastInverse, deluge::dsp::Q<31>{})))
		    .to_equal(kFastTwoFiftySixth);
		expect(attack_and_release(Sidechain::settings(state(SyncLevel::TwoHundredFiftySixth), kSlowInverse, deluge::dsp::Q<31>{})))
		    .to_equal(kSlowTwoFiftySixth);
	});

	it("skips the attack exactly at the attack param's minimum", _ {
		expect(Sidechain::kInstantAttack).to_equal(attackRateTable[0] << 2);
		expect(Sidechain::settings(state(SyncLevel::None, Sidechain::kInstantAttack), kFastInverse, deluge::dsp::Q<31>{}).instant_attack)
		    .to_be_true();
		expect(Sidechain::settings(state(SyncLevel::Eighth, Sidechain::kInstantAttack), kFastInverse, deluge::dsp::Q<31>{}).instant_attack)
		    .to_be_true();
		expect(Sidechain::settings(state(SyncLevel::None, Sidechain::kInstantAttack + 1), kFastInverse, deluge::dsp::Q<31>{})
		           .instant_attack)
		    .to_be_false();
		expect(Sidechain::settings(state(SyncLevel::None, Sidechain::kInstantAttack - 1), kFastInverse, deluge::dsp::Q<31>{})
		           .instant_attack)
		    .to_be_false();
	});

	it("passes the shape through to the duck's settings", _ {
		expect(Sidechain::settings(state(SyncLevel::None), kFastInverse, kStraightShape).shape.raw()).to_equal(kStraightShape.raw());
		expect(Sidechain::settings(state(SyncLevel::Eighth), kFastInverse, deluge::dsp::q<31>(0.5)).shape.raw()).to_equal(0x40000000);
	});

	it("renders a synced duck exactly", _ {
		Sidechain sidechain;
		sidechain.register_hit(kHit);
		std::vector<int32_t> out;
		for (int i = 0; i < 50; i++) {
			out.push_back(sidechain.render(128, deluge::dsp::Q<31>{}, state(SyncLevel::Eighth), kFastInverse).raw());
		}
		expect(out).to_equal(kSyncedRender);
	});

	it("render returns the duck as Q31", _ {
		Sidechain sidechain;
		sidechain.register_hit(kHit);
		const Q<31> duck = sidechain.render(128, Q<31>{}, state(SyncLevel::Eighth), kFastInverse);
		expect(duck).to_equal(Q<31>::from_raw(kSyncedRender.front()));
	});

	it("renders as the duck envelope does at the same settings", _ {
		const SidechainState synced = state(SyncLevel::TwoHundredFiftySixth);
		Sidechain sidechain;
		Control<DuckEnvelope> duck;
		sidechain.register_hit(kHit);
		duck.on<&DuckEnvelope::hit>(kHit);
		std::vector<int32_t> through_sidechain;
		std::vector<int32_t> through_duck;
		for (int i = 0; i < 20; i++) {
			through_sidechain.push_back(sidechain.render(16, deluge::dsp::q<31>(0.5), synced, kSlowInverse).raw());
			duck.configure(Sidechain::settings(synced, kSlowInverse, deluge::dsp::q<31>(0.5)));
			through_duck.push_back(duck.advance(16).raw());
		}
		expect(through_sidechain).to_equal(through_duck);
		expect(through_sidechain.front()).not_().to_equal(0);
	});

	it("renders a late hit between blocks as the duck envelope does, each block at the shape it renders at", _ {
		const SidechainState synced = state(SyncLevel::Eighth);
		Control<DuckEnvelope> duck;
		std::vector<int32_t> through_duck;
		for (int i = 0; i < 3; i++) {
			duck.configure(Sidechain::settings(synced, kFastInverse, kStraightShape));
			through_duck.push_back(duck.advance(128).raw());
		}
		duck.on<&DuckEnvelope::hit_at>(kHit, kReleaseAge);
		for (int i = 0; i < 3; i++) {
			duck.configure(Sidechain::settings(synced, kFastInverse, kStraightShape));
			through_duck.push_back(duck.advance(128).raw());
		}

		const std::vector<int32_t> straight = late_hit_between_blocks(kStraightShape);
		expect(straight).to_equal(through_duck);
		// The late hit lands in the release, where the shape bends the level, so the rendered shape shows.
		expect(straight).not_().to_equal(late_hit_between_blocks(deluge::dsp::Q<31>{}));
	});

	it("reduces the longest synced attack and release to zero at the whole level and a slow enough tempo", _ {
		// The longest attack (attackRateTable[50] << 2) and release (releaseRateTable[50] << 3) are both 256, which
		// the whole level resolves to the tick inverse >> 19: a zero rate from a configured sidechain.
		const SidechainState longest{.attack = attackRateTable[50] << 2,
		                             .release = releaseRateTable[50] << 3,
		                             .sync_level = SyncLevel::Whole};
		expect(attack_and_release(Sidechain::settings(longest, kZeroRateInverse, deluge::dsp::Q<31>{})))
		    .to_equal(std::vector<int32_t>{0, 0});
		expect(attack_and_release(Sidechain::settings(longest, kZeroRateInverse + 1, deluge::dsp::Q<31>{})))
		    .to_equal(std::vector<int32_t>{1, 1});
	});

	it("holds a hit at a zero attack at its attack's start, and places a late hit there without dividing", _ {
		// A song file's attack of 0 reads as 0: the attack never ends, so the duck stays at its start, where the
		// level is two LSBs under no duck.
		const SidechainState zero_attack = state(SyncLevel::None, 0);
		Sidechain sidechain;
		sidechain.register_hit(kHit);
		std::vector<int32_t> out;
		for (int i = 0; i < 8; i++) {
			out.push_back(sidechain.render(128, deluge::dsp::Q<31>{}, zero_attack, kFastInverse).raw());
		}
		expect(out).to_equal(std::vector<int32_t>(8, kAttackStart.raw()));
		// Still in the attack, at its start: with a rate again, the next block is a fresh hit's first.
		expect(sidechain.render(128, deluge::dsp::Q<31>{}, state(SyncLevel::None), kFastInverse)).to_equal(kUnsyncedFirstBlock);

		Sidechain late;
		late.register_hit_retrospectively(kHit, kReleaseAge, zero_attack, kFastInverse);
		std::vector<int32_t> late_out;
		for (int i = 0; i < 4; i++) {
			late_out.push_back(late.render(128, deluge::dsp::Q<31>{}, zero_attack, kFastInverse).raw());
		}
		expect(late_out).to_equal(std::vector<int32_t>(4, kAttackStart.raw()));
		expect(late.render(128, deluge::dsp::Q<31>{}, state(SyncLevel::None), kFastInverse)).to_equal(kUnsyncedFirstBlock);
	});

	it("places a late hit at the synced rates", _ {
		Sidechain sidechain;
		sidechain.register_hit_retrospectively(kHit, 300, state(SyncLevel::Eighth), kFastInverse);
		std::vector<int32_t> out;
		for (int i = 0; i < 4; i++) {
			out.push_back(sidechain.render(128, deluge::dsp::Q<31>{}, state(SyncLevel::Eighth), kFastInverse).raw());
		}
		expect(out).to_equal(kSyncedLate);
	});

	it("gives the duck as a level: the block's pending hit, the envelope's advance and the gain", _ {
		using deluge::dsp::fixed::DuckScale;
		using deluge::dsp::fixed::duck_gain;
		for (const SyncLevel level : {SyncLevel::None, SyncLevel::Eighth}) {
			const SidechainState s = state(level);
			Sidechain by_level;
			Sidechain by_hand;
			for (uint32_t block = 0; block < 50; block++) {
				const Q<31> hit = block == 3 || block == 20 ? kHit : Q<31>{};
				if (hit != Q<31>{}) {
					by_hand.register_hit(hit);
				}
				const Q<31> duck = by_hand.render(128, kStraightShape, s, kFastInverse);
				const DuckBlock b{.frames = 128,
				                  .hit = hit,
				                  .shape = kStraightShape,
				                  .depth = deluge::dsp::Q<29>::from_raw(0x20000000),
				                  .state = s,
				                  .tick_inverse = kFastInverse};
				if (block % 2 == 0) {
					expect(by_level.level<DuckScale::CLIP>(b)).to_equal(duck_gain<DuckScale::CLIP>(duck, deluge::dsp::Q<29>::from_raw(0x20000000)));
				}
				else {
					expect(by_level.level<DuckScale::REVERB_RETURN>(b))
					    .to_equal(duck_gain<DuckScale::REVERB_RETURN>(duck, deluge::dsp::Q<29>::from_raw(0x20000000)));
				}
			}
		}
	});
});
// clang-format on

CPPSPEC_SPEC(sidechain)
