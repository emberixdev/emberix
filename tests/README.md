# tests

Host-side unit tests (`make test`), built with `-fsanitize=address,undefined`:
printf engine, memory-map normaliser (+ randomized invariants), ACPI parser (+ corruption fuzz),
boot-protocol parsers for both firmware paths, and boot ABI layout.
`make test-qemu` (needs QEMU + OVMF) boots both firmware paths and checks the serial log.
