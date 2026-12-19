# Limine framebuffer to PCI BAR association

The kernel now exposes the accepted Limine framebuffer's verified physical
`[base, base + byte_size)` range through
`framebuffer_get_physical_range()`. `framebuffer_init()` accepts the descriptor
only after validating its dimensions and pitch, translating the full HHDM
virtual span back to physical memory, and checking the complete span against
the boot memory map.

After the segment-0 PCI topology is validated, `pci_find_unique_framebuffer_bar_match()`
checks assigned memory BARs on the reachable topology. It sizes only BARs whose
assigned base is at or below the framebuffer start, then requires the entire
framebuffer interval to fit within a BAR and exactly one complete result.
Unknown header types, failed/incomplete sizing, failed restore verification,
or MCFG nonzero segments that this scanner does not enumerate make the result
`UNKNOWN`. Zero or multiple matches also produce `UNKNOWN`.

BAR sizing uses the existing `pci_bar_info()` procedure: it temporarily clears
that function's PCI I/O and Memory Space Decode bits and writes the standard BAR
sizing pattern, then verifies the original BAR and PCI Command value were
restored. This can briefly affect CPU access through that BAR. It does not
enable Bus Master, alter GPU MMIO registers, start an engine, or transfer
display ownership. Linux's PCI probe follows the same size-mask procedure in
[`__pci_size_bars()`](https://github.com/torvalds/linux/blob/master/drivers/pci/probe.c#L2400).
A failed restoration is logged and prevents a unique result.

A unique result proves only that one scanned PCI memory BAR completely covers
the framebuffer physical range. It does not prove that function currently
drives scanout, that firmware relinquished it, or that the OS owns the display
engine. `UNKNOWN` means attribution was not proven; it must not be read as “the
display is not GPU-driven.” This is a display-handoff prerequisite only, not a
handoff implementation.
