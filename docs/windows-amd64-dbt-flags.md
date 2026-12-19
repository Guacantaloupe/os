# Windows AMD64 DBT flag semantics

The isolated Windows guest models `RFLAGS` rather than exposing the host
processor's flags. `PUSHFQ` and `POPFQ` must therefore round-trip each flag the
DBT itself models. The DBT models arithmetic flags, virtual IF, and DF because
string instructions use DF to select increment or decrement direction.

`PUSHFQ` now includes DF in the guest value it pushes. `POPFQ` can restore DF
as well as the arithmetic flags and virtual IF. It continues to mask IOPL, RF,
VM, reserved bits, and every unmodeled bit. This keeps guest interrupt state
virtual and prevents the driver from changing host privilege state.

Regression coverage in `tests/driver_compat_dbt_host_test.c` sets and clears DF
through the guest stack and checks the resulting `PUSHFQ` values, preserved IF,
and masked IOPL. Run it with:

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File scripts/test-driver-compat-dbt-host.ps1
```

The ISA behavior follows [Intel's POPF/POPFQ instruction reference](https://www.intel.com/content/dam/www/public/us/en/documents/manuals/64-ia-32-architectures-software-developer-vol-2b-manual.pdf#page=396).

The same DBT path also handles masked `SHL`/`SHR`/`SAR` counts at or above a
narrow operand's bit width. The decoder accepts byte shifts by `CL`, and the
executor applies the architectural 5-bit (or 6-bit for 64-bit operands) count
mask. For counts at or above the operand width, `SHL`/`SHR` produce zero;
their undefined CF is preserved. `SAR` sign-fills, and CF reflects the final
shifted-out sign bit. SF/ZF/PF follow the result; undefined OF/AF are preserved.
The implementation avoids host-language shifts by the operand width. The host
regression covers zero count, 8-bit `CL` counts equal to and larger than the
width, and both negative and positive `SAR` sign-fill behavior. The behavior
follows [Intel's SAL/SAR/SHL/SHR instruction reference](https://cdrdv2-public.intel.com/782156/325383-sdm-vol-2abcd.pdf#page=1329).

The guest `CLD` and `STD` forms now clear and set only its modeled DF bit.
`REP MOVS` and `REP STOS` honor that bit for ordinary guest RAM and the
existing validated MMIO, DMA, and alias ranges: they preflight the full span,
execute elements in the selected direction, and leave RSI/RDI advanced or
retreated by the full count. This preserves overlap behavior of the actual
string instruction order. The regression seeds CF/ZF/IF, verifies those flags
survive `STD`/`CLD`, copies backward with `REP MOVSB`, and fills backward with
`REP STOSB`. `LOCK` and other prefixed CLD/STD encodings remain rejected by the
decoder. The instruction behavior follows [Intel's CLD reference](https://intel.github.io/SDM/instruction/CLD.html), [STD reference](https://intel.github.io/SDM/instruction/STD.html), and [MOVS reference](https://cdrdv2-public.intel.com/774492/325383-sdm-vol-2abcd.pdf#page=845).

Byte `REPNE SCASB` (`F2 AE`) and `REPE SCASB` (`F3 AE`) now compare AL against
the byte at RDI, update arithmetic flags as `CMP AL, byte ptr [RDI]`, adjust
RDI according to DF, and decrement RCX after each completed byte. The scan
stops on RCX=0, the prefix-specific ZF condition, an inaccessible next byte,
or exhaustion of the DBT's per-instance fuel/string-work limit. Each byte is
permission-checked immediately before the read, so a terminating comparison
does not require later bytes to be mapped. Zero count does not access memory or
modify flags/pointers. Host regression covers both prefixes, match and mismatch
termination, backward scan, zero count, flag preservation, address rejection,
and partial progress at the fuel limit. The instruction rules follow
[Intel's SCAS reference](https://intel.github.io/SDM/instruction/SCAS-SCASB-SCASW-SCASD.html)
and [REP/REPE/REPNE reference](https://cdrdv2-public.intel.com/782156/325383-sdm-vol-2abcd.pdf#page=1290).

`ROL`/`ROR` keep the masked count separate from the effective rotation count.
The operand rotates by `(masked count % operand width)`, CF updates for any
nonzero masked count (including an exact full-width rotation), and OF updates
only when the masked count is exactly one. Other flags remain unchanged; the
DBT preserves undefined OF deterministically. Regression uses supported 16-bit
forms at counts 16 and 17 to cover an effective count of zero and one. This
matches [Intel's ROL/ROR operation pseudocode](https://cdrdv2-public.intel.com/789581/325383-sdm-vol-2abcd.pdf#page=1262).

Passing this host test verifies the modeled flag behavior only. It does not
show that another Windows driver has run successfully in QEMU or on hardware.
