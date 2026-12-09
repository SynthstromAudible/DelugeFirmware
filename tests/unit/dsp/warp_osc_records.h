/*
 * Copyright © 2026 Synthstrom Audible Limited
 *
 * This file is part of The Synthstrom Audible Deluge Firmware.
 *
 * The Synthstrom Audible Deluge Firmware is free software: you can redistribute it and/or modify it under the
 * terms of the GNU General Public License as published by the Free Software Foundation,
 * either version 3 of the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY;
 * without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along with this program.
 * If not, see <https://www.gnu.org/licenses/>.
 */

#pragma once

// warp_osc_spec's pinned digests: fp::warp::Osc's outputs, recorded 2026-11-29 with the mipmapped band sizes (2048
// >> floor(b/2), at least 512); "decimated" re-recorded 2026-11-29 for warp::Decimator, the 4-coefficient allpass
// half-band that replaced the 47-tap FIR. The super_ entries, recorded 2026-11-30, pin SUPER: each shape, three
// copies, beside FM linear, hard sync, FM phase and fold, and beside feedback. The wavetable_ entries, recorded
// 2026-12-01, pin Shape::WAVETABLE at 2x on the spec's synthetic 64-frame table (seed 41) at position 0.35: alone,
// beside FM phase and beside hard sync. The wavetable2d_ entries, recorded 2026-12-01, pin Shape::WAVETABLE_2D on the
// same table at position 0.35: at 45° and 90° at 1x, at 45° beside FM linear at wet 0.5 (the dry blend's own wrap
// events) and FM phase with feedback (the fused read), and at 45° beside FM phase at 2x. A change here is a change in
// what the oscillator renders. The super_ entries, pinned 2026-12-04, take their block values over lanes
// (dsp::reciprocal, dsp::rsqrt, the angle by a multiply), an ulp or two from the exact division's gains: their outputs
// within 2.9e-7 of the peak of the exact gains' (−131 dB or less), beside fold 3.1e-5 (−90 dB, the folder's gain);
// super_feedback's FM phase feedback, at an index of about 12 radians, multiplies a 1-ulp difference about tenfold a
// sample (chaotic, as such feedback is), so it is a different noise from its 9th sample.

#include <array>
#include <cstdint>

namespace warp_records {

struct Record {
	const char* name;
	uint32_t digest;
};

inline constexpr std::array kOscDigests{
    Record{"mode1_x1", 0x339b9216U},
    Record{"mode1_x2", 0x5ea85abaU},
    Record{"mode2_x1", 0x4b6268f7U},
    Record{"mode2_x2", 0x8030f356U},
    Record{"mode3_x1", 0x7079ed37U},
    Record{"mode3_x2", 0x8551ec25U},
    Record{"mode4_x1", 0xfd9304c9U},
    Record{"mode4_x2", 0x9807ee87U},
    Record{"mode5_x1", 0xbe600124U},
    Record{"mode5_x2", 0x3fd1fd16U},
    Record{"mode6_x1", 0xfdd2f61aU},
    Record{"mode6_x2", 0x48c2a378U},
    Record{"mode7_x1", 0x7d770c23U},
    Record{"mode7_x2", 0xb62fb581U},
    Record{"mode8_x1", 0x7a1ca8dcU},
    Record{"mode8_x2", 0xe508c444U},
    Record{"mode9_x1", 0x3860dee6U},
    Record{"mode9_x2", 0x69be285bU},
    Record{"mode10_x1", 0x770c31c5U},
    Record{"mode10_x2", 0x93a8b1c5U},
    Record{"mode11_x1", 0xf5a31f1cU},
    Record{"mode11_x2", 0x183becf0U},
    Record{"pm_then_squeeze", 0x9614cdd3U},
    Record{"squeeze_then_pm", 0x2470d11eU},
    Record{"fold_then_drive", 0x66a3e6a4U},
    Record{"feedback", 0x98153c5bU},
    Record{"shape0", 0x0763a64fU},
    Record{"shape1", 0xf608caa9U},
    Record{"shape2", 0xad7b72b4U},
    Record{"shape3", 0x780a97beU},
    Record{"decimated", 0x3316e49cU},
    Record{"super_shape0", 0xf28f9a4bU},
    Record{"super_shape1", 0x734df889U},
    Record{"super_shape2", 0x5a0883beU},
    Record{"super_shape3", 0x687a0565U},
    Record{"super_count3", 0xce8eeedcU},
    Record{"super_mode1", 0x7322ead9U},
    Record{"super_mode3", 0x4a76486cU},
    Record{"super_mode2", 0x4b3127c3U},
    Record{"super_mode10", 0x86f9abc5U},
    Record{"super_feedback", 0xa68349c9U},
    Record{"wavetable_x2", 0x693ba4afU},
    Record{"wavetable_pm", 0x7e08fc3dU},
    Record{"wavetable_sync", 0x20f13786U},
    Record{"wavetable2d_a45", 0xe418a166U},
    Record{"wavetable2d_a90", 0xed646b13U},
    Record{"wavetable2d_fmlin_wet", 0x1dff357cU},
    Record{"wavetable2d_feedback", 0xcc8d60daU},
    Record{"wavetable_scan", 0x94ea7dc5U},
    Record{"wavetable2d_scan", 0x93c5506dU},
    Record{"super_wavetable", 0xc8c852caU},
    Record{"super_wavetable2d", 0xbc7a42c8U},
    Record{"wavetable2d_pm", 0x6833a1cdU},
};

} // namespace warp_records
