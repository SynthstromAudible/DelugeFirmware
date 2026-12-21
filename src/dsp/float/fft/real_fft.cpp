/*
 * Derived from Ne10's float32 FFT kernels (modules/dsp/NE10_fft_float32.neonintrinsic.c and
 * NE10_rfft_float32.neonintrinsic.c), under its licence:
 *
 *   Copyright 2013-16 ARM Limited and Contributors.
 *   All rights reserved.
 *
 *   Redistribution and use in source and binary forms, with or without
 *   modification, are permitted provided that the following conditions are met:
 *     * Redistributions of source code must retain the above copyright
 *       notice, this list of conditions and the following disclaimer.
 *     * Redistributions in binary form must reproduce the above copyright
 *       notice, this list of conditions and the following disclaimer in the
 *       documentation and/or other materials provided with the distribution.
 *     * Neither the name of ARM Limited nor the
 *       names of its contributors may be used to endorse or promote products
 *       derived from this software without specific prior written permission.
 *
 *   THIS SOFTWARE IS PROVIDED BY ARM LIMITED AND CONTRIBUTORS "AS IS" AND
 *   ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE IMPLIED
 *   WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE
 *   DISCLAIMED. IN NO EVENT SHALL ARM LIMITED AND CONTRIBUTORS BE LIABLE FOR ANY
 *   DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES
 *   (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES;
 *   LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND
 *   ON ANY THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT
 *   (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE OF THIS
 *   SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
 */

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

#include "dsp/float/fft/real_fft.h"
#include "dsp/core/sample.h"
#include "dsp/float/fft/complex.h"
#include "dsp/float/fft/radix.h"
#include "dsp/float/fft/twiddles.h"
import std.compat;
import deluge.base.contract;

namespace deluge::dsp::fp::fft {

RealFft::RealFft(const Twiddles& twiddles, std::span<Complex> scratch) : twiddles_{twiddles}, scratch_{scratch} {
	// Under the switch, not only inside audit: evaluated, the shift lets the compiler assume a magnitude below 32.
	if constexpr (deluge::contract::kAudit) {
		deluge::contract::audit(scratch.size() >= std::size_t{1} << twiddles.magnitude);
	}
}

void RealFft::forward(std::span<const f32> in, std::span<Complex> out) const {
	const int32_t ncfft = twiddles_.complex_length();
	deluge::contract::audit(twiddles_.magnitude >= kMinMagnitude);
	deluge::contract::audit(in.size() >= static_cast<std::size_t>(2 * ncfft));
	deluge::contract::audit(out.size() >= static_cast<std::size_t>(ncfft + 1));
	// The kernels read the samples as (r, i) pairs: the even samples are the half-length transform's real parts.
	const auto* samples = reinterpret_cast<const Complex*>(in.data());
	Complex* transformed = scratch_.data();
	Complex* buffer = scratch_.data() + ncfft;
	detail::complex_forward(transformed, samples, twiddles_, buffer);
	detail::split_forward(out.data(), transformed, twiddles_.super.data(), ncfft);
}

void RealFft::inverse(std::span<const Complex> in, std::span<f32> out) const {
	const int32_t ncfft = twiddles_.complex_length();
	deluge::contract::audit(twiddles_.magnitude >= kMinMagnitude);
	deluge::contract::audit(in.size() >= static_cast<std::size_t>(ncfft + 1));
	deluge::contract::audit(out.size() >= static_cast<std::size_t>(2 * ncfft));
	Complex* split = scratch_.data();
	Complex* buffer = scratch_.data() + ncfft;
	detail::split_inverse(split, in.data(), twiddles_.super.data(), ncfft);
	detail::complex_inverse(reinterpret_cast<Complex*>(out.data()), split, twiddles_, buffer);
}

} // namespace deluge::dsp::fp::fft
