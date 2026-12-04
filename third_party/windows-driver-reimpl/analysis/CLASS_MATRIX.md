# Class matrix: INF class vs version-resource description

Third leg of the shape-verification chain (methodology item 37): the INF class
from the driver package plus the FileDescription from VS_VERSION_INFO.

INF located for 36 of 71 completed drivers.

| driver | INF class | FileDescription |
|---|---|---|
| vrd | Display | Microsoft Virtual Render Driver |
| mtconfig | HIDClass | Microsoft Multi-Touch HID Driver |
| wsdscan | Image | Web Service Based Scan Device Driver |
| hpsamd | SCSIAdapter | Smart Array SAS/SATA Controller Media Driver |
| mvumis | SCSIAdapter | Marvell Flash Controller Driver |
| percsas2i | SCSIAdapter | MEGASAS RAID Controller Driver for Windows |
| pvscsi | SCSIAdapter | VMware PVSCSI StorPort driver (64-bit) |
| sisraid2 | SCSIAdapter | SiS RAID Stor Miniport Driver |
| sisraid4 | SCSIAdapter | SiS AHCI Stor-Miniport Driver |
| stexstor | SCSIAdapter | Promise SuperTrak EX Series Driver for Windows x64 |
| acpidev | System | ACPI Devices Driver |
| acpipagr | System | ACPI Processor Aggregator Device Driver |
| acpipmi | System | ACPI Power Metering Driver |
| acpitime | System | ACPI Wake Alarm |
| amdgpio2 | System | AMD GPIO Controller Driver |
| amdi2c | System | AMD I2C Controller Driver |
| bcmfn2 | System | BCM Function 2  Device Driver |
| devmap | System | Device Mapper Driver |
| displaymux | System | Display Mux Driver |
| errdev | System | Error Device Driver |
| genpass | System | Generic pass-through driver |
| iagpio | System | Intel(R) Serial IO GPIO Controller Driver |
| ialpssi_gpio | System | Intel(R) Serial IO GPIO Controller Driver |
| mshidkmdf | System | Pass-through HID to KMDF Filter Driver |
| mshidumdf | System | Pass-through Driver for HID-UMDF Interface |
| ndisvirtualbus | System | Microsoft Virtual Network Adapter Enumerator |
| npsvctrig | System | Named pipe service triggers |
| swenum | System | Plug and Play Software Device Enumerator |
| umpass | System | Generic pass-through driver |
| usb-platformdetection | System | - |
| vwifibus | System | Virtual Wireless Bus Driver |
| wmiacpi | System | Windows Management Interface for ACPI |
| wtproxy | System | Windows Trusted Runtime Service Proxy Driver |
| genericusbfn | USB | Generic USB Function Class Driver |
| volume | Volume | Volume driver |
| wsdprint | WSDPrintDevice | Web Services Print Device Driver |

## Findings that change the reading

- All eight storage miniports land in **SCSIAdapter** - the family template is confirmed from the package metadata, not just from the imports.
- `mshidkmdf` and `mshidumdf` are **System** class, not HIDClass, despite their names: they are transport/glue layers, which is exactly what the thin import lists said. Only `mtconfig` is HIDClass.
- `vwifibus` is **System**, not Net: it is a software bus enumerator that lives in the system class, consistent with the registry-driven child list.
- `genericusbfn` is **USB** while its siblings are System - the one function driver of the group.
- `wsdscan` is **Image**, `wsdprint` is **WSDPrintDevice**, `volume` is **Volume**, `vrd` is **Display**: each is the only member of its class among the completed drivers.
