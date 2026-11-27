/* prx_glue.S - PRX module glue for sabertemp.sprx.
 *
 * Replaces the Sony SDK's SYS_MODULE_INFO / SYS_MODULE_START /
 * SYS_MODULE_STOP macros, which this PSL1GHT install does not ship.
 * The layouts below are the ones the lv2 PRX loader parses
 * (cross-checked against RPCS3's ppu_load_prx implementation and
 * the psdevwiki PRX documentation):
 *
 * 1. .sys_proc_module_info - the 0x34-byte module info. The loader
 *    finds it at the first LOAD segment's p_paddr (sprx/make_sprx.py
 *    sets that field to this structure's file offset):
 *      u16 attributes, u8 version[2], char name[28],
 *      u32 toc, u32 exports_start, u32 exports_end,
 *      u32 imports_start, u32 imports_end
 *    The toc word is left zero here: make_sprx.py patches in the
 *    real TOC base (read out of sabertemp_start's compiled
 *    descriptor) and emits the matching relocation for it.
 *
 * 2. .lib.ent - one "management" export entry (attributes 0x8000),
 *    the module's own entry: its FNID table carries the loader's
 *    start/stop ids 0xbc9a0086 / 0xab779874 and its address table
 *    points at the 32-bit descriptors below.
 *
 * 3. .prx_opd32 - 32-bit function descriptors {code, toc} for
 *    sabertemp_start / sabertemp_stop. PRX descriptors are 32-bit
 *    pairs, unlike the 64-bit OPDs ppu-gcc emits, so make_sprx.py
 *    patches these two from the compiled functions' descriptors
 *    and emits their relocations.
 */

	.section .sys_proc_module_info, "a"
	.balign 4
	.globl __st_module_info
__st_module_info:
	.short 0			/* attributes */
	.byte 1, 0			/* version 1.0 */
	.ascii "sabertemp"
	.zero 19			/* name field is 28 bytes; last byte = info version 0 */
	.long 0				/* toc - patched by make_sprx.py */
	.long __libentstart		/* exports_start */
	.long __libentend		/* exports_end */
	.long __libstubstart		/* imports_start */
	.long __libstubend		/* imports_end */

	.section .lib.ent, "a"
	.balign 4
	.globl __st_mgmt_entry
__st_mgmt_entry:
	.byte 0x2c			/* size of this entry */
	.byte 0				/* reserved */
	.short 1			/* version */
	.short 0x8000			/* attributes: PRX management functions */
	.short 2			/* num_func: start + stop */
	.short 0			/* num_var */
	.short 0			/* num_tlsvar */
	.byte 0				/* info_hash */
	.byte 0				/* info_tlshash */
	.short 0			/* reserved */
	.long __st_modname		/* name */
	.long __st_mgmt_fnid		/* nids */
	.long __st_mgmt_addr		/* addrs */
	.long 0				/* vnids */
	.long 0				/* vstubs */
	.long 0				/* unk4 */
	.long 0				/* unk5 */

	.section .rodata, "a"
	.balign 4
__st_modname:
	.asciz "sabertemp"
	.balign 4
	.globl __st_mgmt_fnid
__st_mgmt_fnid:
	.long 0xbc9a0086		/* module start */
	.long 0xab779874		/* module stop */
	.globl __st_mgmt_addr
__st_mgmt_addr:
	.long __st_opd32_start
	.long __st_opd32_stop

	.section .prx_opd32, "a"
	.balign 4
	.globl __st_opd32_start
__st_opd32_start:
	.long 0, 0			/* {code, toc} - patched by make_sprx.py */
	.globl __st_opd32_stop
__st_opd32_stop:
	.long 0, 0			/* {code, toc} - patched by make_sprx.py */
