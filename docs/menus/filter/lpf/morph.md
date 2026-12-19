State-variable filter morph. Controls morphing between low-pass and high-pass.

A value of 0 means fully low-pass, while a value of 50 represents fully high-pass.

In the SID filters it picks the mix of the chip's outputs instead: LP at 0, then LP+BP, BP, BP+HP, HP, HP+LP (a
notch), and all three at 50, crossfading between neighbours.

