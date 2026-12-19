# Intel A7A8 GT forcewake service

`scripts/build-intel-i915-gt-service.ps1` builds an opt-in Ring 3 service for
PCI `8086:A7A8`. Its manifest grants exactly two read-only, non-overlapping
one-page BAR0 mappings. It grants no writable GPU MMIO page:

| BAR0 page | Register | Use |
| ---: | ---: | --- |
| 0 | `0xD84` | Render forcewake ACK |
| 2 | `0x206C` | RCS0 `RING_INSTDONE` status |

The service requests masked writes through `SYS_I915_FORCEWAKE_UPDATE`. The
kernel accepts only the two documented request bits (bit 0 and fallback bit
15) at BAR0+`0xA278`, after rechecking the owned Device capability, exact PCI
identity/class, and BAR range. It maps the single register in kernel space and
does not expose that writable mapping to Ring 3.

Upstream Linux lists `A7A8` in `INTEL_RPLP_IDS` and maps RPL-P to the Alder
Lake-P Gen12 device description, whose engine mask includes `RCS0`. The Gen12
forcewake table classifies `0x2000..0x26FF` as `FORCEWAKE_RENDER`. The upstream
register definitions name the render request and ACK registers
`FORCEWAKE_RENDER_GEN9` (`0xA278`) and `FORCEWAKE_ACK_RENDER_GEN9` (`0xD84`),
with kernel request/ACK bit 0 and fallback bit 15. The upstream uncore code
performs masked set/clear writes, waits for an initial clear ACK, requests
forcewake, waits for the set ACK, and drops the request. Its fallback path
pulses bit 15 if the primary ACK does not arrive. The Gen8+ engine status
reader uses `RING_INSTDONE(mmio_base)` for RCS0; for this Raptor Lake-P mapping,
the render ring base is `0x2000`, so the status register is `0x206C`.

Primary references:

- [i915 PCI device IDs](https://github.com/torvalds/linux/blob/master/include/drm/intel/pciids.h)
- [i915 platform data and RPL-P engine mask](https://github.com/torvalds/linux/blob/master/drivers/gpu/drm/i915/i915_pci.c)
- [i915 forcewake sequencing and Gen12 register-range table](https://github.com/torvalds/linux/blob/master/drivers/gpu/drm/i915/intel_uncore.c)
- [i915 GT forcewake register definitions](https://github.com/torvalds/linux/blob/master/drivers/gpu/drm/i915/gt/intel_gt_regs.h)
- [i915 RCS0 `RING_INSTDONE` reader](https://github.com/torvalds/linux/blob/master/drivers/gpu/drm/i915/gt/intel_engine_cs.c)

The service polls ACKs with a 6-tick (approximately 60 ms at the OS's 100 Hz
clock) deadline and a second fixed iteration limit. On failure it attempts to
clear the kernel and fallback request bits and verifies both ACKs. It preserves
the startup result separately from cleanup status, then unmaps the two read-only
pages and restores only the PCI Memory Space Enable bit to the value observed
when the service starts. If forcewake release or cleanup fails, it retains the
resources needed for a retry and defers orderly stop. The driver manager
currently enables BAR decoding while it installs the MMIO resource, before
starting the Ring 3 service, so this is the service-entry state rather than
firmware's pre-driver state. No bus
master, DMA, IRQ, reset, command submission, or display-provider authority is
granted. The status endpoint is private; a client must receive slot 1 through
an `endpoint_manifest` grant and use the Intel-specific protocol in
`kernel/include/abi/intel_i915_gt.h`.

ACK and `RING_INSTDONE` caps are read-only, and the service has no writable
BAR mapping. The kernel register broker is limited to those two masked
`FORCEWAKE_RENDER_GEN9` writes. This is a bounded GT management/status step,
not a rendering or display driver.

## Optional x86-64 image integration

The default image does not include the Intel service. To opt in while building
the x86-64 image:

```powershell
$env:OS_INTEL_I915_GT_SERVICE = '1'
powershell -NoProfile -ExecutionPolicy Bypass -File scripts/build-x86_64.ps1
```

The image builder runs the dedicated service builder, validates manifest ID
`23`, exact PCI identity `8086:A7A8` and class `030000`, the four resource
slots, and the two read-only one-page BAR0 grants. It stages the ELF, raw
binary, and manifest in `esp/`, and adds only the binary
and manifest as Limine modules. Unset the environment variable (or set it to
`0`) to leave these artifacts out of the default image. This integration adds
GT forcewake/status control only; it does not provide display output, 3D
rendering, or general Intel GPU acceleration.

The dedicated build script completed and emitted the Ring 3 ELF/binary and
driver manifest. The shared development machine has not verified register
behavior on physical `8086:A7A8` hardware.
