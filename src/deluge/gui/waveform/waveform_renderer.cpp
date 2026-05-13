/*
 * Copyright © 2018-2023 Synthstrom Audible Limited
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

#include "gui/waveform/waveform_renderer.h"
#include "definitions_cxx.hpp"
#include "gui/colour/colour.h"
#include "gui/waveform/waveform_peak_math.h"
#include "gui/waveform/waveform_render_data.h"
#include "io/debug/log.h"
#include "model/sample/sample.h"
#include "model/sample/sample_recorder.h"
#include "model/voice/voice_sample.h"
#include "processing/engines/audio_engine.h"
#include "scheduler_api.h"
#include "storage/audio/audio_file_manager.h"
#include "storage/cluster/cluster.h"
#include "storage/multi_range/multisample_range.h"
#include "storage/wave_table/wave_table.h"
#include <algorithm>
#include <iterator>
#include <limits>
#include <optional>
#include <string.h>

extern "C" {
extern uint8_t currentlyAccessingCard;
}

using namespace deluge::gui::waveform;

namespace deluge::gui {

WaveformRenderer waveformRenderer{};

WaveformRenderer::WaveformRenderer() {
}

namespace {

/// @brief Slides cached per-column peaks across after the view scrolled by a whole number of columns.
///
/// Afterwards, column `i` holds what column `i + shift` held. The columns scrolled into view are marked
/// un-investigated so they get worked out.
///
/// @param data The cache to slide.
/// @param shift Columns scrolled, positive meaning rightwards. A whole screen or more clears everything.
void shiftColumns(WaveformRenderData& data, int32_t shift) {
	if (shift == 0) {
		return;
	}
	if (std::abs(shift) >= kDisplayWidth) {
		std::ranges::fill(data.colStatus, ColumnStatus::NOT_INVESTIGATED);
		return;
	}

	auto slide = [shift](auto& array) {
		if (shift > 0) {
			std::shift_left(std::begin(array), std::end(array), shift);
		}
		else {
			std::shift_right(std::begin(array), std::end(array), -shift);
		}
	};
	slide(data.colStatus);
	slide(data.minPerCol);
	slide(data.maxPerCol);

	// Mark the freshly-exposed columns (left behind by the shift) as needing investigation.
	if (shift > 0) {
		std::fill_n(std::end(data.colStatus) - shift, shift, ColumnStatus::NOT_INVESTIGATED);
	}
	else {
		std::fill_n(std::begin(data.colStatus), -shift, ColumnStatus::NOT_INVESTIGATED);
	}
}

} // namespace

// Returns false if had trouble loading some (will often not be all) Clusters, e.g. cos we're in the card routine
bool WaveformRenderer::renderFullScreen(Sample* sample, uint64_t xScroll, uint64_t xZoom,
                                        RGB thisImage[][kDisplayWidth + kSideBarWidth], WaveformRenderData* data,
                                        SampleRecorder* recorder, std::optional<RGB> rgb, bool reversed, int32_t xEnd) {

	bool completeSuccess = findPeaksPerCol(sample, xScroll, xZoom, data, recorder);
	if (!completeSuccess) {
		return false;
	}

	// Clear display
	for (int32_t y = 0; y < kDisplayHeight; y++) {
		memset(thisImage[y], 0, kDisplayWidth * 3);
	}

	for (int32_t xDisplay = 0; xDisplay < xEnd; xDisplay++) {
		renderOneCol(sample, xDisplay, thisImage, data, reversed, rgb);
	}

	return true;
}

// Returns false if had trouble loading some (will often not be all) Clusters
bool WaveformRenderer::renderAsSingleRow(Sample* sample, int64_t xScroll, uint64_t xZoom, RGB* thisImage,
                                         WaveformRenderData* data, SampleRecorder* recorder, RGB rgb, bool reversed,
                                         int32_t xStart, int32_t xEnd) {

	int32_t xStartSource = xStart;
	int32_t xEndSource = xEnd;
	if (reversed) {
		// Output column x shows source column kDisplayWidth - 1 - x, so the half-open output range [xStart, xEnd) needs
		// source columns [kDisplayWidth - xEnd, kDisplayWidth - xStart)
		xStartSource = kDisplayWidth - xEnd;
		xEndSource = kDisplayWidth - xStart;
	}

	// Don't block on the card here: song row view renders many of these at once, so loading every missing Cluster
	// synchronously made scrolling lag badly. Columns still waiting on a Cluster show their placeholder estimate
	// from before the zoom or scroll if they have one, or black otherwise, until it arrives and our false return
	// gets the row re-rendered. Not while recording, though: see findPeaksPerCol().
	bool wait_for_card = (recorder != nullptr);
	bool completeSuccess =
	    findPeaksPerCol(sample, xScroll, xZoom, data, recorder, xStartSource, xEndSource, wait_for_card);

	int32_t maxPeakFromZero = sample->getMaxPeakFromZero();

	for (int32_t xDisplayOutput = xStart; xDisplayOutput < xEnd; xDisplayOutput++) {

		int32_t xDisplaySource = xDisplayOutput;
		if (reversed) {
			xDisplaySource = kDisplayWidth - 1 - xDisplaySource;
		}

		// If no data here (e.g. if Sample not recorded this far yet...). Placeholders are drawn while their column
		// waits on the card, rather than leaving it black.
		ColumnStatus status = data->colStatus[xDisplaySource];
		if (status != ColumnStatus::INVESTIGATED && status != ColumnStatus::PLACEHOLDER) {
			thisImage[xDisplayOutput] = deluge::gui::colours::black;
			continue;
		}

		int32_t colourValue = getColBrightnessForSingleRow(xDisplaySource, maxPeakFromZero, data);
		colourValue = (colourValue * colourValue); // >> 8;
		// if (colourValue > 255) colourValue = 255; // May sometimes go juuust over

		thisImage[xDisplayOutput] = rgb.transform([colourValue](auto channel) {
			int32_t valueHere = (colourValue * channel) >> 16;
			// Limit the heck out of the bit depth, to avoid problem with PIC firmware where too many different colour
			// shades cause big problems. The 6 is quite arbitrary, but I think it looks good
			return std::clamp<int32_t>((valueHere + 6) & ~15, 0, RGB::channel_max);
		});
	}

	return completeSuccess;
}

// Value out of 255
int32_t WaveformRenderer::getColBrightnessForSingleRow(int32_t xDisplay, int32_t maxPeakFromZero,
                                                       WaveformRenderData* data) {

	int32_t peak1 = std::abs(data->minPerCol[xDisplay]);
	int32_t peak2 = std::abs(data->maxPerCol[xDisplay]);

	int32_t peakHere = std::max(peak1, peak2);

	if (false && peakHere >= maxPeakFromZero) {
		D_PRINTLN("peak:  %d  but max:  %d", peakHere, maxPeakFromZero);
	}

	uint32_t peak16 = ((int64_t)peakHere << 16) / maxPeakFromZero;

	return std::min<int32_t>(peak16 >> 8, 256); // Max 256 - for now. Looks great and bright.
	                                            // Must manually limit this, cos if we've ended up with values higher
	                                            // than our maxPeakFromZero, there'd be trouble otherwise
}

void WaveformRenderer::renderOneColForCollapseAnimation(int32_t xDisplayWaveform, int32_t xDisplayOutput,
                                                        int32_t maxPeakFromZero, int32_t progress,
                                                        RGB thisImage[][kDisplayWidth + kSideBarWidth],
                                                        WaveformRenderData* data, std::optional<RGB> rgb, bool reversed,
                                                        int32_t valueCentrePoint, int32_t valueSpan) {

	int32_t xDisplayData = xDisplayWaveform;
	if (reversed) {
		xDisplayData = kDisplayWidth - 1 - xDisplayData;
	}

	if (data->colStatus[xDisplayData] != ColumnStatus::INVESTIGATED) {
		return;
	}

	int32_t min24, max24;
	getColBarPositions(xDisplayData, data, &min24, &max24, valueCentrePoint, valueSpan);

	int32_t singleSquareBrightness = getColBrightnessForSingleRow(xDisplayData, maxPeakFromZero, data);

	renderOneColForCollapseAnimationInterpolation(xDisplayOutput, min24, max24, singleSquareBrightness, progress,
	                                              thisImage, rgb);
}

// For the explode animation. Crams multiple cols of source material into one col of output material.
// Crudely grabs the max values from all cols in range, which looks totally fine.
void WaveformRenderer::renderOneColForCollapseAnimationZoomedOut(
    int32_t xDisplayWaveformLeftEdge, int32_t xDisplayWaveformRightEdge, int32_t xDisplayOutput,
    int32_t maxPeakFromZero, int32_t progress, RGB thisImage[][kDisplayWidth + kSideBarWidth], WaveformRenderData* data,
    std::optional<RGB> rgb, bool reversed, int32_t valueCentrePoint, int32_t valueSpan) {

	int32_t xDisplayDataLeftEdge = xDisplayWaveformLeftEdge;
	int32_t xDisplayDataRightEdge = xDisplayWaveformRightEdge;
	if (reversed) {
		xDisplayDataLeftEdge = kDisplayWidth - 1 - xDisplayWaveformRightEdge;
		xDisplayDataRightEdge = kDisplayWidth - 1 - xDisplayWaveformLeftEdge;
	}

	int32_t min24Total = 2147483647;
	int32_t max24Total = -2147483648;

	int32_t singleSquareBrightnessTotal = 0;

	for (int32_t xDisplayDataNow = xDisplayDataLeftEdge; xDisplayDataNow <= xDisplayDataRightEdge; xDisplayDataNow++) {
		if (data->colStatus[xDisplayDataNow] != ColumnStatus::INVESTIGATED) {
			return;
		}

		int32_t min24, max24;
		getColBarPositions(xDisplayDataNow, data, &min24, &max24, valueCentrePoint, valueSpan);

		if (min24 < min24Total) {
			min24Total = min24;
		}
		if (max24 > max24Total) {
			max24Total = max24;
		}

		int32_t singleSquareBrightness = getColBrightnessForSingleRow(xDisplayDataNow, maxPeakFromZero, data);

		if (singleSquareBrightness > singleSquareBrightnessTotal) {
			singleSquareBrightnessTotal = singleSquareBrightness;
		}
	}

	renderOneColForCollapseAnimationInterpolation(xDisplayOutput, min24Total, max24Total, singleSquareBrightnessTotal,
	                                              progress, thisImage, rgb);
}

// Once we've derived the appropriate data from the waveform for one final col of pads,
// this does the vertical animation according to our current amount of expandedness
void WaveformRenderer::renderOneColForCollapseAnimationInterpolation(int32_t xDisplayOutput, int32_t min24,
                                                                     int32_t max24, int32_t singleSquareBrightness,
                                                                     int32_t progress,
                                                                     RGB thisImage[][kDisplayWidth + kSideBarWidth],
                                                                     std::optional<RGB> rgb) {

	int32_t minStart = ((int32_t)collapseAnimationToWhichRow - (kDisplayHeight >> 1)) << 24;
	int32_t maxStart = ((int32_t)collapseAnimationToWhichRow - (kDisplayHeight >> 1) + 1) << 24;

	int32_t minDistance = min24 - minStart;
	int32_t maxDistance = max24 - maxStart;
	int32_t brightnessDistance = 256 - singleSquareBrightness;

	int32_t minCurrent = minStart + (((int64_t)minDistance * progress) >> 16);
	int32_t maxCurrent = maxStart + (((int64_t)maxDistance * progress) >> 16);
	int32_t brightnessCurrent = singleSquareBrightness + ((brightnessDistance * progress) >> 16);

	drawColBar(xDisplayOutput, minCurrent, maxCurrent, thisImage, brightnessCurrent, rgb);
}

// Returns false if had trouble loading some (will often not be all) Clusters, e.g. cos we're in the card routine
bool WaveformRenderer::findPeaksPerCol(Sample* sample, int64_t xScrollSamples, uint64_t xZoomSamples,
                                       WaveformRenderData* data, SampleRecorder* recorder, int32_t xStart, int32_t xEnd,
                                       bool wait_for_card) {

	releaseFinishedLoads();
	int32_t load_instruction = wait_for_card ? CLUSTER_LOAD_IMMEDIATELY : CLUSTER_ENQUEUE;

	uint64_t numValidSamples;
	int32_t endClusters;
	if (recorder) {
		numValidSamples = recorder->numSamplesCaptured;
		endClusters = sample->clusters.getNumElements();
	}
	else {
		numValidSamples = sample->lengthInSamples;
		endClusters = sample->getFirstClusterIndexWithNoAudioData();
	}

	uint64_t numValidBytes = numValidSamples * sample->byteDepth * sample->numChannels;

	bool length_changed = static_cast<int64_t>(numValidSamples) != data->num_samples;
	if (recorder != nullptr) {
		// During recording the waveform grows every frame. A monotonic append leaves already-investigated
		// columns valid (the growing edge is re-checked below because only ColumnStatus::INVESTIGATED columns are
		// skipped), so don't nuke the whole cache each frame just because the length ticked up.
		length_changed = false;
	}
	// Callers set xScroll to -1 to force a re-render (e.g. sample replaced), which must never look like a scroll
	if (length_changed || data->xScroll == -1) {
		// Off the record path the waveform length changed (e.g. sample replaced/shrunk), or a re-render was forced:
		// nothing is reusable.
		std::ranges::fill(data->colStatus, ColumnStatus::NOT_INVESTIGATED);
	}
	else if (xZoomSamples != data->xZoom || xScrollSamples != data->xScroll) {
		// If we only scrolled, by a whole number of columns, the overlapping columns' peaks are still valid - slide
		// them across so only the newly-exposed columns get re-investigated. Otherwise carry over whatever of the
		// old peaks still fits.
		std::optional<int32_t> shift;
		if (xZoomSamples == data->xZoom) {
			shift = columnShift(xScrollSamples - data->xScroll, static_cast<int64_t>(xZoomSamples), kDisplayWidth);
		}
		if (shift.has_value()) {
			shiftColumns(*data, *shift);
		}
		else {
			remapColumns(*data, xScrollSamples, static_cast<int64_t>(xZoomSamples));
		}
	}

	data->xScroll = xScrollSamples;
	data->xZoom = xZoomSamples;
	data->num_samples = static_cast<int64_t>(numValidSamples);

	bool hadAnyTroubleLoading = false;

	bool was_placeholder = false;

	// Leaves a column for a later render to try again. A placeholder keeps its estimate to draw in the meantime.
	auto retry_later = [&](int32_t col) {
		data->colStatus[col] = was_placeholder ? ColumnStatus::PLACEHOLDER : ColumnStatus::NOT_INVESTIGATED;
		hadAnyTroubleLoading = true;
	};

	for (int32_t col = xStart; col < xEnd; col++) {

		if (data->colStatus[col] == ColumnStatus::INVESTIGATED) {
			continue;
		}
		was_placeholder = (data->colStatus[col] == ColumnStatus::PLACEHOLDER);

		data->colStatus[col] = ColumnStatus::INVESTIGATED; // Default, which we may override below

		int32_t colStartSample = xScrollSamples + col * xZoomSamples;
		if (colStartSample >= numValidSamples) {
			data->colStatus[col] = ColumnStatus::BEYOND_WAVEFORM;
			continue;
		}
		else if (colStartSample < 0) {
			colStartSample = 0;
		}

		int32_t colEndSample = xScrollSamples + (col + 1) * xZoomSamples;

		// If this column extends further right than the end of the waveform...
		if (colEndSample >= numValidSamples) {

			// If we're still recording, we'll just want to come back and render this one when the waveform has grown to
			// cover this whole column
			if (recorder) {
				data->colStatus[col] = ColumnStatus::NOT_INVESTIGATED;
				continue;
			}
			colEndSample = numValidSamples;
		}
		else if (colEndSample < 0) {
			data->colStatus[col] = ColumnStatus::BEYOND_WAVEFORM;
			continue;
		}

		// 64-bit so samples past 2 GB (colStartSample * frameSize) don't overflow.
		int64_t colStartByte = static_cast<int64_t>(colStartSample) * sample->numChannels * sample->byteDepth
		                       + sample->audioDataStartPosBytes;
		int64_t colEndByte = static_cast<int64_t>(colEndSample) * sample->numChannels * sample->byteDepth
		                     + sample->audioDataStartPosBytes;

		int32_t colStartCluster = static_cast<int32_t>(colStartByte >> Cluster::size_magnitude);
		int32_t colEndCluster = static_cast<int32_t>(colEndByte >> Cluster::size_magnitude);

		int32_t clusterIndexToDo;
		int32_t startByteWithinCluster;
		int32_t endByteWithinCluster;

		int32_t numClustersSpan = colEndCluster - colStartCluster;

		bool investigatingAWholeCluster = false;

		// If both same cluster...
		if (numClustersSpan == 0) {
			clusterIndexToDo = colStartCluster;
			startByteWithinCluster = static_cast<int32_t>(colStartByte & (Cluster::size - 1));
			endByteWithinCluster = static_cast<int32_t>(colEndByte & (Cluster::size - 1));
		}

		// Special case to make sure we get initial transient (we know there's more than 1 cluster)
		else if (colStartSample == 0 && colStartByte < (Cluster::size >> 1)) {
			clusterIndexToDo = colStartCluster;
			startByteWithinCluster = static_cast<int32_t>(colStartByte & (Cluster::size - 1));
			endByteWithinCluster = Cluster::size;
			investigatingAWholeCluster = true;
		}

		// If 3 or more clusters, take 2nd one. TODO: have it take any one which has previously been fully investigated?
		else if (numClustersSpan >= 2) {
			clusterIndexToDo = colStartCluster + 1;

			startByteWithinCluster =
			    firstFrameOffset(clusterStart(clusterIndexToDo, Cluster::size_magnitude),
			                     sample->audioDataStartPosBytes, sample->numChannels * sample->byteDepth);

			endByteWithinCluster = Cluster::size;
			investigatingAWholeCluster = true;
		}

		// If 2 cluster..
		else if (numClustersSpan == 1) {

			int32_t startByteWithinFirstCluster = static_cast<int32_t>(colStartByte & (Cluster::size - 1));
			int32_t bytesInFirstCluster = Cluster::size - startByteWithinFirstCluster;

			int32_t bytesInSecondCluster = static_cast<int32_t>(colEndByte & (Cluster::size - 1));

			// If more in first cluster...
			if (bytesInFirstCluster >= bytesInSecondCluster) {
				clusterIndexToDo = colStartCluster;
				startByteWithinCluster = startByteWithinFirstCluster;
				endByteWithinCluster = Cluster::size;
			}

			// Or if more in second cluster...
			else {
				clusterIndexToDo = colEndCluster;

				startByteWithinCluster =
				    firstFrameOffset(clusterStart(clusterIndexToDo, Cluster::size_magnitude),
				                     sample->audioDataStartPosBytes, sample->numChannels * sample->byteDepth);

				endByteWithinCluster = bytesInSecondCluster;
			}
		}

		if (clusterIndexToDo >= endClusters) { // Could this actually happen?
			data->colStatus[col] = ColumnStatus::BEYOND_WAVEFORM;
			continue;
		}

		else if (clusterIndexToDo == endClusters - 1) {

			int32_t limit = lastClusterEnd(numValidBytes, sample->audioDataStartPosBytes, Cluster::size);

			if (endByteWithinCluster > limit) {
				endByteWithinCluster = limit;
			}
		}

		SampleCluster* sampleCluster = sample->clusters.getElement(clusterIndexToDo);

		if (sampleCluster->cluster && sampleCluster->cluster->numReasonsToBeLoaded < 0) {
			FREEZE_WITH_ERROR("E449"); // Trying to catch errer before i028, which users have gotten.
		}

		// If we're wanting to investigate the whole length of one Cluster, and that's already actually been done
		// previously, we can just reuse those findings!
		if (investigatingAWholeCluster && sampleCluster->investigatedWholeLength) {
			data->minPerCol[col] = (int32_t)sampleCluster->minValue << 24;
			data->maxPerCol[col] = (int32_t)sampleCluster->maxValue << 24;
		}

		// Otherwise, do our normal investigation
		else {
			char const* errorCode;
			if (sampleCluster->cluster) {
				if (sampleCluster->cluster->loaded) {
					errorCode = "E343";
				}
				else {
					errorCode = "E344";
				}
			}
			else {
				errorCode = "E341"; // Qui got this, around V3.1.3! And Steven G, 3.1.5. And Brawny, V4.0.1-RC! And then
				                    // Malte P.
			}

			Cluster* cluster =
			    sampleCluster->getCluster(sample, clusterIndexToDo, load_instruction, ClusterPriority::kSpeculative);
			if (!cluster) {
				D_PRINTLN("cant read");
				retry_later(col);
				continue;
			}

			// Enqueued rather than loaded
			if (!cluster->loaded) {
				holdUntilLoaded(sample, cluster);
				retry_later(col);
				continue;
			}

			if (cluster->numReasonsToBeLoaded <= 0) {
				// Branko V got this. Trying to catch E340 below, which Ron R got while recording
				FREEZE_WITH_ERROR(errorCode);
			}

			uint32_t numBytesToRead = endByteWithinCluster - startByteWithinCluster;

			// Make the end-byte earlier, so we won't read past the end of the Cluster boundary
			int32_t overshoot = numBytesToRead % (sample->numChannels * sample->byteDepth);
			endByteWithinCluster -= overshoot;

			// However, if that's reduced us to 0 bytes to read, we know we're gonna have to load in the next Cluster to
			// get its sample that's on the boundary
			Cluster* nextCluster = nullptr;
			if (endByteWithinCluster <= startByteWithinCluster && clusterIndexToDo < endClusters - 1) {
				endByteWithinCluster += overshoot;
				SampleCluster* nextSampleCluster = sample->clusters.getElement(clusterIndexToDo + 1);
				if ((nextSampleCluster->cluster != nullptr) && nextSampleCluster->cluster->numReasonsToBeLoaded < 0) {
					FREEZE_WITH_ERROR("E450"); // Trying to catch errer before i028, which users have gotten.
				}
				nextCluster = nextSampleCluster->getCluster(sample, clusterIndexToDo + 1, load_instruction,
				                                            ClusterPriority::kSpeculative);

				if (cluster->numReasonsToBeLoaded <= 0) {
					FREEZE_WITH_ERROR("E342"); // Trying to catch E340 below, which Ron R got while recording
				}

				if (nextCluster == nullptr) {
					audioFileManager.removeReasonFromCluster(*cluster, "po8w");
					D_PRINTLN("cant read");
					retry_later(col);
					continue;
				}

				if (!nextCluster->loaded) {
					holdUntilLoaded(sample, nextCluster);
					audioFileManager.removeReasonFromCluster(*cluster, "4460");
					retry_later(col);
					continue;
				}

				// This entire block doesn't seem to actually do anything relevant - did I leave something out?
				// Shouldn't it have moved startByteWithinCluster etc into nextCluster? Rohan
			}

			numBytesToRead = endByteWithinCluster - startByteWithinCluster;

			// If, after all boundary handling, there are still no whole frames to read (e.g. audio ends very
			// early in the final cluster, so the next-cluster fallback above doesn't apply), this column has no
			// valid data. Mark it as having nothing to draw rather than scanning an empty window and caching an
			// inverted sentinel (min > max), which would render as a spurious bright column.
			if (endByteWithinCluster <= startByteWithinCluster) {
				data->colStatus[col] = ColumnStatus::BEYOND_WAVEFORM;
				audioFileManager.removeReasonFromCluster(*cluster, "4460");
				if (nextCluster != nullptr) {
					audioFileManager.removeReasonFromCluster(*nextCluster, "4460");
				}
				continue;
			}

			// NOTE: from here on, we read *both* channels (if there are two), counting each one as a "sample"
			Peak peak = scanPeak(cluster->data, startByteWithinCluster, endByteWithinCluster, sample->byteDepth,
			                     sample->numChannels);
			int32_t minThisCol = peak.min;
			int32_t maxThisCol = peak.max;

			// The getCluster() calls above can load from the card, which yields - and while this Sample is being
			// recorded, the audio routine can add SampleClusters to it then, which can move the array
			sampleCluster = sample->clusters.getElement(clusterIndexToDo);

			// If we just looked at the length of one entire cluster...
			if (investigatingAWholeCluster) {

				// See if we want to include any previously captured maximums and minimums, which might have looked at
				// slightly different values
				int32_t prevMin = (int32_t)sampleCluster->minValue << 24;
				int32_t prevMax = (int32_t)sampleCluster->maxValue << 24;

				if (prevMin < minThisCol) {
					minThisCol = prevMin;
				}
				if (prevMax > maxThisCol) {
					maxThisCol = prevMax;
				}

				// And mark the SampleCluster as fully investigated (rounding toward 0)
				sampleCluster->minValue = coarsePeak(minThisCol);
				sampleCluster->maxValue = coarsePeak(maxThisCol);
				sampleCluster->investigatedWholeLength = true;
			}

			// Or, if we only looked at a smaller part of a cluster...
			else {

				// Then just contribute to the running record of max and min found
				int8_t smallMin = coarsePeak(minThisCol);
				int8_t smallMax = coarsePeak(maxThisCol);

				if (smallMin < sampleCluster->minValue) {
					sampleCluster->minValue = smallMin;
				}
				if (smallMax > sampleCluster->maxValue) {
					sampleCluster->maxValue = smallMax;
				}
			}

			data->maxPerCol[col] = maxThisCol;
			data->minPerCol[col] = minThisCol;

			audioFileManager.removeReasonFromCluster(*cluster, "E340"); // Ron R got this, when error was "iiuh"
			if (nextCluster != nullptr) {
				audioFileManager.removeReasonFromCluster(*nextCluster, "9700");
			}
			AudioEngine::routineWithClusterLoading();
		}
	}

	if (recorder != nullptr) {
		sample->maxValueFound = recorder->recordMax;
		sample->minValueFound = recorder->recordMin;
	}

	// Keep a running best for the max and min found for the whole Sample
	else {
		for (int32_t col = xStart; col < xEnd; col++) {
			if (data->colStatus[col] == ColumnStatus::INVESTIGATED) {
				if (data->maxPerCol[col] > sample->maxValueFound) {
					sample->maxValueFound = data->maxPerCol[col];
				}
				if (data->minPerCol[col] < sample->minValueFound) {
					sample->minValueFound = data->minPerCol[col];
				}
			}
		}
	}

	return !hadAnyTroubleLoading;
}

void WaveformRenderer::holdUntilLoaded(Sample* sample, Cluster* cluster) {
	auto is_this_cluster = [cluster](const PendingLoad& load) { return load.cluster == cluster; };

	// One reason is enough. And if we're full, the column gets retried once earlier loads have finished.
	if (std::ranges::any_of(pending_loads_, is_this_cluster) || pending_loads_.full()) {
		audioFileManager.removeReasonFromCluster(*cluster, "4460");
		return;
	}

	sample->addReason();
	pending_loads_.push_back({cluster, sample});
}

void WaveformRenderer::release(const PendingLoad& load) {
	audioFileManager.removeReasonFromCluster(*load.cluster, "4460");
	load.sample->removeReason("4460");
}

void WaveformRenderer::releaseFinishedLoads() {
	auto finished = [](const PendingLoad& load) {
		if (load.cluster == audioFileManager.clusterBeingLoaded) {
			return false;
		}
		// Unloadable ones have been taken out of the loading queue, so would otherwise be held forever
		return load.cluster->loaded || load.cluster->unloadable || load.sample->unloadable;
	};

	for (auto it = pending_loads_.begin(); it != pending_loads_.end();) {
		if (finished(*it)) {
			release(*it);
			it = pending_loads_.erase(it);
		}
		else {
			++it;
		}
	}
}

void WaveformRenderer::releaseAllLoads() {
	for (const PendingLoad& load : pending_loads_) {
		release(load);
	}
	pending_loads_.clear();
}

void WaveformRenderer::getColBarPositions(int32_t xDisplay, WaveformRenderData* data, int32_t* min24, int32_t* max24,
                                          int32_t valueCentrePoint, int32_t valueSpan) {
	*min24 = ((int64_t)(data->minPerCol[xDisplay] - valueCentrePoint) << 24) / valueSpan;
	*max24 = ((int64_t)(data->maxPerCol[xDisplay] - valueCentrePoint) << 24) / valueSpan;

	// Ensure we're going to draw at least 1 pixel's width
	if (*max24 - *min24 < kMaxSampleValue) {
		int32_t midPoint = (*max24 >> 1) + (*min24 >> 1);
		*max24 = midPoint + 8388608;
		*min24 = midPoint - 8388608;
	}
}

void WaveformRenderer::drawColBar(int32_t xDisplay, int32_t min24, int32_t max24,
                                  RGB thisImage[][kDisplayWidth + kSideBarWidth], int32_t brightness,
                                  std::optional<RGB> rgb) {
	int32_t yStart = std::max((int32_t)(min24 >> 24), -(kDisplayHeight >> 1));
	int32_t yStop = std::min((int32_t)(max24 >> 24) + 1, kDisplayHeight >> 1);

	for (int32_t y = yStart; y < yStop; y++) {

		int32_t colourAmount; // Out of 256

		if (y == (min24 >> 24)) {
			int32_t howMuchThisSquare = (min24 - (y << 24)) >> 16; // Comes out as 8-bit
			colourAmount = brightness - ((howMuchThisSquare * brightness) >> 8);
		}

		else if (y < (max24 >> 24)) {
			colourAmount = brightness;
		}

		else {
			int32_t howMuchThisSquare = (max24 - (y << 24)) >> 16; // Comes out as 8-bit
			colourAmount = ((howMuchThisSquare * brightness) >> 8);
		}

		int32_t valueHere = (colourAmount * colourAmount) >> 8;
		RGB color = rgb.has_value()
		                ? rgb.value().transform([valueHere](auto channel) { return (valueHere * channel) >> 8; })
		                : RGB::monochrome(valueHere);

		thisImage[y + (kDisplayHeight >> 1)][xDisplay] = color;
	}
}

// Each WaveTableBand cycle is laid out as cycleSizeNoDuplicates real samples followed by a small wrap-padding
// region used by the sinc-interpolating audio renderer. We only need the real samples for visualisation.
constexpr int32_t kWaveTableBandCyclePaddingSamples = 7;

bool WaveformRenderer::renderWaveTableSlice(WaveTable* waveTable, float slicePos,
                                            RGB thisImage[][kDisplayWidth + kSideBarWidth]) {
	if (waveTable == nullptr || waveTable->bands.getNumElements() == 0 || waveTable->numCycles < 1) {
		return false;
	}

	// Pick a band that covers the cycle range we want and has the most samples-per-cycle for the best detail.
	int32_t cycleA = (int32_t)slicePos;
	if (cycleA < 0) {
		cycleA = 0;
	}
	if (cycleA > waveTable->numCycles - 1) {
		cycleA = waveTable->numCycles - 1;
	}
	int32_t cycleB = std::min(cycleA + 1, waveTable->numCycles - 1);
	float frac = slicePos - (float)cycleA;
	if (frac < 0.0f) {
		frac = 0.0f;
	}
	if (frac > 1.0f) {
		frac = 1.0f;
	}

	WaveTableBand* bestBand = nullptr;
	for (int32_t b = 0; b < waveTable->bands.getNumElements(); b++) {
		WaveTableBand* band = (WaveTableBand*)waveTable->bands.getElementAddress(b);
		if (cycleA < band->fromCycleNumber || cycleB >= band->toCycleNumber) {
			continue;
		}
		if (bestBand == nullptr || band->cycleSizeNoDuplicates > bestBand->cycleSizeNoDuplicates) {
			bestBand = band;
		}
	}
	if (bestBand == nullptr) {
		return false;
	}

	int32_t stride = bestBand->cycleSizeNoDuplicates + kWaveTableBandCyclePaddingSamples;
	int32_t cycleSize = bestBand->cycleSizeNoDuplicates;
	const int16_t* dataA = &bestBand->dataAccessAddress[(cycleA - bestBand->fromCycleNumber) * stride];
	const int16_t* dataB = &bestBand->dataAccessAddress[(cycleB - bestBand->fromCycleNumber) * stride];
	int32_t fracQ16 = (int32_t)(frac * 65536.0f);

	// Clear the display area we're about to write.
	for (int32_t y = 0; y < kDisplayHeight; y++) {
		memset(thisImage[y], 0, kDisplayWidth * sizeof(RGB));
	}

	// Populate WaveformRenderData with per-column peaks from the blended cycle, then render through the
	// standard normalization pipeline (getColBarPositions + drawColBar) for auto-scaling and centering.
	WaveformRenderData data;
	int32_t overallMin = INT32_MAX;
	int32_t overallMax = INT32_MIN;

	for (int32_t col = 0; col < kDisplayWidth; col++) {
		int32_t startSample = (col * cycleSize) / kDisplayWidth;
		int32_t endSample = ((col + 1) * cycleSize) / kDisplayWidth;
		if (endSample <= startSample) {
			endSample = startSample + 1;
		}

		int32_t minVal = INT32_MAX;
		int32_t maxVal = INT32_MIN;
		for (int32_t s = startSample; s < endSample; s++) {
			int32_t a = dataA[s];
			int32_t b = dataB[s];
			int32_t blended = a + (((b - a) * fracQ16) >> 16);
			if (blended < minVal) {
				minVal = blended;
			}
			if (blended > maxVal) {
				maxVal = blended;
			}
		}

		data.minPerCol[col] = minVal << 16;
		data.maxPerCol[col] = maxVal << 16;
		data.colStatus[col] = ColumnStatus::INVESTIGATED;

		if (data.minPerCol[col] < overallMin) {
			overallMin = data.minPerCol[col];
		}
		if (data.maxPerCol[col] > overallMax) {
			overallMax = data.maxPerCol[col];
		}
	}

	int32_t valueCentrePoint;
	int32_t valueSpan;
	if (waveTable->globalValueSpan > 0) {
		// Use the wavetable's global amplitude bounds — silent cycles render dark, loud cycles render with full
		// vertical range. Without this, each slice was auto-normalised to its own min/max so a silent tail looked
		// like full peaks because tiny sub-LSB wiggle got stretched to fill the screen.
		valueCentrePoint = waveTable->globalValueCentrePoint;
		valueSpan = waveTable->globalValueSpan;
	}
	else {
		valueCentrePoint = (overallMax >> 1) + (overallMin >> 1);
		valueSpan = (overallMax >> kDisplayHeightMagnitude) - (overallMin >> kDisplayHeightMagnitude);
		if (valueSpan == 0) {
			valueSpan = 1;
		}
	}

	for (int32_t col = 0; col < kDisplayWidth; col++) {
		renderOneCol(col, thisImage, &data, valueCentrePoint, valueSpan, false, std::nullopt);
	}

	return true;
}

void WaveformRenderer::renderOneCol(Sample* sample, int32_t xDisplay, RGB thisImage[][kDisplayWidth + kSideBarWidth],
                                    WaveformRenderData* data, bool reversed, std::optional<RGB> rgb) {
	renderOneCol(xDisplay, thisImage, data, sample->getFoundValueCentrePoint(), sample->getValueSpan(), reversed, rgb);
}

void WaveformRenderer::renderOneCol(int32_t xDisplay, RGB thisImage[][kDisplayWidth + kSideBarWidth],
                                    WaveformRenderData* data, int32_t valueCentrePoint, int32_t valueSpan,
                                    bool reversed, std::optional<RGB> rgb) {
	int32_t min24, max24;
	int32_t brightness = rgb ? 256 : 128;

	int32_t xDisplaySource = reversed ? (kDisplayWidth - 1 - xDisplay) : xDisplay;

	if (data->colStatus[xDisplaySource] == ColumnStatus::INVESTIGATED) {
		getColBarPositions(xDisplaySource, data, &min24, &max24, valueCentrePoint, valueSpan);
		drawColBar(xDisplay, min24, max24, thisImage, brightness, rgb);
	}
}

} // namespace deluge::gui
