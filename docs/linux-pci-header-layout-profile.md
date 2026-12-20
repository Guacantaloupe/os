# Ubuntu 6.8 PCI header layout profile

`linux_pci_layout_probe.c` measures the PCI structs compiled from the exact
Ubuntu 6.8.0-31 generic and common header trees. The generated evidence profile
binds the `.deb` package hashes, boot kernel config hash, `Module.symvers` hash,
the exact headers consumed by clang, and the probe source hash. The output
`os-linux-pci-layout-v1` JSON is a conversion of those measured values for the
existing module profile format.

The measured `device` layout includes its embedded `kobject` (`kobj=0`, `init_name=80`), and the standalone `kobject` probe pins the `name=0` field used to validate the synthesized PCI device name. The cached `vmlinux` BTF is used only as a cross-check. BTF must match the
header measurements before the converted profile is suitable for the existing
packager. A mismatch is printed field by field; use `--allow-btf-diff` only to
preserve mismatch evidence while investigating provenance.

## Reproduce

From the repository root in PowerShell, with the extracted Ubuntu header
packages and the same `vmlinux` file available under `build/`:

```powershell
$root = 'build/real-linux-ko-ubuntu-6.8.0-31'
$generic = Join-Path $root 'root/usr/src/linux-headers-6.8.0-31-generic'
$common = Join-Path $root 'common-root/usr/src/linux-headers-6.8.0-31'
$profile = 'config/linux-pci-header-layout-ubuntu-6.8.0-31.json'
$compatible = 'config/linux-pci-layout-ubuntu-6.8.0-31.json'
$commonPackage = Join-Path $root 'linux-headers-6.8.0-31-common_6.8.0-31.31_all.deb'
$genericPackage = Join-Path $root 'linux-headers-6.8.0-31-generic_6.8.0-31.31_amd64.deb'
$config = Join-Path $root 'root/boot/config-6.8.0-31-generic'
$symvers = Join-Path $generic 'Module.symvers'
$btf = 'build/linux-btf-cache/vmlinux-6.8.0-31-generic'
$clang = 'C:/Program Files/LLVM/bin/clang.exe'
$llvmNm = 'C:/Program Files/LLVM/bin/llvm-nm.exe'

python scripts/linux_headers_pci_layout_profile.py `
  --generic-package $genericPackage --common-package $commonPackage `
  --generic-headers $generic --common-headers $common `
  --kernel-config $config --module-symvers $symvers --kernel-btf $btf `
  --clang $clang --llvm-nm $llvmNm --output $profile `
  --compatible-output $compatible
if ($LASTEXITCODE -ne 0) { throw 'PCI header profile generation failed' }

python scripts/validate_linux_headers_pci_layout_profile.py `
  --profile $profile --compatible-profile $compatible `
  --generic-package $genericPackage --common-package $commonPackage `
  --generic-headers $generic --common-headers $common `
  --kernel-config $config --module-symvers $symvers --kernel-btf $btf `
  --clang $clang --llvm-nm $llvmNm
```

The BTF file used for the checked-in comparison has SHA-256
`b284b0b6173886e87ea23bfcc296f73f455f8c953f327558488be90dc9dd0a51`.
Generation and validation both report `BTF cross-check: MATCH` for this file.

## Measured PCI layouts

| Struct | Size | Fields measured (byte offsets) |
| --- | ---: | --- |
| `pci_device_id` | 40 | `vendor=0`, `device=4`, `subvendor=8`, `subdevice=12`, `class=16`, `class_mask=20`, `driver_data=24`, `override_only=32` |
| `pci_driver` | 280 | `name=0`, `id_table=8`, `probe=16`, `remove=24` |
| `pci_dev` | 2656 | `dev=192`, `bus=16`, `devfn=56`, `vendor=60`, `device=62`, `subsystem_vendor=64`, `subsystem_device=66`, `class=68`, `revision=72`, `irq=964`, `resource=968` |
| `device` | 768 | `parent=64`, `bus=96`, `driver=104`, `driver_data=120`, `class=712`, `kobj=0`, `init_name=80` |
| `kobject` | 64 | `name=0` |
| `pci_bus` | 1072 | `number=216` |
| `resource` | 64 | `start=0`, `end=8`, `flags=24` |

These values describe a single kernel header ABI and do not establish runtime
PCI discovery, BAR assignment, interrupt delivery, or DMA behavior.
