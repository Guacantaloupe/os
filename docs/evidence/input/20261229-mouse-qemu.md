# Mouse and pointer QEMU runtime evidence (2026-12-29)

This record covers the first USB HID and VirtIO-input pointer runtime
acceptances. It supplements the x86-64 PS/2/IntelliMouse path, which already
had Wayland pointer, drag-and-drop, wheel and fallback acceptance.

All runs are QEMU virtual-input runs. They are not physical-device evidence and
they do not cover hot-plug, power management or touchpad gestures.

## x86-64 USB HID mouse

Command (current isolated kernel and USB HID demo):

```powershell
.\scripts\run-wayland-qemu.ps1 -CherryUsbOnly -CherryUsbHid -WaitSeconds 300 `
  -StageLabel usbhidmouse `
  -KernelImage build/isolated-x86_64-kernel/kernel.elf `
  -CompositorImage build/usb-hid-mouse-wayland-x86_64/os-wayland-framebuffer-demo.elf
```

Log: `build/qemu-x86-cherryusb-only-usbhidmouse.log`.

Marker evidence:

```text
CherryUSB HID mouse interface ready
CherryUSB HID mouse input event delivered
Wayland x86_64 USB mouse smoke ready
Wayland x86_64 USB mouse enter/motion/click PASS
Wayland x86_64 USB mouse 5-button/vertical-wheel PASS
CherryUSB EHCI keyboard and five-button/vertical-wheel USB mouse-to-Wayland pointer input plus POSIX OSAL QEMU acceptance passed
```

The run boots QEMU with `-machine q35,i8042=off`, an EHCI controller behind a
PCIe root port and explicit QMP routing to the USB console. This removes the
PS/2 pointer handler rather than trying to disable it in the guest; QEMU selects
one input handler per event kind, so disabling the guest i8042 driver does not
change which QEMU handler receives injected pointer events.

## AArch64 USB HID mouse

Command:

```powershell
.\scripts\run-aarch64-wayland-qemu.ps1 -RequireUsbHid -WaitSeconds 240 `
  -StageLabel usbhidmouse -BaseEsp build/esp-aarch64-usbhid `
  -KernelImage build/isolated-aarch64-kernel/kernel.elf `
  -CompositorImage build/usb-hid-mouse-wayland-aarch64/os-wayland-framebuffer-demo.elf
```

Log: `build/qemu-aarch64-wayland-usbhidmouse.log`.

Marker evidence:

```text
CherryUSB HID keyboard interface ready
CherryUSB HID mouse interface ready
CherryUSB HID keyboard input event delivered
Wayland AArch64 USB mouse smoke ready
CherryUSB HID mouse input event delivered
Wayland AArch64 USB mouse enter/motion/click PASS
Wayland AArch64 USB mouse 5-button/vertical-wheel PASS
AArch64 USB HID keyboard and five-button/vertical-wheel USB mouse-to-Wayland pointer QEMU acceptance passed
```

The first run with the stale base `esp_aarch64` driver failed before HID
enumeration with `CherryUSB OSAL child capability transfer failed`. The current
AArch64 CherryUSB build (`build/cherryusb-ring3-aarch64/driver-cherryusb-host.elf`,
built 2026-12-29 15:41) plus a regenerated manifest was staged in
`build/esp-aarch64-usbhid`; the rerun enumerated both HID interfaces and passed.
The base `esp_aarch64` copy predated the current child-capability transfer work.
A clean reproduction must rebuild the AArch64 image with the current driver or
pass an equivalent updated `BaseEsp`; do not use the stale 2026-12-07 copy.

The same run still prints an independent `Wayland xdg-decoration smoke failed`
line in the log. The AArch64 USB HID acceptance criterion is the USB HID and
Wayland USB-mouse marker set, which passed. The decoration-suite failure is not
covered by this evidence and must not be reported as resolved.

## x86-64 VirtIO-input mouse

Command:

```powershell
.\scripts\run-wayland-qemu.ps1 -VirtioInput -WaitSeconds 240 `
  -StageLabel virtioinput `
  -KernelImage build/isolated-x86_64-kernel/kernel.elf `
  -CompositorImage build/usb-hid-mouse-wayland-x86_64/os-wayland-framebuffer-demo.elf
```

Log: `build/qemu-x86-wayland-virtio-input-virtioinput.log`.

Marker evidence:

```text
virtio-input: device name
QEMU Virtio Mouse
virtio-input: pointer ready = 64
virtio-input: pointer motion delivered
virtio-input: pointer button delivered
virtio-input: pointer wheel delivered
Wayland pointer axis wheel/value120/frame PASS
Wayland VirtIO-input relative-mouse QEMU acceptance passed
```

Two runner-only gaps were fixed before the pass: the `-VirtioInput` profile now
stages the mlibc runtime modules needed by the compositor, and the final
`$profilePassed` recomputation now has a `VirtioInput` branch. The latter had
previously turned the successful in-loop VirtIO marker state into a final
`Wayland=False` timeout.

QEMU's `virtio-mouse-pci` HID device does not emit `REL_HWHEEL`, and the VirtIO
profile only sends motion, left click and a vertical wheel. The driver also
maps side/extra buttons and horizontal wheel, and the host tests cover them, but
they are not end-to-end QEMU evidence. The AArch64 `-VirtioInput` runtime now
passes as well; see the next section. See the
[VirtIO-input pointer backend](../../virtio-input-pointer.md) for the AArch64
command and marker set.

## AArch64 VirtIO-input mouse (retry passed)

Command (2026-12-29 local, current HEAD at the time):

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File scripts/run-aarch64-wayland-qemu.ps1 `
  -VirtioInput -WaitSeconds 240 -StageLabel virtioinput-retry `
  -BaseEsp build/esp-aarch64-usbhid `
  -KernelImage build/isolated-aarch64-virtio-input-kernel/kernel.elf
```

Serial log: `build/qemu-aarch64-wayland-virtioinput-retry.log` (QEMU stderr
capture alongside as `...retry.stderr.log`). The run completed with:

```text
virtio-input: pointer ready = 64
virtio-input: pointer motion delivered
virtio-input: pointer button delivered
Wayland AArch64 serial mouse enter/motion/click PASS
Wayland AArch64 virtio-input wheel smoke ready
virtio-input: pointer wheel delivered
Wayland AArch64 virtio-input vertical-wheel PASS
Wayland AArch64 pointer cursor role/serial/render/hide PASS
AArch64 Wayland VirtIO-input relative-mouse and vertical-wheel QEMU acceptance passed
```

The first attempt at the same profile failed with a zero-byte serial log and
`CPUs=1, SMP=False, Wayland=False`, which initially looked like a kernel/ESP
boot failure. The runner created the `uart0` socket with `server=on,wait=on`
but the serial-client connect condition omitted `$VirtioInput`; QEMU waited for
a client that was never connected. The runner now includes `$VirtioInput` in
the connect condition and drains/captures QEMU stderr to
`<serial-log>.stderr.log`. The AArch64 isolated kernel was rebuilt from the
current sources for the retry.

Artifacts: `build/isolated-aarch64-virtio-input-kernel/kernel.elf` SHA-256
`0B55AADD98B58AC8081330FE4DA9A2BB1A77417152169AC4A617CE891FF1B86E`;
driver `build/virtio-input-aarch64/virtio-input-pointer.elf` SHA-256
`9F2E00CAD6F3D41CC52B4B77D3409EE392C050CC570D2D1C3C3D48240844F902`.
The run used the `build/esp-aarch64-usbhid` base (current CherryUSB driver) and
one CPU. It is runtime acceptance for the AArch64 VirtIO pointer, but the
base's mlibc/root/supervisor are older than the current tree; a clean full
AArch64 image rebuild remains desirable. QEMU's `virtio-mouse-pci` still has no
horizontal wheel.

## AArch64 session desktop pointer

Session profile (persistent compositor plus Welcome):

```powershell
.\scripts\run-aarch64-wayland-qemu.ps1 -WelcomeResizeOnly -WaitSeconds 120 `
  -StageLabel desktop-pointer-session -BaseEsp build/esp-aarch64-usbhid `
  -KernelImage build/isolated-aarch64-kernel/kernel.elf `
  -CompositorImage build/usb-hid-mouse-wayland-aarch64/os-wayland-framebuffer-demo.elf
```

Log: `build/qemu-aarch64-wayland-desktop-pointer-session.log`.

The session log contains:

```text
Wayland compositor service: desktop pointer backend enabled
Wayland compositor service: starting
Wayland compositor service ready at /os-wayland-0 width=1024 height=768 pointer_x=0 pointer_y=0
Wayland welcome: resized SHM buffer to 336x180
M11-OK: EL0 syscall, isolated address space, IPC, timer preemption
```

The run passed the AArch64 Welcome resize acceptance. This verifies the normal
session's pointer-backend enablement path; the separate USB HID run verifies
actual USB pointer delivery. The earlier direct-demo run without the
`user:os-wayland-compositor` module was not a session run and correctly did not
pass `--desktop-pointer`.
