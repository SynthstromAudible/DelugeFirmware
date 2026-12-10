// The firmware's ARM-only signal processing, which the instrument tests don't build: the live pitch shifter's, the
// supersaw's and the DX7 operators' NEON, and NE10's NEON FFTs. Each function has the firmware's signature and fails
// the test which calls it (unbuilt.h).
#include "dsp/fixed/osc/supersaw.h"
#include "processing/live/live_pitch_shifter_play_head.h"
#include "unbuilt.h"

extern "C" {
#include "NE10_dsp.h"
}

// NOLINTBEGIN(readability-convert-member-functions-to-static,readability-make-member-function-const)
void LivePitchShifterPlayHead::fillInterpolationBuffer(LiveInputBuffer* /*liveInputBuffer*/, int32_t /*numChannels*/) {
	unbuiltFirmware();
}
int32_t LivePitchShifterPlayHead::getEstimatedPlaytimeRemaining(uint32_t /*repitchedBufferWritePos*/,
                                                                LiveInputBuffer* /*liveInputBuffer*/,
                                                                int32_t /*phaseIncrement*/) {
	unbuiltFirmware();
}
int32_t LivePitchShifterPlayHead::getNumRawSamplesBehindInput(LiveInputBuffer* /*liveInputBuffer*/,
                                                              LivePitchShifter* /*livePitchShifter*/,
                                                              int32_t /*phaseIncrement*/) {
	unbuiltFirmware();
}
void LivePitchShifterPlayHead::render(int32_t* /*outputBuffer*/, int32_t /*numSamples*/, int32_t /*numChannels*/,
                                      int32_t /*phaseIncrement*/, int32_t /*amplitude*/, int32_t /*amplitudeIncrement*/,
                                      int32_t* /*repitchedBuffer*/, int32_t* /*rawBuffer*/, int32_t /*whichKernel*/,
                                      int32_t /*interpolationBufferSize*/) {
	unbuiltFirmware();
}
namespace deluge {
void dsp::fixed::Supersaw::render(Buffer /*out*/, uint32_t /*phase_increment*/, int32_t /*spread*/,
                                  int32_t /*num_saws*/, uint32_t& /*centre_phase*/, SidePhases& /*side_phases*/,
                                  bool /*band_limit*/) {
	unbuiltFirmware();
}
} // namespace deluge
// NOLINTEND(readability-convert-member-functions-to-static,readability-make-member-function-const)

// NOLINTBEGIN(readability-identifier-naming)
extern "C" {
// Declared by the firmware where it calls it (dsp/dx/fm_op_kernel.cpp), and written in assembly.
void neon_fm_kernel(const int32_t* in, const int32_t* busin, int32_t* out, int count, int32_t phase0, int32_t freq,
                    int32_t gain1, int32_t dgain);
void neon_fm_kernel(const int32_t* /*in*/, const int32_t* /*busin*/, int32_t* /*out*/, int /*count*/,
                    int32_t /*phase0*/, int32_t /*freq*/, int32_t /*gain1*/, int32_t /*dgain*/) {
	unbuiltFirmware();
}
ne10_fft_r2c_cfg_int32_t ne10_fft_alloc_r2c_int32(ne10_int32_t /*nfft*/) {
	unbuiltFirmware();
}
void ne10_fft_r2c_1d_int32_neon(ne10_fft_cpx_int32_t* /*fout*/, ne10_int32_t* /*fin*/, ne10_fft_r2c_cfg_int32_t /*cfg*/,
                                ne10_int32_t /*scaled_flag*/) {
	unbuiltFirmware();
}
void ne10_fft_c2r_1d_int32_neon(ne10_int32_t* /*fout*/, ne10_fft_cpx_int32_t* /*fin*/, ne10_fft_r2c_cfg_int32_t /*cfg*/,
                                ne10_int32_t /*scaled_flag*/) {
	unbuiltFirmware();
}
}
// NOLINTEND(readability-identifier-naming)
