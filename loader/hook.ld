ENTRY(resident_entry)
SECTIONS
{
  . = 0x80025040;
  .text : {
    *(.text.entry)
    . = 0x40;
    *(.text.setdma)
    *(.text)
    *(.text.*)
  }
  .rodata : { *(.rodata*) }
  .data : { *(.data*) }
  .bss : { *(.bss*) }
}
