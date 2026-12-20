#pragma once
/// @brief Legacy-transcription oracles for the pad_leds.cpp tweens; the parity net's ground truth.
///
/// Every function below is a line-by-line transcription of the routine named in its comment, taken
/// from `src/deluge/hid/led/pad_leds.cpp`. They exist so `ui/gfx/grid/tween.cpp` can be written
/// idiomatically (runtime `PadGrid` dimensions, hoisted invariants, helpers factored out) while
/// still being byte-compared against the legacy arithmetic it claims parity with. Deliberately NOT
/// written in terms of the toolkit: fixed 8x18 `Color` arrays indexed `image[y][x]`, the legacy
/// variable names, the legacy control flow, and local copies of the fixed-point helpers.
///
/// Occupancy stays a real input here -- `renderExplodeAnimation` and
/// `renderInstrumentClipCollapseAnimation` take the `occupancyMaskStore` legacy reads, so the
/// byte-compares can falsify the port's optional `OccupancyMask` rather than assuming it. Specs
/// that exercise the port's *default* (empty mask, "non-black is occupied") pass the oracle a mask
/// derived the same way; the spec that exercises a black-but-occupied pad passes a mask that
/// differs from the colours, which is exactly the case the substitution gets wrong.
///
/// The one substitution the `PadGrid` shape still forces, applied identically here and in the port:
/// `renderZoomedSquare`'s `(*(uint32_t*)&inputImageRow[xSource * 3]) & 16777215` black test becomes
/// `r | g | b` (legacy has no occupancy plane for the zoom source images either).
///
/// One blind spot, deliberate and unavoidable: the zoom oracle reads the same lookup tables and helpers as the port
/// (`base/small_tables.h`'s `kExpTableSmall`, `interpolate_table`, `sine_at`), because a spec that links the leaf
/// library cannot pull the legacy util headers in. A transcription error in those tables would therefore be
/// invisible to the byte-compares below; `kSineSmall` is pinned by `dsp_tables_spec`'s fingerprint, and
/// `kExpTableSmall` was checked against the legacy lookup table by eye, entry for entry.
#include "base/small_tables.h"
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <limits>

import deluge.base.bits;
import deluge.ui.gfx.color;

namespace legacy {

// definitions_cxx.hpp
constexpr int32_t kDisplayWidth = 16;
constexpr int32_t kDisplayWidthMagnitude = 4;
constexpr int32_t kSideBarWidth = 2;
constexpr int32_t kDisplayHeight = 8;
constexpr int32_t kTotalWidth = kDisplayWidth + kSideBarWidth;

using Image = deluge::ui::gfx::Color[kDisplayHeight][kTotalWidth];
using OccupancyMask = uint8_t[kDisplayHeight][kTotalWidth];

/// @brief Transcription of util/const_functions.h's `rshift_round`: shift right with
///        round-to-nearest, matching the legacy fixed-point rounding convention.
/// @param value  Value to shift.
/// @param rshift Shift amount (must be >= 1).
/// @return `value` rounded to the nearest multiple of 2^rshift, then shifted right by `rshift`.
inline uint32_t rshift_round(uint32_t value, uint32_t rshift) {
	return (value + (1 << (rshift - 1))) >> rshift;
}

/// @brief Transcription of util/functions.h's `drawSquare` -- verbatim, `occupancyFromWhichColourCame`
///        included: blends `squareColour` into `square` at `intensity`/65536 coverage, weighted
///        against how much of `*occupancyMask`'s existing coverage the new draw can still displace.
/// @param squareColour                 Colour being drawn.
/// @param intensity                    Coverage of the new draw, on a 0..65536 scale.
/// @param square                       Pixel colour already there.
/// @param occupancyMask                In/out: existing coverage (0..64), updated by the blend.
/// @param occupancyFromWhichColourCame Unused; kept because the legacy signature carried it.
/// @return The blended pixel colour.
inline deluge::ui::gfx::Color drawSquare(const deluge::ui::gfx::Color& squareColour, int32_t intensity,
                                         const deluge::ui::gfx::Color& square, uint8_t* occupancyMask,
                                         int32_t occupancyFromWhichColourCame) {
	(void)occupancyFromWhichColourCame;
	int32_t modifiedIntensity = intensity;
	int32_t colourRemainingAmount = 65536;
	int32_t maxOldOccupancy = (65536 - modifiedIntensity) >> 10;
	if (*occupancyMask > maxOldOccupancy) {
		colourRemainingAmount = (maxOldOccupancy << 16) / *occupancyMask;
	}
	int32_t newOccupancyMaskValue =
	    static_cast<int32_t>(rshift_round(static_cast<uint32_t>(*occupancyMask * colourRemainingAmount), 16))
	    + static_cast<int32_t>(rshift_round(static_cast<uint32_t>(modifiedIntensity), 10));
	*occupancyMask = static_cast<uint8_t>(std::min<int32_t>(64, newOccupancyMaskValue));
	return deluge::ui::gfx::Color::blend2(square, squareColour, static_cast<uint32_t>(colourRemainingAmount),
	                                      static_cast<uint32_t>(modifiedIntensity));
}

/// @brief Whether `c` is not pure black.
/// @param c Colour to test.
/// @return True if any channel of `c` is non-zero.
inline bool anythingHere(const deluge::ui::gfx::Color& c) {
	return (c.r | c.g | c.b) != 0;
}

// -------------------------------------------------------------------------------------------
/// @brief Transcription of `renderExplodeAnimation` (pad_leds.cpp).
///
/// `imageStore` here is the legacy 10-row store: row 0 is the off-screen row above the display,
/// rows 1..8 are the display, row 9 the off-screen row below (session_view.cpp). The tween's
/// single-`PadGrid` source has no such margin, so the two margin rows are always black --
/// transcribed anyway, so the loop bounds stay legacy's.
/// @param imageStore                 Source pixels, legacy's 10-row margin-included store.
/// @param occupancyMaskStore         Source occupancy, same shape as `imageStore`.
/// @param explodedness               0 == imploded (at rest), 65536 == fully exploded.
/// @param explodeAnimationXStartBig  Explosion origin X, Q16.16.
/// @param explodeAnimationXWidthBig  Explosion width, Q16.16.
/// @param explodeAnimationYOriginBig Explosion origin Y, Q16.16.
/// @param image                      Out: the rendered frame (8x18, no margin).
inline void renderExplodeAnimation(const deluge::ui::gfx::Color imageStore[kDisplayHeight + 2][kTotalWidth],
                                   const uint8_t occupancyMaskStore[kDisplayHeight + 2][kTotalWidth],
                                   int32_t explodedness, int32_t explodeAnimationXStartBig,
                                   int32_t explodeAnimationXWidthBig, int32_t explodeAnimationYOriginBig, Image image) {
	std::memset(image, 0, sizeof(deluge::ui::gfx::Color) * kDisplayHeight * kTotalWidth);
	OccupancyMask occupancyMask;
	std::memset(occupancyMask, 0, sizeof(occupancyMask));

	int32_t xDestArray[kDisplayWidth];
	uint16_t xIntensityArray[kDisplayWidth][2];
	std::memset(xIntensityArray, 0, sizeof(xIntensityArray));

	int32_t xStart = 0;
	int32_t xEnd = kDisplayWidth;

	for (int32_t xSource = 0; xSource < kDisplayWidth; xSource++) {
		int32_t xSourceBig = xSource << 16;
		int32_t xOriginBig = explodeAnimationXStartBig
		                     + static_cast<int32_t>((static_cast<int64_t>(explodeAnimationXWidthBig) * xSourceBig)
		                                            >> (kDisplayWidthMagnitude + 16));
		xOriginBig &= ~static_cast<int32_t>(65535);

		int32_t xSourceBigRelativeToOrigin = xSourceBig - xOriginBig;
		int32_t xDestBig =
		    xOriginBig + static_cast<int32_t>((static_cast<int64_t>(xSourceBigRelativeToOrigin) * explodedness) >> 16);

		xDestArray[xSource] = xDestBig >> 16;

		if (xDestArray[xSource] < -1) {
			xStart = xSource + 1;
			continue;
		}
		else if (xDestArray[xSource] >= kDisplayWidth) {
			xEnd = xSource;
			break;
		}
		xIntensityArray[xSource][1] = static_cast<uint16_t>(xDestBig);
		xIntensityArray[xSource][0] = static_cast<uint16_t>(65535 - xIntensityArray[xSource][1]);
	}

	for (int32_t ySource = -1; ySource < kDisplayHeight + 1; ySource++) {
		int32_t ySourceBig = ySource << 16;
		int32_t ySourceBigRelativeToOrigin = ySourceBig - explodeAnimationYOriginBig;
		int32_t yDestBig =
		    explodeAnimationYOriginBig
		    + static_cast<int32_t>((static_cast<int64_t>(ySourceBigRelativeToOrigin) * explodedness) >> 16);
		int32_t yDest = yDestBig >> 16;

		uint32_t yIntensity[2];
		yIntensity[1] = static_cast<uint32_t>(yDestBig & 65535);
		yIntensity[0] = 65535 - yIntensity[1];

		for (int32_t xSource = xStart; xSource < xEnd; xSource++) {
			if (occupancyMaskStore[ySource + 1][xSource]) {
				for (int32_t xOffset = 0; xOffset < 2; xOffset++) {
					int32_t xNow = xDestArray[xSource] + xOffset;
					if (xNow < 0) {
						continue;
					}
					if (xNow >= kDisplayWidth) {
						break;
					}
					for (int32_t yOffset = 0; yOffset < 2; yOffset++) {
						int32_t yNow = yDest + yOffset;
						if (yNow < 0) {
							continue;
						}
						if (yNow >= kDisplayHeight) {
							break;
						}
						uint32_t intensityNow = (yIntensity[yOffset] * xIntensityArray[xSource][xOffset]) >> 16;
						image[yNow][xNow] =
						    drawSquare(imageStore[ySource + 1][xSource], static_cast<int32_t>(intensityNow),
							           image[yNow][xNow], &occupancyMask[yNow][xNow], 64);
					}
				}
			}
		}
	}
}

// -------------------------------------------------------------------------------------------
/// @brief Transcription of `renderInstrumentClipCollapseAnimation` (pad_leds.cpp), reduced to the
///        part that does not read a global.
///
/// The greyed-out region past the clip length, the triplet columns, the expanding mute column and
/// the keyboard sidebar morph all depend on `currentSong` / `instrumentClipView` / the UI mode, so
/// `transitioning` is false here and those branches are skipped -- exactly the shape the toolkit
/// core exposes.
///
/// `image` arrives pre-filled with the destination frame instead of legacy's `memset` + Session
/// pads; `occupancyMask` is 64 wherever it is lit, as legacy sets it.
/// @param imageStore           Source pixels for the rows in transit.
/// @param occupancyMaskStore   Source occupancy, same shape as `imageStore`.
/// @param destinationOccupied  Occupancy of the pre-filled destination frame already in `image`.
/// @param animatedRowGoingFrom Per animated row, its source row index.
/// @param animatedRowGoingTo   Per animated row, its destination row index.
/// @param numAnimatedRows      How many entries of the `animatedRowGoing*` arrays are valid.
/// @param progress             Expandedness, 0..65536 (collapsing callers pass `65536 - t`).
/// @param image                In/out: pre-filled with the destination frame; rows in transit are
///                             blended in over it.
inline void renderInstrumentClipCollapseAnimation(const deluge::ui::gfx::Color imageStore[kDisplayHeight][kTotalWidth],
                                                  const uint8_t occupancyMaskStore[kDisplayHeight][kTotalWidth],
                                                  const uint8_t destinationOccupied[kDisplayHeight][kTotalWidth],
                                                  const int16_t animatedRowGoingFrom[kDisplayHeight],
                                                  const int16_t animatedRowGoingTo[kDisplayHeight],
                                                  int32_t numAnimatedRows, int32_t progress, Image image) {
	OccupancyMask occupancyMask;
	for (int32_t y = 0; y < kDisplayHeight; y++) {
		for (int32_t x = 0; x < kTotalWidth; x++) {
			occupancyMask[y][x] = destinationOccupied[y][x] ? 64 : 0;
		}
	}

	uint16_t intensity1Array[kDisplayHeight];
	uint16_t intensity2Array[kDisplayHeight];
	int8_t newRowPosition1Array[kDisplayHeight];

	for (int32_t i = 0; i < numAnimatedRows; i++) {
		int32_t newRowPosition =
		    static_cast<int32_t>(animatedRowGoingFrom[i]) * 65536
		    + (static_cast<int32_t>(animatedRowGoingTo[i]) - animatedRowGoingFrom[i]) * (65536 - progress);
		newRowPosition1Array[i] = static_cast<int8_t>(newRowPosition >> 16);
		intensity2Array[i] = static_cast<uint16_t>(newRowPosition);
		intensity1Array[i] = static_cast<uint16_t>(65535 - intensity2Array[i]);
	}

	for (int32_t col = 0; col < kTotalWidth; col++) {
		for (int32_t i = 0; i < numAnimatedRows; i++) {
			if (!occupancyMaskStore[i][col]) {
				continue;
			}
			deluge::ui::gfx::Color squareColours = imageStore[i][col];
			int32_t intensity1 = intensity1Array[i];
			int32_t intensity2 = intensity2Array[i];

			if (newRowPosition1Array[i] >= 0 && newRowPosition1Array[i] < kDisplayHeight) {
				image[newRowPosition1Array[i]][col] =
				    drawSquare(squareColours, intensity1, image[newRowPosition1Array[i]][col],
					           &occupancyMask[newRowPosition1Array[i]][col], occupancyMaskStore[i][col]);
			}
			if (newRowPosition1Array[i] >= -1 && newRowPosition1Array[i] < kDisplayHeight - 1) {
				image[newRowPosition1Array[i] + 1][col] =
				    drawSquare(squareColours, intensity2, image[newRowPosition1Array[i] + 1][col],
					           &occupancyMask[newRowPosition1Array[i] + 1][col], occupancyMaskStore[i][col]);
			}
		}
	}
}

// -------------------------------------------------------------------------------------------
/// @brief Transcription of `renderZoomedSquare` (pad_leds.cpp): accumulate one source row's
///        contribution to one output square into `output`.
/// @param outputSquareStartOnSourceImage Left edge of the output square, mapped onto the source
///                                       image, Q16.16.
/// @param outputSquareEndOnSourceImage   Right edge of the output square, mapped onto the source
///                                       image, Q16.16.
/// @param sourceImageTimesBiggerThanNormal Source-to-native scale factor, Q16.16.
/// @param sourceImageFade                Fade weight for this source image, 0..65535.
/// @param output                         In/out: accumulated {r, g, b} weighted sum.
/// @param inputImageRow                  The source row to sample.
/// @param inputImageWidth                Number of columns in `inputImageRow`.
/// @param drawingAnything                Out: set true if any sampled source pixel was non-black.
inline void renderZoomedSquare(int32_t outputSquareStartOnSourceImage, int32_t outputSquareEndOnSourceImage,
                               uint32_t sourceImageTimesBiggerThanNormal, uint32_t sourceImageFade, uint32_t* output,
                               const deluge::ui::gfx::Color* inputImageRow, int32_t inputImageWidth,
                               bool* drawingAnything) {
	int32_t outImageStartSquareLeftEdge =
	    static_cast<int32_t>(static_cast<uint32_t>(outputSquareStartOnSourceImage) & ~static_cast<uint32_t>(65535));
	for (int32_t sourceSquareLeftEdge = std::max<int32_t>(0, outImageStartSquareLeftEdge); true;
	     sourceSquareLeftEdge += 65536) {
		if (sourceSquareLeftEdge >= outputSquareEndOnSourceImage) {
			break;
		}
		int32_t xSource = sourceSquareLeftEdge >> 16;
		if (xSource >= inputImageWidth) {
			break;
		}
		if (!anythingHere(inputImageRow[xSource])) {
			continue;
		}
		*drawingAnything = true;

		int32_t sourceSquareRightEdge = sourceSquareLeftEdge + 65536;
		uint32_t intensity = static_cast<uint32_t>(std::min(sourceSquareRightEdge, outputSquareEndOnSourceImage)
		                                           - std::max(sourceSquareLeftEdge, outputSquareStartOnSourceImage));
		intensity = static_cast<uint32_t>(
		    (static_cast<uint64_t>(intensity) * sourceImageFade * sourceImageTimesBiggerThanNormal) >> 32);

		output[0] += static_cast<uint32_t>(inputImageRow[xSource].r) * intensity;
		output[1] += static_cast<uint32_t>(inputImageRow[xSource].g) * intensity;
		output[2] += static_cast<uint32_t>(inputImageRow[xSource].b) * intensity;
	}
}

/// @brief Transcription of `renderZoomWithProgress` (pad_leds.cpp), with `zoomPinSquareInner`/
///        `zoomPinSquareOuter` left as the single `zoomPinSquare` array the two legacy `#define`s
///        alias them to, and `transitionTakingPlaceOnRow[]` all true.
///
/// Only main columns are written; `image`'s sidebar is whatever the caller left in it.
/// @param inImageTimesBiggerThanNative Scale of the inner (more-zoomed-in) image relative to native.
/// @param inImageFadeAmount            Fade weight of the inner image, 0..65535.
/// @param zoomMagnitude                Zoom step size in powers of two.
/// @param innerImage                   The more-zoomed-in frame.
/// @param outerImage                   The less-zoomed-in frame.
/// @param zoomPinSquare                On-screen anchor both images are pinned to, Q16.16.
/// @param image                        Out: the rendered frame; only the main columns are written.
inline void renderZoomWithProgress(int32_t inImageTimesBiggerThanNative, uint32_t inImageFadeAmount,
                                   int8_t zoomMagnitude,
                                   const deluge::ui::gfx::Color innerImage[kDisplayHeight][kTotalWidth],
                                   const deluge::ui::gfx::Color outerImage[kDisplayHeight][kTotalWidth],
                                   int32_t zoomPinSquare, Image image) {
	uint32_t outImageTimesBiggerThanNative = static_cast<uint32_t>(inImageTimesBiggerThanNative) << zoomMagnitude;
	uint32_t inImageTimesSmallerThanNative = 4294967295u / static_cast<uint32_t>(inImageTimesBiggerThanNative);
	uint32_t outImageTimesSmallerThanNative = 4294967295u / outImageTimesBiggerThanNative;

	const int32_t innerImageLeftEdge = 0;
	const int32_t innerImageRightEdge = kDisplayWidth;
	const int32_t outerImageRightEdge = kDisplayWidth;

	int32_t outputSquareStartOnInImage[kDisplayWidth];
	int32_t outputSquareEndOnInImage[kDisplayWidth];
	int32_t outputSquareStartOnOutImage[kDisplayWidth];
	int32_t outputSquareEndOnOutImage[kDisplayWidth];
	uint16_t inImageFadePerCol[kDisplayWidth];

	for (int32_t yDisplay = 0; yDisplay < kDisplayHeight; yDisplay++) {
		if (yDisplay == 0) { // legacy: recompute only when zoomPinSquare[y] changes; it never does
			int32_t inImagePos0Onscreen = zoomPinSquare - (zoomPinSquare >> 8) * (inImageTimesBiggerThanNative >> 8);
			int32_t inImageLeftEdgeOnscreen = inImagePos0Onscreen + inImageTimesBiggerThanNative * innerImageLeftEdge;
			int32_t inImageRightEdgeOnscreen = inImagePos0Onscreen + inImageTimesBiggerThanNative * innerImageRightEdge;

			for (int32_t xDisplay = 0; xDisplay < kDisplayWidth; xDisplay++) {
				int32_t outputSquareLeftEdge = xDisplay * 65536;
				int32_t outputSquareRightEdge = outputSquareLeftEdge + 65536;

				int32_t inImageOverlap = std::min(outputSquareRightEdge, inImageRightEdgeOnscreen)
				                         - std::max(outputSquareLeftEdge, inImageLeftEdgeOnscreen);
				if (inImageOverlap < 0) {
					inImageOverlap = 0;
				}
				inImageFadePerCol[xDisplay] =
				    static_cast<uint16_t>((static_cast<uint32_t>(inImageOverlap) * inImageFadeAmount) >> 16);

				int32_t outputSquareLeftEdgePositionRelativeToPinSquare = zoomPinSquare - outputSquareLeftEdge;

				int32_t outputSquareLeftEdgePositionOnInImageRelativeToPinSquare =
				    static_cast<int32_t>((static_cast<int64_t>(outputSquareLeftEdgePositionRelativeToPinSquare)
				                          * inImageTimesSmallerThanNative)
				                         >> 16);
				int32_t outputSquareLeftEdgePositionOnOutImageRelativeToPinSquare =
				    static_cast<int32_t>((static_cast<int64_t>(outputSquareLeftEdgePositionRelativeToPinSquare)
				                          * outImageTimesSmallerThanNative)
				                         >> 16);

				outputSquareStartOnOutImage[xDisplay] =
				    zoomPinSquare - outputSquareLeftEdgePositionOnOutImageRelativeToPinSquare;
				outputSquareStartOnInImage[xDisplay] =
				    zoomPinSquare - outputSquareLeftEdgePositionOnInImageRelativeToPinSquare;

				outputSquareEndOnInImage[xDisplay] =
				    outputSquareStartOnInImage[xDisplay] + static_cast<int32_t>(inImageTimesSmallerThanNative);
				outputSquareEndOnOutImage[xDisplay] =
				    outputSquareStartOnOutImage[xDisplay] + static_cast<int32_t>(outImageTimesSmallerThanNative);
			}
		}

		for (int32_t xDisplay = 0; xDisplay < kDisplayWidth; xDisplay++) {
			uint32_t outValue[3];
			std::memset(outValue, 0, sizeof(outValue));
			bool drawingAnything = false;

			if (inImageFadePerCol[xDisplay]) {
				renderZoomedSquare(outputSquareStartOnInImage[xDisplay], outputSquareEndOnInImage[xDisplay],
				                   static_cast<uint32_t>(inImageTimesBiggerThanNative), inImageFadePerCol[xDisplay],
				                   outValue, innerImage[yDisplay], innerImageRightEdge, &drawingAnything);
			}
			renderZoomedSquare(outputSquareStartOnOutImage[xDisplay], outputSquareEndOnOutImage[xDisplay],
			                   outImageTimesBiggerThanNative, 65535u - inImageFadePerCol[xDisplay], outValue,
			                   outerImage[yDisplay], outerImageRightEdge, &drawingAnything);

			if (drawingAnything) {
				for (int32_t colour = 0; colour < 3; colour++) {
					int32_t result = static_cast<int32_t>(rshift_round(outValue[colour], 16));
					image[yDisplay][xDisplay][static_cast<size_t>(colour)] =
					    static_cast<uint8_t>(std::min<int32_t>(std::numeric_limits<uint8_t>::max(), result));
				}
			}
			else {
				image[yDisplay][xDisplay] = deluge::ui::gfx::Color{0, 0, 0};
			}
		}
	}
}

/// @brief Transcription of `renderZoom` (pad_leds.cpp): the progress-to-scale/fade arithmetic
///        only; the UI-mode bookkeeping and the send-out at either end are the caller's.
/// @param innerImage         The more-zoomed-in frame.
/// @param outerImage         The less-zoomed-in frame.
/// @param zoomingIn          Whether `transitionProgress` runs towards `innerImage` (true) or away
///                           from it (false).
/// @param zoomMagnitude      Zoom step size in powers of two.
/// @param zoomPinSquare      On-screen anchor both images are pinned to, Q16.16.
/// @param transitionProgress Animation position, 0..65536.
/// @param image              Out: the rendered frame.
inline void renderZoom(const deluge::ui::gfx::Color innerImage[kDisplayHeight][kTotalWidth],
                       const deluge::ui::gfx::Color outerImage[kDisplayHeight][kTotalWidth], bool zoomingIn,
                       int8_t zoomMagnitude, int32_t zoomPinSquare, int32_t transitionProgress, Image image) {
	if (!zoomingIn) {
		transitionProgress = 65536 - transitionProgress;
	}

	uint32_t sineValue = static_cast<uint32_t>(
	    (deluge::base::sine_at(static_cast<uint32_t>(transitionProgress + 98304) & 131071, 17) >> 16) + 32768);

	int32_t powersOfTwo = (static_cast<int32_t>(transitionProgress >> 7) - 512) << zoomMagnitude;
	int32_t fine = powersOfTwo & 1023;
	int32_t coarse = powersOfTwo >> 10;

	int32_t inImageTimesBiggerThanNormal =
	    deluge::base::interpolate_table(static_cast<uint32_t>(fine), 10, deluge::base::kExpTableSmall.data());
	inImageTimesBiggerThanNormal = deluge::base::increase_magnitude(inImageTimesBiggerThanNormal, coarse - 14);

	renderZoomWithProgress(inImageTimesBiggerThanNormal, sineValue, zoomMagnitude, innerImage, outerImage,
	                       zoomPinSquare, image);
}

// -------------------------------------------------------------------------------------------
/// @brief Transcription of `smoothProgress` (pad_leds.cpp): smoothstep in Q16.
inline uint16_t smoothProgress(uint16_t progress) {
	uint32_t p = progress;
	uint32_t pSquared = (p * p) >> 16;
	uint32_t pCubed = (pSquared * p) >> 16;
	return static_cast<uint16_t>(std::min<uint32_t>((3 * pSquared) - (2 * pCubed), 65535));
}

/// @brief `colors::grey` (palette.cppm), which the collapses fill past a clip's end.
inline constexpr deluge::ui::gfx::Color kGrey = deluge::ui::gfx::Color::monochrome(7);

/// @brief The globals `renderInstrumentClipCollapseAnimation` reads during a clip expand or collapse.
struct ClipCollapseGlobals {
	int16_t animatedRowGoingFrom[12];
	int16_t animatedRowGoingTo[12];
	uint8_t numAnimatedRows;
	bool expanding; ///< `UI_MODE_INSTRUMENT_CLIP_EXPANDING`; else `UI_MODE_INSTRUMENT_CLIP_COLLAPSING`
	bool morphKeyboardSidebar;
	deluge::ui::gfx::Color clipMuteSquareColour;
	deluge::ui::gfx::Color clipSectionSquareColour;
	int32_t greyStart;      ///< `timeline.square_from_pos(clipLength - 1) + 1`
	bool squareDefined[16]; ///< `timeline.square_defined(col)`
};

/// @brief Transcription of `renderInstrumentClipCollapseAnimation(0, kTotalWidth, progress)` (pad_leds.cpp) in a
///        clip expand or collapse, every branch included: the UI mode is one of the two clip modes, so the note-row
///        arms never run.
inline void renderClipCollapseFull(const deluge::ui::gfx::Color imageStore[kDisplayHeight + 2][kTotalWidth],
                                   const uint8_t occupancyMaskStore[kDisplayHeight + 2][kTotalWidth],
                                   const ClipCollapseGlobals& g, int32_t progress, Image image) {
	using deluge::ui::gfx::Color;
	const int32_t xStart = 0;
	const int32_t xEndOverall = kTotalWidth;
	std::memset(image, 0, sizeof(Color) * kDisplayHeight * kTotalWidth);
	OccupancyMask occupancyMask;
	std::memset(occupancyMask, 0, sizeof(occupancyMask));

	uint16_t intensity1Array[12];
	uint16_t intensity2Array[12];
	int32_t newRowPositionArray[12];
	int8_t newRowPosition1Array[12];
	for (int32_t i = 0; i < g.numAnimatedRows; i++) {
		int32_t newRowPosition =
		    static_cast<int32_t>(g.animatedRowGoingFrom[i]) * 65536
		    + (static_cast<int32_t>(g.animatedRowGoingTo[i]) - g.animatedRowGoingFrom[i]) * (65536 - progress);
		newRowPositionArray[i] = newRowPosition;
		newRowPosition1Array[i] = static_cast<int8_t>(newRowPosition >> 16);
		intensity2Array[i] = static_cast<uint16_t>(newRowPosition);
		intensity1Array[i] = static_cast<uint16_t>(65535 - intensity2Array[i]);
	}

	bool expanding = g.expanding;
	bool transitioning = true;
	bool keyboardSidebarMorphing = g.morphKeyboardSidebar && transitioning;
	uint16_t clippedProgress = static_cast<uint16_t>(std::min<int32_t>(progress, 65535));
	uint16_t muteBlendProgress = expanding ? smoothProgress(clippedProgress) : clippedProgress;
	uint16_t keyboardSessionBlend =
	    keyboardSidebarMorphing ? smoothProgress(static_cast<uint16_t>(65535 - clippedProgress)) : 0;

	int32_t greyStart = g.greyStart;
	int32_t xEnd = std::min(kDisplayWidth, greyStart);

	int32_t greyTop =
	    g.animatedRowGoingTo[0] + 1 + (((kDisplayHeight - g.animatedRowGoingTo[0]) * progress + 32768) >> 16);
	int32_t greyBottom = g.animatedRowGoingTo[0] - (((g.animatedRowGoingTo[0]) * progress + 32768) >> 16);
	if (greyTop > kDisplayHeight) {
		greyTop = kDisplayHeight;
	}
	if (greyBottom < 0) {
		greyBottom = 0;
	}

	if (xEnd < kDisplayWidth) {
		if (xEnd < 0) {
			xEnd = 0;
		}
		for (int32_t yDisplay = greyBottom; yDisplay < greyTop; yDisplay++) {
			std::fill(&image[yDisplay][xEnd], &image[yDisplay][xEnd] + (kDisplayWidth - xEnd), kGrey);
		}
	}

	for (int32_t col = xStart; col < xEndOverall; col++) {
		if (col < kDisplayWidth) {
			if (col >= xEnd) {
				continue;
			}
			if (!g.squareDefined[col]) {
				for (int32_t yDisplay = greyBottom; yDisplay < greyTop; yDisplay++) {
					image[yDisplay][col] = kGrey;
				}
				continue;
			}
		}

		bool expandingMuteColumn = expanding && col == kDisplayWidth;
		bool keyboardSidebarColumn =
		    keyboardSidebarMorphing && col >= kDisplayWidth && col < kDisplayWidth + kSideBarWidth;

		if (expandingMuteColumn && g.animatedRowGoingTo[0] >= 0 && g.animatedRowGoingTo[0] < kDisplayHeight) {
			int32_t sessionMuteIntensity = 65535 - muteBlendProgress;
			image[g.animatedRowGoingTo[0]][col] =
			    drawSquare(g.clipMuteSquareColour, sessionMuteIntensity, image[g.animatedRowGoingTo[0]][col],
				           &occupancyMask[g.animatedRowGoingTo[0]][col], 64);
		}

		for (int32_t i = 0; i < g.numAnimatedRows; i++) {
			if (!occupancyMaskStore[i][col]) {
				continue;
			}
			Color squareColours = imageStore[i][col];
			int32_t intensity1 = intensity1Array[i];
			int32_t intensity2 = intensity2Array[i];

			if (transitioning) {
				if (keyboardSidebarColumn) {
					Color sessionColour = (col == kDisplayWidth) ? g.clipMuteSquareColour : g.clipSectionSquareColour;
					uint16_t sessionBlend = keyboardSessionBlend;
					if (g.animatedRowGoingTo[i] >= 0 && g.animatedRowGoingTo[i] < kDisplayHeight) {
						constexpr int32_t kKeyboardColourBlendDistance = 3 * 65536;
						int32_t distanceFromDestination =
						    newRowPositionArray[i] - (static_cast<int32_t>(g.animatedRowGoingTo[i]) * 65536);
						if (distanceFromDestination < 0) {
							distanceFromDestination = -distanceFromDestination;
						}
						uint16_t proximityBlend = 0;
						if (distanceFromDestination < kKeyboardColourBlendDistance) {
							uint32_t proximityProgress = static_cast<uint32_t>(
							    (static_cast<uint64_t>(kKeyboardColourBlendDistance - distanceFromDestination) * 65535)
							    / kKeyboardColourBlendDistance);
							proximityBlend =
							    smoothProgress(static_cast<uint16_t>(std::min<uint32_t>(proximityProgress, 65535)));
						}
						sessionBlend = std::min(sessionBlend, proximityBlend);
					}
					squareColours = Color::blend(sessionColour, squareColours, sessionBlend);
				}
				else if (col == kDisplayWidth + kSideBarWidth - 1) {
					intensity1 = static_cast<int32_t>(
					    (static_cast<uint32_t>(intensity1) * static_cast<uint32_t>(progress)) >> 16);
					intensity2 = static_cast<int32_t>(
					    (static_cast<uint32_t>(intensity2) * static_cast<uint32_t>(progress)) >> 16);
				}
				else if (col == kDisplayWidth) {
					if (expandingMuteColumn) {
						intensity1 =
						    static_cast<int32_t>((static_cast<uint32_t>(intensity1) * muteBlendProgress) >> 16);
						intensity2 =
						    static_cast<int32_t>((static_cast<uint32_t>(intensity2) * muteBlendProgress) >> 16);
					}
					squareColours = Color::blend(squareColours, g.clipMuteSquareColour, muteBlendProgress);
				}
			}

			if (newRowPosition1Array[i] >= 0 && newRowPosition1Array[i] < kDisplayHeight) {
				image[newRowPosition1Array[i]][col] =
				    drawSquare(squareColours, intensity1, image[newRowPosition1Array[i]][col],
					           &occupancyMask[newRowPosition1Array[i]][col], 64);
			}
			if (newRowPosition1Array[i] >= -1 && newRowPosition1Array[i] < kDisplayHeight - 1) {
				image[newRowPosition1Array[i] + 1][col] =
				    drawSquare(squareColours, intensity2, image[newRowPosition1Array[i] + 1][col],
					           &occupancyMask[newRowPosition1Array[i] + 1][col], 64);
			}
		}
	}
}

// -------------------------------------------------------------------------------------------
/// @brief One waveform column as `PeakRead` answers it, with `bar_of` and `single_row_brightness` already applied:
///        the waveform renderer's own reads, which `ui/views/waveform/peaks.h` holds and its specs pin.
struct WaveformColumn {
	bool peak;      ///< `read.column(x).peak()` has a value
	int32_t bottom; ///< `bar.bottom`
	int32_t top;    ///< `bar.top`
	int32_t singleSquareBrightness;
};

/// @brief The globals the waveform's collapse and explode read (`setupAudioClipCollapseOrExplodeAnimation`).
struct WaveformGlobals {
	WaveformColumn columns[kDisplayWidth];
	deluge::ui::gfx::Color audioClipColour;
	bool sampleReversed;
	int8_t collapseAnimationToWhichRow;
};

/// @brief Transcription of `WaveformRenderer::drawColBar` (waveform_renderer.cpp), always coloured: the clip's colour
///        reaches it as an `std::optional` that holds a value.
inline void drawColBar(int32_t xDisplay, int32_t min24, int32_t max24, Image thisImage, int32_t brightness,
                       deluge::ui::gfx::Color rgb) {
	int32_t yStart = std::max(static_cast<int32_t>(min24 >> 24), -(kDisplayHeight >> 1));
	int32_t yStop = std::min(static_cast<int32_t>(max24 >> 24) + 1, kDisplayHeight >> 1);
	for (int32_t y = yStart; y < yStop; y++) {
		int32_t colourAmount;
		if (y == (min24 >> 24)) {
			int32_t howMuchThisSquare = (min24 - (y << 24)) >> 16;
			colourAmount = brightness - ((howMuchThisSquare * brightness) >> 8);
		}
		else if (y < (max24 >> 24)) {
			colourAmount = brightness;
		}
		else {
			int32_t howMuchThisSquare = (max24 - (y << 24)) >> 16;
			colourAmount = ((howMuchThisSquare * brightness) >> 8);
		}
		int32_t valueHere = (colourAmount * colourAmount) >> 8;
		thisImage[y + (kDisplayHeight >> 1)][xDisplay] =
		    rgb.transform([valueHere](auto channel) { return (valueHere * channel) >> 8; });
	}
}

/// @brief Transcription of `WaveformRenderer::renderOneColForCollapseAnimationInterpolation`.
inline void renderOneColForCollapseAnimationInterpolation(const WaveformGlobals& g, int32_t xDisplayOutput,
                                                          int32_t min24, int32_t max24, int32_t singleSquareBrightness,
                                                          int32_t progress, Image thisImage) {
	int32_t minStart = (static_cast<int32_t>(g.collapseAnimationToWhichRow) - (kDisplayHeight >> 1)) << 24;
	int32_t maxStart = (static_cast<int32_t>(g.collapseAnimationToWhichRow) - (kDisplayHeight >> 1) + 1) << 24;
	int32_t minDistance = min24 - minStart;
	int32_t maxDistance = max24 - maxStart;
	int32_t brightnessDistance = 256 - singleSquareBrightness;
	int32_t minCurrent = minStart + static_cast<int32_t>((static_cast<int64_t>(minDistance) * progress) >> 16);
	int32_t maxCurrent = maxStart + static_cast<int32_t>((static_cast<int64_t>(maxDistance) * progress) >> 16);
	int32_t brightnessCurrent = singleSquareBrightness + ((brightnessDistance * progress) >> 16);
	drawColBar(xDisplayOutput, minCurrent, maxCurrent, thisImage, brightnessCurrent, g.audioClipColour);
}

/// @brief Transcription of `WaveformRenderer::renderOneColForCollapseAnimation`.
inline void renderOneColForCollapseAnimation(const WaveformGlobals& g, int32_t xDisplayWaveform, int32_t xDisplayOutput,
                                             int32_t progress, Image thisImage) {
	int32_t xDisplayData = xDisplayWaveform;
	if (g.sampleReversed) {
		xDisplayData = kDisplayWidth - 1 - xDisplayData;
	}
	const WaveformColumn& column = g.columns[xDisplayData];
	if (!column.peak) {
		return;
	}
	renderOneColForCollapseAnimationInterpolation(g, xDisplayOutput, column.bottom, column.top,
	                                              column.singleSquareBrightness, progress, thisImage);
}

/// @brief Transcription of `WaveformRenderer::renderOneColForCollapseAnimationZoomedOut`.
inline void renderOneColForCollapseAnimationZoomedOut(const WaveformGlobals& g, int32_t xDisplayWaveformLeftEdge,
                                                      int32_t xDisplayWaveformRightEdge, int32_t xDisplayOutput,
                                                      int32_t progress, Image thisImage) {
	int32_t xDisplayDataLeftEdge = xDisplayWaveformLeftEdge;
	int32_t xDisplayDataRightEdge = xDisplayWaveformRightEdge;
	if (g.sampleReversed) {
		xDisplayDataLeftEdge = kDisplayWidth - 1 - xDisplayWaveformRightEdge;
		xDisplayDataRightEdge = kDisplayWidth - 1 - xDisplayWaveformLeftEdge;
	}
	int32_t min24Total = 2147483647;
	int32_t max24Total = std::numeric_limits<int32_t>::min();
	int32_t singleSquareBrightnessTotal = 0;
	for (int32_t xDisplayDataNow = xDisplayDataLeftEdge; xDisplayDataNow <= xDisplayDataRightEdge; xDisplayDataNow++) {
		const WaveformColumn& column = g.columns[xDisplayDataNow];
		if (!column.peak) {
			return;
		}
		if (column.bottom < min24Total) {
			min24Total = column.bottom;
		}
		if (column.top > max24Total) {
			max24Total = column.top;
		}
		if (column.singleSquareBrightness > singleSquareBrightnessTotal) {
			singleSquareBrightnessTotal = column.singleSquareBrightness;
		}
	}
	renderOneColForCollapseAnimationInterpolation(g, xDisplayOutput, min24Total, max24Total,
	                                              singleSquareBrightnessTotal, progress, thisImage);
}

/// @brief Transcription of `PadLEDs::renderAudioClipCollapseAnimation` (pad_leds.cpp).
/// @param endSquareDisplay `divide_round_negative(clipLength - xScroll - 1, xZoom)`, the clip's last square.
inline void renderAudioClipCollapse(const WaveformGlobals& g, int32_t endSquareDisplay, int32_t progress, Image image) {
	std::memset(image, 0, sizeof(deluge::ui::gfx::Color) * kDisplayHeight * kTotalWidth);
	int32_t greyStart = endSquareDisplay + 1;
	int32_t xEnd = std::min(kDisplayWidth, greyStart);
	for (int32_t col = 0; col < xEnd; col++) {
		renderOneColForCollapseAnimation(g, col, col, progress, image);
	}
	if (xEnd < kDisplayWidth) {
		if (xEnd < 0) {
			xEnd = 0;
		}
		int32_t greyTop = g.collapseAnimationToWhichRow + 1
		                  + (((kDisplayHeight - g.collapseAnimationToWhichRow) * progress + 32768) >> 16);
		int32_t greyBottom =
		    g.collapseAnimationToWhichRow - (((g.collapseAnimationToWhichRow) * progress + 32768) >> 16);
		if (greyTop > kDisplayHeight) {
			greyTop = kDisplayHeight;
		}
		if (greyBottom < 0) {
			greyBottom = 0;
		}
		for (int32_t yDisplay = greyBottom; yDisplay < greyTop; yDisplay++) {
			std::fill(&image[yDisplay][xEnd], &image[yDisplay][xEnd] + (kDisplayWidth - xEnd), kGrey);
		}
	}
}

/// @brief Transcription of `PadLEDs::renderAudioClipExplodeAnimation` (pad_leds.cpp), its divide included.
inline void renderAudioClipExplode(const WaveformGlobals& g, int32_t explodedness, int32_t explodeAnimationXStartBig,
                                   int32_t explodeAnimationXWidthBig, Image image) {
	std::memset(image, 0, sizeof(deluge::ui::gfx::Color) * kDisplayHeight * kTotalWidth);
	int32_t startBigNow =
	    static_cast<int32_t>((static_cast<int64_t>(explodeAnimationXStartBig) * (65536 - explodedness)) >> 16);
	int32_t widthBigWhenExploded = (kDisplayWidth << 16);
	int32_t widthBigWhenNotExploded = explodeAnimationXWidthBig;
	int32_t difference = widthBigWhenExploded - widthBigWhenNotExploded;
	int32_t widthBigNow =
	    widthBigWhenNotExploded + static_cast<int32_t>((static_cast<int64_t>(difference) * explodedness) >> 16);
	int32_t inverseScale =
	    static_cast<int32_t>((static_cast<uint64_t>(widthBigWhenExploded) << 16) / static_cast<uint64_t>(widthBigNow));
	int32_t xSourceRightEdge = 0;
	for (int32_t xDestSquareRightEdge = 0; xDestSquareRightEdge <= kDisplayWidth; xDestSquareRightEdge++) {
		int32_t xSourceLeftEdge = xSourceRightEdge;
		int32_t xDestBig = xDestSquareRightEdge << 16;
		int32_t xDestBigRelativeToStart = xDestBig - startBigNow;
		int32_t xSourceBigRelativeToStartNow =
		    static_cast<int32_t>((static_cast<int64_t>(xDestBigRelativeToStart) * inverseScale) >> 16);
		int32_t xSourceBig = xSourceBigRelativeToStartNow;
		xSourceRightEdge = xSourceBig >> 16;
		if (!xDestSquareRightEdge) {
			continue;
		}
		if (xSourceRightEdge <= 0) {
			continue;
		}
		int32_t xSourceLeftEdgeLimited = std::max(xSourceLeftEdge, int32_t{0});
		int32_t xSourceRightEdgeLimited = std::min(xSourceRightEdge, kDisplayWidth - 1);
		if (xSourceLeftEdgeLimited > xSourceRightEdgeLimited) {
			continue;
		}
		int32_t xDest = xDestSquareRightEdge - 1;
		renderOneColForCollapseAnimationZoomedOut(g, xSourceLeftEdgeLimited, xSourceRightEdgeLimited, xDest,
		                                          explodedness, image);
		if (xSourceRightEdge >= kDisplayWidth) {
			break;
		}
	}
}

} // namespace legacy
