PHDRS
{
	text PT_LOAD FLAGS(5);
	relro_load PT_LOAD FLAGS(6);
	data PT_LOAD FLAGS(6);
	dynamic PT_DYNAMIC FLAGS(6);
	tls PT_TLS FLAGS(4);
	eh_frame_hdr PT_GNU_EH_FRAME FLAGS(4);
	relro PT_GNU_RELRO FLAGS(4);
}

SECTIONS
{
	# Combine text, rodata, and eh_frame stuff
	# In case you'll ever need to get the base address of eboot.bin, you can use the &__text_start symbol.
	# No need to go through libkernel for that.
	.text : ALIGN(0x4000) {
		__text_start = .;
		# "/libexec/ld-elf.so.1"
		QUAD(0x6365786562696C2F);
		QUAD(0x2E666C652D646C2F);
		QUAD(0x00000000312E6F73);
		QUAD(0x0000000000000000);

		# original .text
		*(.text .text.*)
	} :text

    # Since we lack a proper POSIX dladdr() on a PS4, we define these global symbols
    # For libunwind's bare metal compilation mode.
    # That's way better than going through libkernel... ;-;
	.eh_frame : {
	   __eh_frame_start = .;
	   KEEP(*(.eh_frame))
	   __eh_frame_end = .;
	} :text

	# Keep .eh_frame_hdr BEFORE .rodata so orphan read-only sections (.dynsym,
	# .dynstr, .rela.dyn, etc.) inherit :text from .rodata instead of :eh_frame_hdr.
	.eh_frame_hdr : {
	   __eh_frame_hdr_start = .;
	   KEEP(*(.eh_frame_hdr))
	   __eh_frame_hdr_end = .;
	} :text :eh_frame_hdr

	.rodata : ALIGN(0x10) {
		*(.rodata .rodata.*)
		*(.gcc_except_table .gcc_except_table.*)
	} :text

	.data.rel.ro : ALIGN(0x4000) {
	   __data_relro_start = .;
	   KEEP(*(.data.rel.ro .data.rel.ro.*))
	   __data_relro_end = .;
	} :relro_load :relro

	.init_array : {
		*(.init_array);
	} :relro_load :relro

	.dynamic : {
		*(.dynamic);
	} :relro_load :relro :dynamic

	.got : ALIGN(8) {
		*(.got)
	} :relro_load :relro

	.got.plt : ALIGN(8) {
		*(.got.plt)
	} :relro_load :relro

	.data.sce_process_param : ALIGN(0x4000) {
		KEEP(*(.data.sce_process_param))
	} :data

	.data.sce_module_param : ALIGN(0x4000) {
		KEEP(*(.data.sce_module_param))
	} :data

	# Explicit :data :tls prevents ld.lld from emitting a second PT_GNU_RELRO
	# for non-empty .tdata (which crashes OpenOrbis create-fself).
	.tdata : ALIGN(0x40) {
		*(.tdata .tdata.*)
	} :data :tls

	.tbss : ALIGN(0x40) {
		*(.tbss .tbss.*)
	} :data :tls

	. = ALIGN(ADDR(.tbss) + SIZEOF(.tbss), 0x40);

	.data : {
		*(.data .data.*)
		# Pad .data end to 4 KiB so create-fself's p_memsz = p_filesz + ALIGN16(.bss.Size)
		# never truncates .bss due to an inter-section alignment gap.
		. = ALIGN(0x1000);
	} :data

	.bss : {
		*(.bss .bss.*)
		*(COMMON)
	} :data

	# Force .got.plt to appear, because SPRX requires a valid .got.plt.
	/DISCARD/ : {
		QUAD(_GLOBAL_OFFSET_TABLE_)
	}
}
