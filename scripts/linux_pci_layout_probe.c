/*
 * Compile-time Linux PCI ABI layout probe.
 *
 * Compile this against the exact x86_64 generated/common headers.  Each symbol
 * has a size of measured-value + 1 so llvm-nm can recover sizeof/offsetof
 * without executing target code or depending on DWARF/BTF.
 */
#include <linux/stddef.h>
#define KBUILD_MODNAME "pci_layout_probe"
#include <linux/device.h>
#include <linux/ioport.h>
#include <linux/kobject.h>
#include <linux/pci.h>

#define OS_LINUX_PCI_LAYOUT(name, value) \
    char os_linux_pci_layout_##name[(value) + 1] __attribute__((used))

#define STRUCT_SIZE(name, type) \
    OS_LINUX_PCI_LAYOUT(name##_size, sizeof(struct type))
#define FIELD(name, type, member) \
    OS_LINUX_PCI_LAYOUT(name, offsetof(struct type, member))

STRUCT_SIZE(pci_device_id, pci_device_id);
FIELD(pci_device_id_vendor, pci_device_id, vendor);
FIELD(pci_device_id_device, pci_device_id, device);
FIELD(pci_device_id_subvendor, pci_device_id, subvendor);
FIELD(pci_device_id_subdevice, pci_device_id, subdevice);
FIELD(pci_device_id_class, pci_device_id, class);
FIELD(pci_device_id_class_mask, pci_device_id, class_mask);
FIELD(pci_device_id_driver_data, pci_device_id, driver_data);
FIELD(pci_device_id_override_only, pci_device_id, override_only);

STRUCT_SIZE(pci_driver, pci_driver);
FIELD(pci_driver_name, pci_driver, name);
FIELD(pci_driver_id_table, pci_driver, id_table);
FIELD(pci_driver_probe, pci_driver, probe);
FIELD(pci_driver_remove, pci_driver, remove);

STRUCT_SIZE(pci_dev, pci_dev);
FIELD(pci_dev_dev, pci_dev, dev);
FIELD(pci_dev_bus, pci_dev, bus);
FIELD(pci_dev_devfn, pci_dev, devfn);
FIELD(pci_dev_vendor, pci_dev, vendor);
FIELD(pci_dev_device, pci_dev, device);
FIELD(pci_dev_subsystem_vendor, pci_dev, subsystem_vendor);
FIELD(pci_dev_subsystem_device, pci_dev, subsystem_device);
FIELD(pci_dev_class, pci_dev, class);
FIELD(pci_dev_revision, pci_dev, revision);
FIELD(pci_dev_irq, pci_dev, irq);
FIELD(pci_dev_resource, pci_dev, resource);

STRUCT_SIZE(device, device);
FIELD(device_bus, device, bus);
FIELD(device_parent, device, parent);
FIELD(device_driver, device, driver);
FIELD(device_driver_data, device, driver_data);
FIELD(device_class, device, class);
FIELD(device_kobj, device, kobj);
FIELD(device_init_name, device, init_name);
STRUCT_SIZE(kobject, kobject);
FIELD(kobject_name, kobject, name);
STRUCT_SIZE(device_driver, device_driver);
FIELD(device_driver_name, device_driver, name);
FIELD(device_driver_bus, device_driver, bus);
STRUCT_SIZE(bus_type, bus_type);
FIELD(bus_type_name, bus_type, name);
STRUCT_SIZE(class, class);
FIELD(class_name, class, name);
STRUCT_SIZE(pci_bus, pci_bus);
FIELD(pci_bus_number, pci_bus, number);
STRUCT_SIZE(resource, resource);
FIELD(resource_start, resource, start);
FIELD(resource_end, resource, end);
FIELD(resource_flags, resource, flags);
