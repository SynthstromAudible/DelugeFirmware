/// @file
/// @brief Where a recorder's take starts: the frames it skips and where it starts reading its input, worked out from
///        the render's own cursor as the render first feeds it (AudioEngine::getNewRecorder, SampleRecorder::startAt).
///
/// The render is held for every example, and the spec renders its blocks itself (scenarios::renderCodecBlock), so
/// nothing renders between a write and its check. AudioEngine::hostSetRenderCursor puts the render's cursor where a
/// render would leave it, and AudioEngine::setRecorderBuildInjection renders a block between a recorder's build and
/// its attach, as a render on the audio tier can. Every take is set up with the threshold off, so it captures from its
/// start, and is freed with no file made.

#include "board_config.h"
#include "definitions_cxx.hpp"
#include "integration/scenarios/support/render_block.h"
#include "libdeluge/types.h"
#include "model/sample/sample.h"
#include "model/sample/sample_recorder.h"
#include "processing/engines/audio_engine.h"

#include <array>
#include <cstdint>

#include "cppspec.hpp"
#include "support/spec_main.h"

namespace {

constexpr uint32_t kFrames = 128;

/// One block of silence through the render.
void renderOneBlock() {
	static std::array<DelugeStereoSample, kFrames> in{};
	static std::array<DelugeStereoSample, kFrames> out{};
	scenarios::renderCodecBlock(in.data(), out.data(), kFrames);
}

/// A take of @p mode, built as getNewRecorder builds every one: the threshold off, margins as asked.
SampleRecorder* take(AudioInputChannel mode, int32_t buttonPressLatency, bool margins = false) {
	return AudioEngine::getNewRecorder(2, AudioRecordingFolder::RECORD, mode, false, margins, buttonPressLatency, false,
	                                   nullptr, {.neverUseThreshold = true});
}

/// Free @p recorder as a settled take with no file.
void drop(SampleRecorder* recorder) {

	recorder->pointerHeldElsewhere = false;
	recorder->status = RecorderStatus::COMPLETE;
	AudioEngine::discardRecorder(recorder);
}

/// How far into @p mode's input ring @p pos is, in frames.
int32_t frameIn(AudioInputChannel mode, const int32_t* pos) {
	return static_cast<int32_t>(pos - AudioEngine::getInputBufferStart(mode)) / NUM_MONO_INPUT_CHANNELS;
}

} // namespace

// clang-format off
describe recorder_start("where a recorder's take starts", $ {
	it("skips an output take's frames rendered before it was built", _ {
		AudioEngine::AudioTickHold held;
		AudioEngine::hostSetRenderCursor(0, 40);
		SampleRecorder* const recorder = take(AudioInputChannel::OUTPUT, 0);
		renderOneBlock();
		// The 40 frames still to go out were rendered before the take: it captures the 88 rendered after.
		expect(recorder->numSamplesCaptured).to_equal(kFrames - 40);
		drop(recorder);
	});

	it("starts an output take exactly when a render runs between its build and its attach", _ {
		AudioEngine::AudioTickHold held;
		AudioEngine::hostSetRenderCursor(0, 40);
		AudioEngine::setRecorderBuildInjection(&renderOneBlock);
		SampleRecorder* const recorder = take(AudioInputChannel::OUTPUT, 0);
		// That block output the 40 frames before the take reached the render: nothing is left to skip.
		renderOneBlock();
		expect(recorder->numSamplesCaptured).to_equal(kFrames);
		drop(recorder);
	});

	it("starts an external take at the input its render reads first", _ {
		AudioEngine::AudioTickHold held;
		AudioEngine::hostSetRenderCursor(100, 0);
		SampleRecorder* const recorder = take(AudioInputChannel::STEREO, kAudioRecordLagCompensation);
		expect(frameIn(AudioInputChannel::STEREO, recorder->sourcePos)).to_equal(100);
		renderOneBlock();
		expect(recorder->numSamplesCaptured).to_equal(kFrames);
		expect(recorder->sourcePos).to_equal(AudioEngine::getInputReadPos(AudioInputChannel::STEREO));
		drop(recorder);
	});

	it("starts an external take at the input after a render between its build and its attach", _ {
		AudioEngine::AudioTickHold held;
		AudioEngine::hostSetRenderCursor(100, 40);
		AudioEngine::setRecorderBuildInjection(&renderOneBlock);
		SampleRecorder* const recorder = take(AudioInputChannel::STEREO, kAudioRecordLagCompensation);
		// The block moved the input on by its 128 frames before the take reached the render.
		expect(frameIn(AudioInputChannel::STEREO, recorder->sourcePos)).to_equal(100 + static_cast<int32_t>(kFrames));
		renderOneBlock();
		expect(recorder->numSamplesCaptured).to_equal(kFrames);
		expect(recorder->sourcePos).to_equal(AudioEngine::getInputReadPos(AudioInputChannel::STEREO));
		drop(recorder);
	});

	it("reads a USB take from the USB input's ring, at the same place", _ {
		AudioEngine::AudioTickHold held;
		AudioEngine::hostSetRenderCursor(300, 40);
		AudioEngine::setRecorderBuildInjection(&renderOneBlock);
		SampleRecorder* const recorder = take(AudioInputChannel::USB, kAudioRecordLagCompensation);
		expect(recorder->sourcePos).to_equal(AudioEngine::getInputReadPos(AudioInputChannel::USB));
		expect(frameIn(AudioInputChannel::USB, recorder->sourcePos)).to_equal(300 + static_cast<int32_t>(kFrames));
		renderOneBlock();
		expect(recorder->numSamplesCaptured).to_equal(kFrames);
		expect(recorder->sourcePos).to_equal(AudioEngine::getInputReadPos(AudioInputChannel::USB));
		drop(recorder);
	});

	it("skips the input's lag inside the feed that reaches it", _ {
		AudioEngine::AudioTickHold held;
		AudioEngine::hostSetRenderCursor(100, 0);
		// A button press 40 frames sooner than the input's lag: the take starts 40 frames into the block's input.
		SampleRecorder* const recorder = take(AudioInputChannel::STEREO, kAudioRecordLagCompensation - 40);
		renderOneBlock();
		expect(recorder->numSamplesCaptured).to_equal(kFrames - 40);
		expect(recorder->numSamplesBeenRunning).to_equal(kFrames);
		drop(recorder);
	});

	it("goes back into the input for a button press later than the input's lag", _ {
		AudioEngine::AudioTickHold held;
		AudioEngine::hostSetRenderCursor(100, 0);
		SampleRecorder* const recorder = take(AudioInputChannel::STEREO, kAudioRecordLagCompensation + 86);
		expect(frameIn(AudioInputChannel::STEREO, recorder->sourcePos)).to_equal(14);
		renderOneBlock();
		expect(recorder->numSamplesCaptured).to_equal(kFrames + 86);
		drop(recorder);
	});

	it("wraps an external take's start round the end of the input ring", _ {
		AudioEngine::AudioTickHold held;
		AudioEngine::hostSetRenderCursor(SSI_RX_BUFFER_NUM_SAMPLES - 10, 0);
		SampleRecorder* const recorder = take(AudioInputChannel::STEREO, kAudioRecordLagCompensation + 20);
		// 20 frames back from 10 before the end is 30 before it.
		expect(frameIn(AudioInputChannel::STEREO, recorder->sourcePos))
		    .to_equal(static_cast<int32_t>(SSI_RX_BUFFER_NUM_SAMPLES) - 30);
		renderOneBlock();
		renderOneBlock();
		expect(recorder->numSamplesCaptured).to_equal(2 * kFrames + 20);
		expect(recorder->sourcePos).to_equal(AudioEngine::getInputReadPos(AudioInputChannel::STEREO));
		drop(recorder);
	});

	it("puts a take with margins' loop start at the input its render reads first", _ {
		AudioEngine::AudioTickHold held;
		AudioEngine::hostSetRenderCursor(SSI_RX_BUFFER_NUM_SAMPLES - 100, 0);
		SampleRecorder* const recorder = take(AudioInputChannel::STEREO, kAudioRecordLagCompensation, true);
		// The file starts a ring's length back, less two output buffers: at the input two buffers on, wrapped.
		const int32_t fileStart = frameIn(AudioInputChannel::STEREO, recorder->sourcePos);
		expect(fileStart).to_equal(2 * SSI_TX_BUFFER_NUM_SAMPLES - 100);
		// The loop starts where a take without margins would: at the input the render reads first.
		const int32_t loopStart = (fileStart + static_cast<int32_t>(recorder->sample->fileLoopStartSamples))
		                          % static_cast<int32_t>(SSI_RX_BUFFER_NUM_SAMPLES);
		expect(loopStart).to_equal(static_cast<int32_t>(SSI_RX_BUFFER_NUM_SAMPLES) - 100);
		drop(recorder);
	});
});
// clang-format on

DELUGE_SPEC(recorder_start_spec, recorder_start)
