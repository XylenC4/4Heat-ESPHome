ENTRY(Reset_Handler)

MEMORY
{
  FLASH (rx)  : ORIGIN = 0x00000000, LENGTH = 0x2000   /* 8 KiB bootloader */
  RAM   (rwx) : ORIGIN = 0x20000000, LENGTH = 0x8000
}

__stack_top = 0x20007C00;

SECTIONS
{
  .text 0x00000000 :
  {
    KEEP(*(.vectors))
    *(.text*)
    *(.rodata*)
    . = ALIGN(4);
  } > FLASH

  .bss (NOLOAD) : { *(.bss*) *(COMMON) } > RAM
}
