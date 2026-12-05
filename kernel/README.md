# kernel

| dir | contents |
|-----|----------|
| `arch/x86_64` | entry stub, GDT/TSS, IDT + 256 ISR stubs, serial, PIT-calibrated TSC, CPUID, port I/O (the HAL boundary) |
| `console`     | framebuffer text console, serial multiplexer, generated 8x16 font |
| `core`        | boot-protocol front end, memory-map normaliser, ACPI parser, panic |
| `lib`         | `mem*`/`str*`, allocation-free `printf` engine |
