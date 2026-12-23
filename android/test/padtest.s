@ padtest.gba, a tiny GBA program for testing, so that no game is needed.
@
@ The screen is dark blue. While keys are held the colour is made of them:
@     red   = Right, Left, Up, Down   (bits 4-7 of the keys)
@     green = A, B, Select, Start     (bits 0-3)
@     blue  = R, L                    (bits 8-9)
@ The number of starts is counted in the battery RAM, which makes a .sav file appear
@ next to the ROM. There is no sound.
@
@     arm-none-eabi-as -mcpu=arm7tdmi -o p.o padtest.s
@     arm-none-eabi-objcopy -O binary p.o padtest.gba
	.arm
	b    start
	.space 0xA0 - 4
	.ascii "PADTEST\0\0\0\0\0PADT00"
	.byte 0x96
	.space 0xBD - 0xB3
	.byte 0xB3                      @ sum of the header
	.space 0xC0 - 0xBE
start:
	mov  r0, #0x04000000            @ registers
	mov  r3, #0x05000000            @ palette
	mov  r2, #0x0E000000            @ battery RAM
	mov  r1, #0
	strh r1, [r0]                   @ screen on, no layers
	ldrb r1, [r2]
	add  r1, r1, #1
	strb r1, [r2]
frame:
	ldrh r1, [r0, #6]               @ until line 160
	cmp  r1, #160
	bne  frame
	add  r4, r0, #0x130
	ldrh r1, [r4]
	mvn  r1, r1, lsl #22            @ keys are 0 while they are held
	movs r1, r1, lsr #22
	moveq r5, #0x2C00
	beq  show
	and  r5, r1, #0xF0
	mov  r5, r5, lsr #3
	and  r6, r1, #0x0F
	orr  r5, r5, r6, lsl #6
	and  r6, r1, #0x300
	orr  r5, r5, r6, lsl #5
show:
	strh r5, [r3]
wait:
	ldrh r1, [r0, #6]
	cmp  r1, #160
	beq  wait
	b    frame
	.balign 1024
