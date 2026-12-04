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

#include <cstdint>

/// @file
/// @brief The float kernels' output digests (FNV-1a over the output bits), per fusion policy: the unfused record
/// holds on the x86 host and on the A9 under qemu; the fused record on the x86 host built with -mfma.
// Re-pinned 2026-12-04 (F1c-2): the float SVF's coefficients (and the modal bank's, which shares its tan) moved to
// detail::fast_tan_pi and dsp::reciprocal: each coefficient within 8 ulps of the double path's; the SVF's low-pass
// output over noise, 7 cutoffs × 5 Qs, within 9.7e-5 of the double coefficients' at a peak of 9.8 (1e-5 relative,
// about −100 dB). The records below that moved: kSvfLowPass, kSvfNotch, kSvfHighPass, kSvfLowHighLp, kSvfLowHighHp,
// kModalBankLeft, kModalBankRight and the voice slice's.
namespace records {
#if defined(__ARM_FEATURE_FMA) || defined(__FMA__)
inline constexpr uint32_t kOnePoleLowPass = 1000713743U;
inline constexpr uint32_t kOnePoleHighPass = 1062954013U;
inline constexpr uint32_t kSmootherLinear = 2508712197U;
inline constexpr uint32_t kSmootherExponential = 539644771U;
inline constexpr uint32_t kSvfLowPass = 3003083457U;
inline constexpr uint32_t kSvfNotch = 1315717876U;
inline constexpr uint32_t kSvfHighPass = 1567773475U;
inline constexpr uint32_t kBlepSaw = 262873454U;
inline constexpr uint32_t kBlepPulse = 2717416499U;
inline constexpr uint32_t kTableSaw = 2822991350U;
inline constexpr uint32_t kEnvAdsr = 2130379127U;
inline constexpr uint32_t kEnvFourSegment = 4279399166U;
inline constexpr uint32_t kEnvAr = 2359575186U;
inline constexpr uint32_t kBlepVoice = 600283463U;
inline constexpr uint32_t kTableVoice = 3958599119U;
inline constexpr uint32_t kLadderLp24Clean = 1272964085U;
inline constexpr uint32_t kLadderLp24Drive = 3868079174U;
inline constexpr uint32_t kLadderMorphHpBp = 3217917105U;
inline constexpr uint32_t kDrift = 1483320438U;
inline constexpr uint32_t kLadderVoice = 3430332930U;
inline constexpr uint32_t kDcBlocker = 1193558184U;
inline constexpr uint32_t kModalBankLeft = 2729616950U;
inline constexpr uint32_t kModalBankRight = 2401637965U;
inline constexpr uint32_t kStringPlainOut = 4211168302U;
inline constexpr uint32_t kStringPlainAux = 1174632373U;
inline constexpr uint32_t kStringDispersionOut = 955143871U;
inline constexpr uint32_t kStringDispersionAux = 3367148387U;
inline constexpr uint32_t kEventSaw = 2337230428U;
inline constexpr uint32_t kEventSlope = 76890553U;
inline constexpr uint32_t kEventShape = 1184397525U;
inline constexpr uint32_t kEventShapeSync = 3916009522U;
inline constexpr uint32_t kEventPhase = 1940199922U;
inline constexpr uint32_t kEventPhaseSync = 2113807515U;
inline constexpr uint32_t kEventSawNotch = 2502728548U;
inline constexpr uint32_t kFmPair = 1241492752U;
inline constexpr uint32_t kSinePm = 3402559266U;
inline constexpr uint32_t kQuadratureX = 3978738573U;
inline constexpr uint32_t kQuadratureY = 3562381432U;
inline constexpr uint32_t kHarmonicBank = 3899908859U;
inline constexpr uint32_t kHarmonicStride4 = 2229453350U;
inline constexpr uint32_t kGrainlet = 1046168848U;
inline constexpr uint32_t kZOscillator = 1039900415U;
inline constexpr uint32_t kTableShaper = 2964557234U;
inline constexpr uint32_t kFolder = 613081542U;
inline constexpr uint32_t kTerrain = 1430595853U;
inline constexpr uint32_t kSvfLowHighLp = 2163596783U;
inline constexpr uint32_t kSvfLowHighHp = 442628853U;
inline constexpr uint32_t kVactrolPing = 593721901U;
inline constexpr uint32_t kLowPassGate = 3998356945U;
inline constexpr uint32_t kDecay = 3682140325U;
inline constexpr uint32_t kGrainEnvelope = 1095037407U;
inline constexpr uint32_t kFeedbackComb = 765875713U;
inline constexpr uint32_t kSaturatingLoop = 817880527U;
inline constexpr uint32_t kBore = 1272700319U;
inline constexpr uint32_t kTzfmSine = 3634163156U;
inline constexpr uint32_t kTzfmSaw = 201461784U;
inline constexpr uint32_t kRandomSlope = 197741927U;
inline constexpr uint32_t kChamberlinLow = 975497386U;
inline constexpr uint32_t kChamberlinBand = 724946284U;
inline constexpr uint32_t kChamberlinHigh = 232895359U;
inline constexpr uint32_t kFolderParabolic = 943318479U;
inline constexpr uint32_t kBitCrush = 3532208491U;
inline constexpr uint32_t kClipDrive = 2860624253U;
#else
inline constexpr uint32_t kBlepSaw = 262873454U;
inline constexpr uint32_t kBlepPulse = 2717416499U;
inline constexpr uint32_t kTableSaw = 4193643377U;
inline constexpr uint32_t kEnvAdsr = 2130379127U;
inline constexpr uint32_t kEnvFourSegment = 4279399166U;
inline constexpr uint32_t kEnvAr = 2359575186U;
inline constexpr uint32_t kBlepVoice = 4268572439U;
inline constexpr uint32_t kTableVoice = 4220379624U;
inline constexpr uint32_t kLadderLp24Clean = 1959320587U;
inline constexpr uint32_t kLadderLp24Drive = 616290635U;
inline constexpr uint32_t kLadderMorphHpBp = 1346162305U;
inline constexpr uint32_t kDrift = 3068312955U;
inline constexpr uint32_t kLadderVoice = 2340504413U;
inline constexpr uint32_t kOnePoleLowPass = 1000713743U;
inline constexpr uint32_t kOnePoleHighPass = 1062954013U;
inline constexpr uint32_t kSmootherLinear = 1153755580U;
inline constexpr uint32_t kSmootherExponential = 3365775788U;
inline constexpr uint32_t kSvfLowPass = 857356867U;
inline constexpr uint32_t kSvfNotch = 3338462520U;
inline constexpr uint32_t kSvfHighPass = 4274204595U;
inline constexpr uint32_t kDcBlocker = 1193558184U;
inline constexpr uint32_t kModalBankLeft = 4173573929U;
inline constexpr uint32_t kModalBankRight = 1957520218U;
inline constexpr uint32_t kStringPlainOut = 3331087273U;
inline constexpr uint32_t kStringPlainAux = 1946486405U;
inline constexpr uint32_t kStringDispersionOut = 1340362486U;
inline constexpr uint32_t kStringDispersionAux = 3748211219U;
inline constexpr uint32_t kEventSaw = 2337230428U;
inline constexpr uint32_t kEventSlope = 76890553U;
inline constexpr uint32_t kEventShape = 1184397525U;
inline constexpr uint32_t kEventShapeSync = 3916009522U;
inline constexpr uint32_t kEventPhase = 1940199922U;
inline constexpr uint32_t kEventPhaseSync = 2113807515U;
inline constexpr uint32_t kEventSawNotch = 2502728548U;
inline constexpr uint32_t kFmPair = 2274431153U;
inline constexpr uint32_t kSinePm = 1153181093U;
inline constexpr uint32_t kQuadratureX = 3978738573U;
inline constexpr uint32_t kQuadratureY = 3562381432U;
inline constexpr uint32_t kHarmonicBank = 1330469585U;
inline constexpr uint32_t kHarmonicStride4 = 1959455349U;
inline constexpr uint32_t kGrainlet = 1323798810U;
inline constexpr uint32_t kZOscillator = 1772067090U;
inline constexpr uint32_t kTableShaper = 2964557234U;
inline constexpr uint32_t kFolder = 613081542U;
inline constexpr uint32_t kTerrain = 2689139002U;
inline constexpr uint32_t kSvfLowHighLp = 2916790556U;
inline constexpr uint32_t kSvfLowHighHp = 1011486373U;
inline constexpr uint32_t kVactrolPing = 593721901U;
inline constexpr uint32_t kLowPassGate = 3998356945U;
inline constexpr uint32_t kDecay = 3682140325U;
inline constexpr uint32_t kGrainEnvelope = 1184696986U;
inline constexpr uint32_t kFeedbackComb = 765875713U;
inline constexpr uint32_t kSaturatingLoop = 817880527U;
inline constexpr uint32_t kBore = 1272700319U;
inline constexpr uint32_t kTzfmSine = 523416640U;
inline constexpr uint32_t kTzfmSaw = 3167218178U;
inline constexpr uint32_t kRandomSlope = 197741927U;
inline constexpr uint32_t kChamberlinLow = 975497386U;
inline constexpr uint32_t kChamberlinBand = 724946284U;
inline constexpr uint32_t kChamberlinHigh = 232895359U;
inline constexpr uint32_t kFolderParabolic = 943318479U;
inline constexpr uint32_t kBitCrush = 3532208491U;
inline constexpr uint32_t kClipDrive = 2860624253U;
#endif
/// The PolyBLEP saw's aliased energy (the 0.39 fs bin of a 0.09 fs saw) over its fundamental's: measured (4.4e-4),
/// rounded up to one significant digit.
inline constexpr float kBlepAliasBound = 5e-4f;
} // namespace records
