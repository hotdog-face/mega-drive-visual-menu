/* The FM songs' drum kit (assets/fm/samples.bin, md-music's tools/mksamples.py),
 * read by the Z80 through its 32 KB bank window: aligned to a bank, and laid
 * out so no sample crosses one. Linked last, so the padding is at the end. */
	.section .rodata.zzkit,"a"
	.balign	32768
	.global	fm_kit
fm_kit:
	.incbin	"../assets/fm/samples.bin"
