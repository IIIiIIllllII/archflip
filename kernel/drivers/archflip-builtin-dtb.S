/* SPDX-License-Identifier: GPL-2.0-only */
/* archflip bring-up: built-in mainline DTB for samsung-b2q */
	.section .rodata, "a"
	.balign 8
	.global __archflip_dtb_start
__archflip_dtb_start:
	.incbin CONFIG_ARM64_ARCHFLIP_BUILTIN_DTB_PATH
	.global __archflip_dtb_end
__archflip_dtb_end:
