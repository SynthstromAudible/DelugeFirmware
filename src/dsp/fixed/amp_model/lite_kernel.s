@ Copyright © 2026 Synthstrom Audible Limited
@
@ This file is part of The Synthstrom Audible Deluge Firmware.
@ Licensed under the GNU General Public License v3 or later; see LICENSE.

@ The 3-channel amp model on the A9: a whole layer, 16 frames per pass, over planar history (one row per channel).
@
@ Everything a pass sums stays in registers: q4-q15 hold the int32 sums of 3 outputs x 16 frames, q2-q3 one input row and
@ q0-q1 the weights. The A9 issues a NEON load and a multiply in separate cycles, so what costs is the number of loads;
@ a store costs least with other work behind it, which is why the last ones are spread among the multiplies.
@
@ void layer(const LayerCall*), the fields loaded in one go:
@   r0 oldest tap        r1 packed weights   r2 row stride          r3 to the next tap's first row
@   r4 back to the first tap, one pass on    r5 model input         r6 head sums
@   r7 next layer input  r8 this layer input r9 next layer row stride
@   r10 16 - 2 * r9      r11 16 - 2 * r2     r12 passes
@ Strides are in bytes. The model input and every row are 16-byte aligned at the block start.

	.syntax unified
	.arch armv7-a
	.fpu neon
	.arm
	.text

@ sums += the row's 16 frames times one weight per output
.macro multiply_row w0, w1, w2
	vmlal.s16 q4, d4, \w0
	vmlal.s16 q5, d5, \w0
	vmlal.s16 q6, d6, \w0
	vmlal.s16 q7, d7, \w0
	vmlal.s16 q8, d4, \w1
	vmlal.s16 q9, d5, \w1
	vmlal.s16 q10, d6, \w1
	vmlal.s16 q11, d7, \w1
	vmlal.s16 q12, d4, \w2
	vmlal.s16 q13, d5, \w2
	vmlal.s16 q14, d6, \w2
	vmlal.s16 q15, d7, \w2
.endm

.macro row address, step, w0, w1, w2
	pld [r0, #64]
	vld1.16 {d4-d7}, [\address], \step
	multiply_row \w0, \w1, \w2
.endm

@ Five taps: 15 rows, on 15 weights per 32-byte load. The oldest taps may be unaligned; the newest never is.
.macro five_taps address, step
	vld1.16 {d0-d3}, [r1:64]!
	row r0, r2, d0[0], d0[1], d0[2]
	row r0, r2, d0[3], d1[0], d1[1]
	row r0, r3, d1[2], d1[3], d2[0]
	row r0, r2, d2[1], d2[2], d2[3]
	row r0, r2, d3[0], d3[1], d3[2]
	vld1.16 {d0-d3}, [r1:64]!
	row r0, r3, d0[0], d0[1], d0[2]
	row r0, r2, d0[3], d1[0], d1[1]
	row r0, r2, d1[2], d1[3], d2[0]
	row r0, r3, d2[1], d2[2], d2[3]
	row r0, r2, d3[0], d3[1], d3[2]
	vld1.16 {d0-d3}, [r1:64]!
	row r0, r2, d0[0], d0[1], d0[2]
	row r0, r3, d0[3], d1[0], d1[1]
	row \address, r2, d1[2], d1[3], d2[0]
	row \address, r2, d2[1], d2[2], d2[3]
	row \address, \step, d3[0], d3[1], d3[2]
.endm

@ head sum += rounded activation >> head shift, and the next vector's shift ahead of the store
.macro head_sum sum, next, z
	vld1.16 {d6-d7}, [r6:128]
	.ifnb \z
	vrshl.s16 \next, \z, q2
	.endif
	vqadd.s16 \sum, \sum, q3
	vst1.16 {\sum}, [r6:128]!
.endm

@ sums of 8 frames += one activation times its three output weights; `store` is a store that drains behind them
.macro mix_row low, high, w0, w1, w2, store:vararg
	vmlal.s16 q10, \low, \w0
	\store
	vmlal.s16 q11, \high, \w0
	vmlal.s16 q12, \low, \w1
	vmlal.s16 q13, \high, \w1
	vmlal.s16 q14, \low, \w2
	vmlal.s16 q15, \high, \w2
.endm

@ 8 frames' sums = (layer input << shift) + the 1x1 bias, one rounding for the lot
.macro residual shift
	vld1.16 {d22-d23}, [r8:128], r2
	vld1.16 {d26-d27}, [r8:128], r2
	vld1.16 {d30-d31}, [r8:128], r11
	vshll.s16 q10, d22, #\shift
	vshll.s16 q11, d23, #\shift
	vshll.s16 q12, d26, #\shift
	vshll.s16 q13, d27, #\shift
	vshll.s16 q14, d30, #\shift
	vshll.s16 q15, d31, #\shift
	vdup.32 q2, d2[1]
	vdup.32 q3, d3[0]
	vadd.i32 q10, q10, q2
	vadd.i32 q11, q11, q2
	vadd.i32 q12, q12, q3
	vadd.i32 q13, q13, q3
	vdup.32 q2, d3[1]
	vadd.i32 q14, q14, q2
	vadd.i32 q15, q15, q2
.endm

@ One layer. `align` is the layer output's scale against its input's, -1 to 2; `last` leaves out the 1x1 and the residual,
@ which nothing reads after the last layer; `rewind` is the bytes of weights a pass reads.
.macro layer name, taps, align, last, rewind
	.global \name
	.type \name, %function
	.balign 32
\name:
	push {r4-r11, lr}
	vpush {d8-d15}
	ldm r0, {r0-r12}
	.balign 32
1:
	@ bias + input mix
	vld1.16 {d0-d2}, [r1:64]!
	vld1.16 {d4-d7}, [r5:128]!
	vdup.32 q4, d0[0]
	vdup.32 q5, d0[0]
	vdup.32 q6, d0[0]
	vdup.32 q7, d0[0]
	vdup.32 q8, d0[1]
	vdup.32 q9, d0[1]
	vdup.32 q10, d0[1]
	vdup.32 q11, d0[1]
	vdup.32 q12, d1[0]
	vdup.32 q13, d1[0]
	vdup.32 q14, d1[0]
	vdup.32 q15, d1[0]
	multiply_row d2[0], d2[1], d2[2]

	@ the dilated convolution, oldest tap first
	.if \taps == 15
	five_taps r0, r3
	five_taps r0, r3
	five_taps r0:128, r4
	.else
	five_taps r0, r3
	vld1.16 {d0-d2}, [r1:64]!
	row r0:128, r2, d0[0], d0[1], d0[2]
	row r0:128, r2, d0[3], d1[0], d1[1]
	row r0:128, r4, d1[2], d1[3], d2[0]
	.endif
	vqrshrn.s32 d8, q4, #14
	vqrshrn.s32 d9, q5, #14
	vqrshrn.s32 d10, q6, #14
	vqrshrn.s32 d11, q7, #14
	vqrshrn.s32 d12, q8, #14
	vqrshrn.s32 d13, q9, #14
	vqrshrn.s32 d14, q10, #14
	vqrshrn.s32 d15, q11, #14
	vqrshrn.s32 d16, q12, #14
	vqrshrn.s32 d17, q13, #14
	vqrshrn.s32 d18, q14, #14
	vqrshrn.s32 d19, q15, #14

	@ leaky ReLU: max(z, z * slope). d0-d2[0] the 1x1 weights, d2[1] the slope, d2[1]-d3 as words the 1x1 bias
	vld1.16 {d0-d3}, [r1:64]!
	vqrdmulh.s16 q10, q4, d2[1]
	vqrdmulh.s16 q11, q5, d2[1]
	vqrdmulh.s16 q12, q6, d2[1]
	vqrdmulh.s16 q13, q7, d2[1]
	vqrdmulh.s16 q14, q8, d2[1]
	vqrdmulh.s16 q15, q9, d2[1]
	vmax.s16 q4, q4, q10
	vmax.s16 q5, q5, q11
	vmax.s16 q6, q6, q12
	vmax.s16 q7, q7, q13
	vmax.s16 q8, q8, q14
	vmax.s16 q9, q9, q15

	@ the head sum
	vld1.16 {d4[], d5[]}, [r1]
	vrshl.s16 q10, q4, q2
	head_sum q10, q11, q5
	head_sum q11, q12, q6
	head_sum q12, q13, q7
	head_sum q13, q14, q8
	head_sum q14, q15, q9
	head_sum q15

	.if \last
	sub r1, r1, #\rewind
	.else
	@ next input = this input + 1x1(activation): frames 0-7, then 8-15
	residual 14-(\align)
	mix_row d8, d9, d0[0], d0[1], d0[2]
	mix_row d12, d13, d0[3], d1[0], d1[1]
	mix_row d16, d17, d1[2], d1[3], d2[0]
	vqrshrn.s32 d8, q10, #14
	vqrshrn.s32 d9, q11, #14
	vqrshrn.s32 d12, q12, #14
	vqrshrn.s32 d13, q13, #14
	vqrshrn.s32 d16, q14, #14
	vqrshrn.s32 d17, q15, #14
	residual 14-(\align)
	mix_row d10, d11, d0[0], d0[1], d0[2], vst1.16 {d8-d9}, [r7:128], r9
	mix_row d14, d15, d0[3], d1[0], d1[1], vst1.16 {d12-d13}, [r7:128], r9
	mix_row d18, d19, d1[2], d1[3], d2[0], vst1.16 {d16-d17}, [r7:128], r10
	vqrshrn.s32 d10, q10, #14
	vqrshrn.s32 d11, q11, #14
	vqrshrn.s32 d14, q12, #14
	vqrshrn.s32 d15, q13, #14
	vst1.16 {d10-d11}, [r7:128], r9
	vqrshrn.s32 d18, q14, #14
	vqrshrn.s32 d19, q15, #14
	vst1.16 {d14-d15}, [r7:128], r9
	sub r1, r1, #\rewind
	vst1.16 {d18-d19}, [r7:128], r10
	.endif
	subs ip, ip, #1
	bne 1b
	vpop {d8-d15}
	pop {r4-r11, pc}
.endm

	layer amp_model_lite_6_down1, 6, -1, 0, 176
	layer amp_model_lite_6_same, 6, 0, 0, 176
	layer amp_model_lite_6_up1, 6, 1, 0, 176
	layer amp_model_lite_6_up2, 6, 2, 0, 176
	layer amp_model_lite_15_down1, 15, -1, 0, 344
	layer amp_model_lite_15_same, 15, 0, 0, 344
	layer amp_model_lite_15_up1, 15, 1, 0, 344
	layer amp_model_lite_15_up2, 15, 2, 0, 344
	layer amp_model_lite_last, 6, 0, 1, 176

@ The table the C++ side picks a layer from: 6 taps by scale, 15 taps by scale, then the last layer.
	.section .rodata
	.balign 4
	.global kAmpModelLiteLayers
kAmpModelLiteLayers:
	.word amp_model_lite_6_down1, amp_model_lite_6_same, amp_model_lite_6_up1, amp_model_lite_6_up2
	.word amp_model_lite_15_down1, amp_model_lite_15_same, amp_model_lite_15_up1, amp_model_lite_15_up2
	.word amp_model_lite_last
	.text

@ One tap of the output filter: 8 frames, into a pair of sums
.macro filter_tap sum, low, high, weight
	.ifc \sum, a
	vmlal.s16 q8, \low, \weight
	vmlal.s16 q9, \high, \weight
	.endif
	.ifc \sum, b
	vmlal.s16 q10, \low, \weight
	vmlal.s16 q11, \high, \weight
	.endif
	.ifc \sum, c
	vmlal.s16 q12, \low, \weight
	vmlal.s16 q13, \high, \weight
	.endif
.endm

@ One head sum's 16 taps. The frames are q4-q6, the first one unused; each tap's window is cut one tap ahead of its
@ multiplies, and the taps go round three pairs of sums, so none waits for the last. x, y and z are that round's order.
.macro filter_row step, x, y, z
	vld1.16 {d0-d3}, [r2:128]!
	vld1.16 {d8-d11}, [r0:128]!
	vld1.16 {d12-d13}, [r0:128], \step
	vext.16 q7, q4, q5, #1
	vext.16 q14, q4, q5, #2
	filter_tap \x, d14, d15, d0[0]
	vext.16 q15, q4, q5, #3
	filter_tap \y, d28, d29, d0[1]
	vext.16 q7, q4, q5, #4
	filter_tap \z, d30, d31, d0[2]
	vext.16 q14, q4, q5, #5
	filter_tap \x, d14, d15, d0[3]
	vext.16 q15, q4, q5, #6
	filter_tap \y, d28, d29, d1[0]
	vext.16 q7, q4, q5, #7
	filter_tap \z, d30, d31, d1[1]
	filter_tap \x, d14, d15, d1[2]
	vext.16 q15, q5, q6, #1
	filter_tap \y, d10, d11, d1[3]
	vext.16 q7, q5, q6, #2
	filter_tap \z, d30, d31, d2[0]
	vext.16 q14, q5, q6, #3
	filter_tap \x, d14, d15, d2[1]
	vext.16 q15, q5, q6, #4
	filter_tap \y, d28, d29, d2[2]
	vext.16 q7, q5, q6, #5
	filter_tap \z, d30, d31, d2[3]
	vext.16 q14, q5, q6, #6
	filter_tap \x, d14, d15, d3[0]
	vext.16 q15, q5, q6, #7
	filter_tap \y, d28, d29, d3[1]
	filter_tap \z, d30, d31, d3[2]
	filter_tap \x, d12, d13, d3[3]
.endm

@ void output(const int16_t* x, intptr_t stride, const int16_t weights[3][16], int16_t* y, const int32_t bias_shift[2])
@ The 16-tap filter over the three head sums, 8 frames per pass, 16 passes. x is 16 frames before the block, aligned.
	.global amp_model_lite_output
	.type amp_model_lite_output, %function
	.balign 32
amp_model_lite_output:
	push {r4-r11, lr}
	vpush {d8-d15}
	ldr ip, [sp, #100]
	vld1.32 {d4[], d5[]}, [ip]!
	vld1.32 {d6[], d7[]}, [ip]
	mov ip, #16
	rsb r4, r1, #0
	sub r4, r4, r1
	sub r4, r4, #16
	sub r1, r1, #32
1:
	vmov q8, q2
	vmov q9, q2
	vmov.i32 q10, #0
	vmov.i32 q11, #0
	vmov.i32 q12, #0
	vmov.i32 q13, #0
	filter_row r1, a, b, c
	filter_row r1, b, c, a
	filter_row r4, c, a, b
	vadd.i32 q8, q8, q10
	vadd.i32 q9, q9, q11
	sub r2, r2, #96
	vadd.i32 q8, q8, q12
	vadd.i32 q9, q9, q13
	vrshl.s32 q8, q8, q3
	vrshl.s32 q9, q9, q3
	vqmovn.s32 d16, q8
	vqmovn.s32 d17, q9
	subs ip, ip, #1
	vst1.16 {d16-d17}, [r3]!
	bne 1b
	vpop {d8-d15}
	pop {r4-r11, pc}
