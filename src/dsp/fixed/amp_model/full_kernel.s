@ Copyright © 2026 Synthstrom Audible Limited
@
@ This file is part of The Synthstrom Audible Deluge Firmware.
@ Licensed under the GNU General Public License v3 or later; see LICENSE.

@ The 8-channel amp model on the A9: a whole layer, 4 frames per pass, the channels of a frame side by side (16 bytes).
@
@ q8-q15 hold the int32 sums of 4 frames x 8 outputs, q0-q3 four frames of input and q4-q7 the weights. A frame is one
@ quadword, so every tap of every dilation is aligned. The stores are spread out: each drains behind other work.
@
@ void layer(const LayerCall*), the fields loaded in one go:
@   r0 oldest tap        r1 packed weights   r2 unused              r3 tap step - 32
@   r4 back to the first tap, one pass on    r5 model input         r6 head sums
@   r7 next layer input  r8 this layer input r9 passes
@ Strides are in bytes. Everything is 16-byte aligned at the block start.

	.syntax unified
	.arch armv7-a
	.fpu neon
	.arm
	.text

@ 4 frames' sums += one input channel (a lane of x0-x3) times its 8 output weights
.macro multiply_channel low, high, x0, x1, x2, x3, lane
	vmlal.s16 q8, \low, \x0[\lane]
	vmlal.s16 q9, \high, \x0[\lane]
	vmlal.s16 q10, \low, \x1[\lane]
	vmlal.s16 q11, \high, \x1[\lane]
	vmlal.s16 q12, \low, \x2[\lane]
	vmlal.s16 q13, \high, \x2[\lane]
	vmlal.s16 q14, \low, \x3[\lane]
	vmlal.s16 q15, \high, \x3[\lane]
.endm

.macro multiply_half x0, x1, x2, x3
	vld1.16 {d8-d11}, [r1:128]!
	vld1.16 {d12-d15}, [r1:128]!
	multiply_channel d8, d9, \x0, \x1, \x2, \x3, 0
	multiply_channel d10, d11, \x0, \x1, \x2, \x3, 1
	multiply_channel d12, d13, \x0, \x1, \x2, \x3, 2
	multiply_channel d14, d15, \x0, \x1, \x2, \x3, 3
.endm

@ sums += 8x8 weights times the frames in q0-q3: channels 0-3, then 4-7
.macro multiply_matrix
	multiply_half d0, d2, d4, d6
	multiply_half d1, d3, d5, d7
.endm

.macro tap step
	vld1.16 {d0-d3}, [r0:128]!
	vld1.16 {d4-d7}, [r0:128], \step
	multiply_matrix
.endm

@ One layer. `align` is the layer output's scale against its input's, -1 to 2; `last` leaves out the 1x1 and the residual,
@ which nothing reads after the last layer.
.macro layer name, taps, align, last
	.global \name
	.type \name, %function
	.balign 32
\name:
	push {r4-r11, lr}
	vpush {d8-d15}
	ldm r0, {r0-r9}
	.balign 32
1:
	@ bias + input mix
	vld1.16 {d8-d11}, [r1:128]!
	vld1.16 {d12-d13}, [r1:128]!
	vld1.16 {d0}, [r5:64]!
	vmov q8, q4
	vmov q9, q5
	vmov q10, q4
	vmov q11, q5
	vmov q12, q4
	vmov q13, q5
	vmov q14, q4
	vmov q15, q5
	vmlal.s16 q8, d12, d0[0]
	vmlal.s16 q9, d13, d0[0]
	vmlal.s16 q10, d12, d0[1]
	vmlal.s16 q11, d13, d0[1]
	vmlal.s16 q12, d12, d0[2]
	vmlal.s16 q13, d13, d0[2]
	vmlal.s16 q14, d12, d0[3]
	vmlal.s16 q15, d13, d0[3]

	@ the dilated convolution, oldest tap first
	.rept \taps-1
	pld [r0, #128]
	pld [r0, #160]
	tap r3
	.endr
	tap r4
	vqrshrn.s32 d0, q8, #13
	vqrshrn.s32 d1, q9, #13
	vqrshrn.s32 d2, q10, #13
	vqrshrn.s32 d3, q11, #13
	vqrshrn.s32 d4, q12, #13
	vqrshrn.s32 d5, q13, #13
	vqrshrn.s32 d6, q14, #13
	vqrshrn.s32 d7, q15, #13

	@ leaky ReLU: max(z, z * slope). q4 the slope, q5 the head shift
	vld1.16 {d8-d11}, [r1:128]!
	vqrdmulh.s16 q8, q0, q4
	vqrdmulh.s16 q9, q1, q4
	vqrdmulh.s16 q10, q2, q4
	vqrdmulh.s16 q11, q3, q4
	vmax.s16 q0, q0, q8
	vmax.s16 q1, q1, q9
	vmax.s16 q2, q2, q10
	vmax.s16 q3, q3, q11

	@ head sum += rounded activation >> head shift
	vrshl.s16 q8, q0, q5
	vrshl.s16 q9, q1, q5
	vld1.16 {d24-d27}, [r6:128]!
	vld1.16 {d28-d31}, [r6:128]
	sub r6, r6, #32
	vqadd.s16 q8, q8, q12
	vqadd.s16 q9, q9, q13
	vrshl.s16 q6, q2, q5
	vst1.16 {d16-d17}, [r6:128]!
	vrshl.s16 q7, q3, q5
	vqadd.s16 q6, q6, q14
	vst1.16 {d18-d19}, [r6:128]!
	vqadd.s16 q7, q7, q15
	.if \last
	vst1.16 {d12-d13}, [r6:128]!
	vst1.16 {d14-d15}, [r6:128]!
	.else
	@ next input = this input + 1x1(activation), one rounding for the lot
	vld1.16 {d18-d19}, [r8:128]!
	vld1.16 {d22-d23}, [r8:128]!
	vld1.16 {d26-d27}, [r8:128]!
	vld1.16 {d30-d31}, [r8:128]!
	vst1.16 {d12-d13}, [r6:128]!
	vld1.16 {d8-d11}, [r1:128]!
	vshll.s16 q8, d18, #13-(\align)
	vshll.s16 q9, d19, #13-(\align)
	vshll.s16 q10, d22, #13-(\align)
	vshll.s16 q11, d23, #13-(\align)
	vst1.16 {d14-d15}, [r6:128]!
	vshll.s16 q12, d26, #13-(\align)
	vshll.s16 q13, d27, #13-(\align)
	vshll.s16 q14, d30, #13-(\align)
	vshll.s16 q15, d31, #13-(\align)
	vadd.i32 q8, q8, q4
	vadd.i32 q9, q9, q5
	vadd.i32 q10, q10, q4
	vadd.i32 q11, q11, q5
	vadd.i32 q12, q12, q4
	vadd.i32 q13, q13, q5
	vadd.i32 q14, q14, q4
	vadd.i32 q15, q15, q5
	multiply_matrix
	vqrshrn.s32 d0, q8, #13
	vqrshrn.s32 d1, q9, #13
	vqrshrn.s32 d2, q10, #13
	vqrshrn.s32 d3, q11, #13
	vst1.16 {d0-d1}, [r7:128]!
	vqrshrn.s32 d4, q12, #13
	vqrshrn.s32 d5, q13, #13
	vst1.16 {d2-d3}, [r7:128]!
	vqrshrn.s32 d6, q14, #13
	vqrshrn.s32 d7, q15, #13
	vst1.16 {d4-d5}, [r7:128]!
	vst1.16 {d6-d7}, [r7:128]!
	.endif

	@ back to the layer's first weight; an immediate reaches 1008
	.if \taps == 15
	sub r1, r1, #1008
	sub r1, r1, #1008
	sub r1, r1, #144
	.elseif \last
	sub r1, r1, #848
	.else
	sub r1, r1, #1008
	.endif
	subs r9, r9, #1
	bne 1b
	vpop {d8-d15}
	pop {r4-r11, pc}
.endm

	layer amp_model_full_6_down1, 6, -1, 0
	layer amp_model_full_6_same, 6, 0, 0
	layer amp_model_full_6_up1, 6, 1, 0
	layer amp_model_full_6_up2, 6, 2, 0
	layer amp_model_full_15_down1, 15, -1, 0
	layer amp_model_full_15_same, 15, 0, 0
	layer amp_model_full_15_up1, 15, 1, 0
	layer amp_model_full_15_up2, 15, 2, 0
	layer amp_model_full_last, 6, 0, 1

@ The table the C++ side picks a layer from: 6 taps by scale, 15 taps by scale, then the last layer.
	.section .rodata
	.balign 4
	.global kAmpModelFullLayers
kAmpModelFullLayers:
	.word amp_model_full_6_down1, amp_model_full_6_same, amp_model_full_6_up1, amp_model_full_6_up2
	.word amp_model_full_15_down1, amp_model_full_15_same, amp_model_full_15_up1, amp_model_full_15_up2
	.word amp_model_full_last
	.text

@ One tap of the output filter for 4 frames: `newest` is loaded, the other three are the last taps'
.macro filter_tap newest_low, newest_high, x0, x1, x2, x3, y0, y1, y2, y3, low, high
	vld1.16 {\newest_low-\newest_high}, [r0:128]!
	vmlal.s16 q8, \x0, \low
	vmlal.s16 q9, \x1, \low
	vmlal.s16 q10, \x2, \low
	vmlal.s16 q11, \x3, \low
	vmlal.s16 q8, \y0, \high
	vmlal.s16 q9, \y1, \high
	vmlal.s16 q10, \y2, \high
	vmlal.s16 q11, \y3, \high
.endm

@ void output(const int16_t (*x)[8], const int16_t weights[16][8], int16_t* y, const int32_t bias_shift[2])
@ The 16-tap filter over the eight head sums, 4 frames per pass, 32 passes. x is 15 frames before the block.
	.global amp_model_full_output
	.type amp_model_full_output, %function
	.balign 32
amp_model_full_output:
	push {r4-r11, lr}
	vpush {d8-d15}
	vld1.32 {d4[], d5[]}, [r3]!
	vld1.32 {d6[], d7[]}, [r3]
	mov ip, #32
1:
	vmov.i32 q8, #0
	vmov.i32 q9, #0
	vmov.i32 q10, #0
	vmov.i32 q11, #0
	vld1.16 {d24-d25}, [r0:128]!
	vld1.16 {d26-d27}, [r0:128]!
	vld1.16 {d28-d29}, [r0:128]!
	.rept 4
	vld1.16 {d0-d3}, [r1:128]!
	filter_tap d30, d31, d24, d26, d28, d30, d25, d27, d29, d31, d0, d1
	filter_tap d24, d25, d26, d28, d30, d24, d27, d29, d31, d25, d2, d3
	vld1.16 {d0-d3}, [r1:128]!
	filter_tap d26, d27, d28, d30, d24, d26, d29, d31, d25, d27, d0, d1
	filter_tap d28, d29, d30, d24, d26, d28, d31, d25, d27, d29, d2, d3
	.endr
	sub r1, r1, #256
	sub r0, r0, #240
	vpadd.i32 d16, d16, d17
	vpadd.i32 d17, d18, d19
	vpadd.i32 d18, d20, d21
	vpadd.i32 d19, d22, d23
	vpadd.i32 d16, d16, d17
	vpadd.i32 d17, d18, d19
	vadd.i32 q8, q8, q2
	vrshl.s32 q8, q8, q3
	vqmovn.s32 d16, q8
	subs ip, ip, #1
	vst1.16 {d16}, [r2:64]!
	bne 1b
	vpop {d8-d15}
	pop {r4-r11, pc}
