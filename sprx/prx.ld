/* prx.ld - link script for sabertemp.sprx.
 *
 * Modelled on the SDK's lv2.ld but reduced to what a PRX needs:
 * two LOAD segments (RX then RW) linked at base 0, with the module
 * info first and the lib.ent / lib.stub ranges the SDK's lv2-sprx.o
 * CRT and prx_glue.S rely on. sprx/make_sprx.py rebuilds the file
 * layout afterwards (PRX type, p_paddr, PPURELA segment), so this
 * script only has to fix section order and virtual addresses.
 */
OUTPUT_FORMAT("elf64-powerpc", "elf64-powerpc", "elf64-powerpc")
OUTPUT_ARCH(powerpc:common64)

PHDRS
{
	text PT_LOAD FLAGS(0x01 | 0x04);
	data PT_LOAD FLAGS(0x02 | 0x04);
}

SECTIONS
{
	. = 0x00000000;

	.sys_proc_module_info : { KEEP(*(.sys_proc_module_info)) } :text

	.text : {
		*(.text .text.* .gnu.linkonce.t.*)
		*(.sfpr .glink)
		*(.stub)
	} :text
	.sceStub.text : {
		*(.sceStub.text)
		*(SORT(.sceStub.text.*))
	} :text

	/* the specific .rodata.sce* statements must come BEFORE the
	 * general .rodata one: its .rodata.* wildcard would otherwise
	 * swallow the FNID/VNID tables the loader walks by address */
	.rodata.sceResident : { KEEP(*(.rodata.sceResident)) } :text
	.rodata.sceFNID : { KEEP(*(.rodata.sceFNID .rodata.sceFNID.*)) } :text
	.rodata.sceVNID : { KEEP(*(.rodata.sceVNID .rodata.sceVNID.*)) } :text
	.rodata.sceTNID : { KEEP(*(.rodata.sceTNID .rodata.sceTNID.*)) } :text
	.rodata.sceVStub : {
		KEEP(*(.rodata.sceVStub))
		KEEP(*(SORT(.rodata.sceVStub.*)))
	} :text
	.rodata : { *(.rodata .rodata.* .gnu.linkonce.r.*) } :text

	.prx_opd32 : { KEEP(*(.prx_opd32)) } :text

	PROVIDE(__libentstart = .);
	.lib.ent.top : { KEEP(*(.lib.ent.top)) } :text
	.lib.ent : { KEEP(*(.lib.ent)) } :text
	.lib.ent.btm : { KEEP(*(.lib.ent.btm)) } :text
	PROVIDE(__libentend = .);

	PROVIDE(__libstubstart = .);
	.lib.stub.top : { KEEP(*(.lib.stub.top)) } :text
	.lib.stub : { KEEP(*(.lib.stub)) } :text
	.lib.stub.btm : { KEEP(*(.lib.stub.btm)) } :text
	PROVIDE(__libstubend = .);

	.sys_proc_prx_param : { KEEP(*(.sys_proc_prx_param)) } :text

	/* dynamic-linking leftovers of the -shared link: carried
	 * along inertly inside the text segment; the PRX loader
	 * never reads them (it uses the module info + PPURELA). */
	.hash : { *(.hash) } :text
	.gnu.hash : { *(.gnu.hash) } :text
	.dynsym : { *(.dynsym) } :text
	.dynstr : { *(.dynstr) } :text
	.dynamic : { *(.dynamic) } :text
	.rela.dyn : { *(.rela.dyn) } :text
	.rela.plt : { *(.rela.plt) } :text

	. = ALIGN(0x100);

	.data.sceFStub : {
		KEEP(*(.data.sceFStub))
		KEEP(*(SORT(.data.sceFStub.*)))
	} :data
	.toc1 : { *(.toc1) } :data
	.opd : { KEEP(*(.opd)) } :data
	.branch_lt : { *(.branch_lt) } :data
	.got : { *(.got .toc) } :data
	.toc.sceStub : {
		KEEP(*(.toc.sceStub))
		KEEP(*(SORT(.toc.sceStub.*)))
	} :data
	.data.rel.ro : { *(.data.rel.ro.local*) *(.data.rel.ro*) } :data
	.data : { *(.data .data.* .gnu.linkonce.d.*) } :data
	.data1 : { *(.data1) } :data
	.sdata : { *(.sdata .sdata.* .gnu.linkonce.s.*) } :data
	.plt : { *(.plt) } :data

	_edata = .;
	__bss_start = .;
	.sbss : {
		*(.sbss .sbss.* .gnu.linkonce.sb.*)
		*(.scommon)
	} :data
	.bss : {
		*(.bss .bss.* .gnu.linkonce.b.*)
		*(COMMON)
		. = ALIGN(8);
	} :data
	_end = .;
	PROVIDE(end = .);

	/DISCARD/ : {
		*(.eh_frame) *(.gcc_except_table) *(.comment)
		*(.note) *(.note.GNU-stack) *(.gnu.attributes)
		*(.debug*) *(.stab) *(.stabstr)
		*(.interp) *(.gnu.version) *(.gnu.version_d) *(.gnu.version_r)
	}
}
