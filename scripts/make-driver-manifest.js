#!/usr/bin/env node
"use strict";

const fs = require("node:fs");
const path = require("node:path");

const MAGIC = 0x31464e414d56444bn;
const HEADER_SIZE = 176;
const RESOURCE_SIZE = 32;
const RESOURCE_TYPES = {
  endpoint_private: 1,
  endpoint_service: 2,
  irq: 3,
  pci_device: 4,
  mmio_region: 5,
  mem_broker: 6,
  mmio_bar: 7,
  pci_match: 8,
  platform_device: 9,
  block_snapshot: 10,
  endpoint_manifest: 11,
  pci_match_subsystem: 12,
  firmware_blob: 13,
  driver_module_image: 14,
  irq_optional: 15,
};
const AARCH64_PLATFORM_MATCHES = { "arm,pl011": 1, "arm,pl031": 2 };
const RIGHTS = { read: 1, write: 2, grant: 4, dma: 8, input: 16 };
const UINT32_MAX = 0xffffffff;
const MAX_MEM_BROKER_PAGES = 32768;
const MAX_FIRMWARE_BYTES = 64 * 1024 * 1024;
const MAX_DRIVER_MODULE_IMAGE_BYTES = 64 * 1024 * 1024;
const DRIVER_ENDPOINT_PRIVATE_ORDERLY_STOP = 1;
const DRIVER_ENDPOINT_PRIVATE_GROUP_EXIT_NOTIFY = 2;
const DRIVER_ENDPOINT_PRIVATE_GPU_OUTPUT = 4;
const DRIVER_ENDPOINT_PRIVATE_AUDIO_OUTPUT = 8;
const DRIVER_ENDPOINT_PRIVATE_NETDEV_CONTROL = 16;
const DRIVER_ENDPOINT_PRIVATE_GPU_RENDER = 32;

function fail(message) {
  throw new Error(message);
}

function isPciSelector(type) {
  return type === "pci_device" || type === "pci_match" ||
         type === "pci_match_subsystem";
}

// CAP_INPUT lets a driver inject global keyboard/pointer events. Keep the
// authorization to the exact audited controller identities: EHCI (USB HID)
// and the QEMU/standard VirtIO-input relative mouse (vendor 0x1AF4,
// device 0x1052, class 0x090200).
function isInputSourcePciMatch(vendor, device, classCode) {
  return classCode === 0x0c0320 ||
    (vendor === 0x1af4 && device === 0x1052 && classCode === 0x090200);
}

function unsigned(value, bits, field) {
  if (!Number.isSafeInteger(value) || value < 0 || value >= 2 ** bits) {
    fail(`${field} must be a safe unsigned ${bits}-bit integer`);
  }
  return value;
}

function fixedString(value, size, field) {
  if (typeof value !== "string" || !value || value.includes("\0")) {
    fail(`${field} must be a nonempty string without NUL`);
  }
  const encoded = Buffer.from(value, "utf8");
  if (encoded.length >= size) fail(`${field} must be shorter than ${size} UTF-8 bytes`);
  const result = Buffer.alloc(size);
  encoded.copy(result);
  return result;
}

function rightsMask(value, allowEmpty = false) {
  if (!Array.isArray(value) || (value.length === 0 && !allowEmpty)) {
    fail("resource rights must be a nonempty array");
  }
  let rights = 0;
  for (const name of value) {
    if (!Object.hasOwn(RIGHTS, name)) fail(`unknown capability right: ${name}`);
    rights |= RIGHTS[name];
  }
  return rights;
}

function validateResourceRights(type, rights, index) {
  const forbiddenGrantDmaOrInput =
    RIGHTS.grant | RIGHTS.dma | RIGHTS.input;
  switch (type) {
    case "irq_optional":
      if (rights !== 0) {
        fail(`resource ${index} optional IRQ must have no rights`);
      }
      break;
    case "endpoint_private":
    case "endpoint_service":
      if (!(rights & RIGHTS.read) || (rights & forbiddenGrantDmaOrInput)) {
        fail(`resource ${index} endpoint rights must include read and exclude grant/dma/input`);
      }
      break;
    case "endpoint_manifest":
      if (rights !== (RIGHTS.read | RIGHTS.write)) {
        fail(`resource ${index} delegated endpoint rights must be exactly read/write`);
      }
      break;
    case "irq":
      if (!(rights & RIGHTS.write) || (rights & forbiddenGrantDmaOrInput)) {
        fail(`resource ${index} IRQ rights must include write and exclude grant/dma/input`);
      }
      break;
    case "pci_device":
      if (!(rights & RIGHTS.read) || (rights & (RIGHTS.grant | RIGHTS.input))) {
        fail(`resource ${index} PCI device rights must include read and exclude grant/input`);
      }
      break;
    case "pci_match":
      if (!(rights & RIGHTS.read) || (rights & RIGHTS.grant) ||
          ((rights & RIGHTS.input) && !(rights & RIGHTS.write))) {
        fail(`resource ${index} PCI match rights must include read, exclude grant, and require write for input`);
      }
      break;
    case "pci_match_subsystem":
      if (!(rights & RIGHTS.read) ||
          (rights & (RIGHTS.grant | RIGHTS.input))) {
        fail(`resource ${index} subsystem PCI match rights must include read, exclude grant, and require write for input`);
      }
      break;
    case "mmio_region":
    case "mmio_bar":
      if (!(rights & RIGHTS.read) || (rights & forbiddenGrantDmaOrInput)) {
        fail(`resource ${index} MMIO rights must include read and exclude grant/dma/input`);
      }
      break;
    case "mem_broker":
      if (rights !== RIGHTS.write &&
          rights !== (RIGHTS.write | RIGHTS.grant)) {
        fail(`resource ${index} memory broker rights must be write, optionally with grant`);
      }
      break;
    case "block_snapshot":
      if (rights !== RIGHTS.write) {
        fail(`resource ${index} block snapshot rights must be exactly write`);
      }
      break;
    case "driver_module_image":
      if (rights !== RIGHTS.read) {
        fail(`resource ${index} driver module image rights must be exactly read`);
      }
      break;
    case "firmware_blob":
      if (rights !== RIGHTS.read) {
        fail(`resource ${index} firmware blob rights must be exactly read`);
      }
      break;
    case "platform_device":
      if (rights !== (RIGHTS.read | RIGHTS.write)) {
        fail(`resource ${index} platform device rights must be exactly read/write`);
      }
      break;
  }
}

function validateResourceShape(resource, index, resources, rights,
                               ioBase, ioCount, arch, manifestId) {
  const arg0 = unsigned(resource.arg0 ?? 0, 64, `resource ${index} arg0`);
  const arg1 = unsigned(resource.arg1 ?? 0, 64, `resource ${index} arg1`);
  const subsystemVendorId = resource.type === "pci_match_subsystem"
    ? unsigned(resource.subsystem_vendor_id, 16,
               `resource ${index} subsystem_vendor_id`) : 0;
  const subsystemDeviceId = resource.type === "pci_match_subsystem"
    ? unsigned(resource.subsystem_device_id, 16,
               `resource ${index} subsystem_device_id`) : 0;
  const arg2 = resource.type === "pci_match_subsystem"
    ? subsystemVendorId * 0x10000 + subsystemDeviceId
    : unsigned(resource.arg2 ?? 0, 64, `resource ${index} arg2`);
  const parent = unsigned(resource.parent_resource ?? 0, 32,
                          `resource ${index} parent_resource`);
  const reserved = unsigned(resource.reserved ?? 0, 16,
                            `resource ${index} reserved`);
  if (reserved !== 0) fail(`resource ${index} reserved must be zero`);

  switch (resource.type) {
    case "endpoint_private":
      const lifecycleFlags = DRIVER_ENDPOINT_PRIVATE_ORDERLY_STOP |
        DRIVER_ENDPOINT_PRIVATE_GROUP_EXIT_NOTIFY;
      const serviceFlags = DRIVER_ENDPOINT_PRIVATE_GPU_OUTPUT |
        DRIVER_ENDPOINT_PRIVATE_AUDIO_OUTPUT |
        DRIVER_ENDPOINT_PRIVATE_NETDEV_CONTROL |
        DRIVER_ENDPOINT_PRIVATE_GPU_RENDER;
      if (arg0 >= 32 ||
          (arg1 & ~(lifecycleFlags | serviceFlags)) ||
          ((arg1 & (DRIVER_ENDPOINT_PRIVATE_GPU_OUTPUT |
                    DRIVER_ENDPOINT_PRIVATE_AUDIO_OUTPUT)) ===
           (DRIVER_ENDPOINT_PRIVATE_GPU_OUTPUT |
            DRIVER_ENDPOINT_PRIVATE_AUDIO_OUTPUT)) ||
          arg2 || parent ||
          ((arg1 & lifecycleFlags) &&
           (arg0 !== 1 ||
            (rights & (RIGHTS.read | RIGHTS.write)) !==
              (RIGHTS.read | RIGHTS.write))) ||
          ((arg1 & DRIVER_ENDPOINT_PRIVATE_GPU_OUTPUT) &&
           (rights & (RIGHTS.read | RIGHTS.write)) !==
             (RIGHTS.read | RIGHTS.write)) ||
          ((arg1 & DRIVER_ENDPOINT_PRIVATE_AUDIO_OUTPUT) &&
           (rights & (RIGHTS.read | RIGHTS.write)) !==
             (RIGHTS.read | RIGHTS.write)) ||
          ((arg1 & DRIVER_ENDPOINT_PRIVATE_NETDEV_CONTROL) &&
           (arg0 !== 1 ||
            (rights & (RIGHTS.read | RIGHTS.write)) !==
              (RIGHTS.read | RIGHTS.write))) ||
          ((arg1 & DRIVER_ENDPOINT_PRIVATE_GPU_RENDER) &&
           (arg0 === 1 ||
            (arg1 & (lifecycleFlags |
                     DRIVER_ENDPOINT_PRIVATE_GPU_OUTPUT |
                     DRIVER_ENDPOINT_PRIVATE_AUDIO_OUTPUT |
                     DRIVER_ENDPOINT_PRIVATE_NETDEV_CONTROL)) ||
            (rights & (RIGHTS.read | RIGHTS.write)) !==
              (RIGHTS.read | RIGHTS.write)))) {
        fail(`resource ${index} private endpoint has an invalid id, role flags, rights, or field`);
      }
      break;
    case "endpoint_service":
      if ((arg0 !== 2 && arg0 !== 3 && arg0 !== 4) || arg1 || arg2 || parent) {
        fail(`resource ${index} service endpoint requires a known service ID`);
      }
      if ((arg0 === 3 || arg0 === 4) &&
          (rights & (RIGHTS.read | RIGHTS.write)) !==
            (RIGHTS.read | RIGHTS.write)) {
        fail(`resource ${index} printer service endpoint requires read/write rights`);
      }
      break;
    case "endpoint_manifest":
      if (!arg0 || arg0 === manifestId || arg1 >= 32 || arg2 || parent) {
        fail(`resource ${index} delegated endpoint requires another manifest ID and a slot below 32`);
      }
      break;
    case "irq":
      if (arg1 || arg2 ||
          (resource.parent_resource !== undefined && parent >= index)) {
        fail(`resource ${index} IRQ has invalid fields or parent order`);
      }
      if (arch === "aarch64") {
        if ((arg0 !== 0 && (arg0 < 32 || arg0 >= 1020)) ||
            resource.parent_resource === undefined) {
          fail(`resource ${index} AArch64 IRQ must select a GIC SPI (or use 0 for the parent SPI) and Device parent`);
        }
        const parentResource = resources[parent];
        if (!parentResource ||
            (parentResource.type !== "platform_device" &&
             !isPciSelector(parentResource.type)) ||
            (rightsMask(parentResource.rights) &
             (RIGHTS.read | RIGHTS.write)) !==
              (RIGHTS.read | RIGHTS.write)) {
          fail(`resource ${index} IRQ parent must be an earlier read/write device`);
        }
      } else if (resource.parent_resource !== undefined) {
        if (arg0 === 0 || arg0 >= 24) {
          fail(`resource ${index} PCI IRQ must use an Interrupt Line or GSI in 1..23`);
        }
        const parentResource = resources[parent];
        if (!parentResource || !isPciSelector(parentResource.type)) {
          fail(`resource ${index} IRQ parent must be an earlier PCI resource`);
        }
        const parentRights = rightsMask(parentResource.rights);
        if ((parentRights & (RIGHTS.read | RIGHTS.write)) !==
            (RIGHTS.read | RIGHTS.write)) {
          fail(`resource ${index} IRQ parent must include read and write rights`);
        }
      } else if (arg0 === 0 || arg0 >= 24 || arg0 !== 3 ||
                 !(ioBase >= 0x2f8 && ioBase + ioCount <= 0x300)) {
        fail(`resource ${index} unparented IRQ is reserved for matching COM I/O`);
      }
      break;
    case "irq_optional":
      if (arg0 || arg1 || arg2 || parent) {
        fail(`resource ${index} optional IRQ must have zero arguments and parent`);
      }
      break;
    case "platform_device":
      if (arch !== "aarch64" || arg2 || parent) {
        fail(`resource ${index} platform device requires an AArch64 selector`);
      }
      if (resource.compatible !== undefined) {
        if (!Object.hasOwn(AARCH64_PLATFORM_MATCHES, resource.compatible) ||
            arg0 !== 0 || arg1 !== 0) {
          fail(`resource ${index} has an unsupported or mixed AArch64 compatible selector`);
        }
      } else if (arg0 === 0 || arg0 > 0xffffffff || arg1) {
        fail(`resource ${index} platform device requires a DTB phandle or audited compatible`);
      }
      break;
    case "pci_device":
      if (arch === "aarch64" || arg0 > 255 || arg1 >= 32 || arg2 >= 8 || parent) {
        fail(`resource ${index} PCI address is out of range`);
      }
      break;
    case "pci_match":
      if (!(rights & RIGHTS.read) ||
          (arg0 !== 0xffff && arg0 > 0xffff) ||
          (arg1 !== 0xffff && arg1 > 0xffff) ||
          (arg2 !== 0xffffffff && arg2 > 0xffffff) || parent ||
          ((rights & RIGHTS.input) &&
           !isInputSourcePciMatch(arg0, arg1, arg2)) ||
          (arg0 === 0xffff && arg1 === 0xffff && arg2 === 0xffffffff)) {
        fail(`resource ${index} PCI match must select valid fields`);
      }
      break;
    case "pci_match_subsystem":
      if (!(rights & RIGHTS.read) ||
          resource.arg2 !== undefined || arg0 === 0 || arg0 >= 0xffff ||
          arg1 >= 0xffff || subsystemVendorId === 0 ||
          subsystemVendorId >= 0xffff || subsystemDeviceId >= 0xffff ||
          parent || (rights & RIGHTS.input)) {
        fail(`resource ${index} subsystem PCI match requires exact vendor, device, and subsystem IDs`);
      }
      break;
    case "mmio_region":
      if (parent >= index ||
          (arg1 === 0 && !(arch === "aarch64" && arg0 === 0)) ||
          arg1 > 4096 || arg2) {
        fail(`resource ${index} MMIO region has invalid parent or range`);
      }
      validateMmioParent(resource, index, resources, rights, arch);
      break;
    case "mmio_bar":
      if (parent >= index || arg0 >= 6 || arg1 > 0xfffffffffffff ||
          arg2 === 0 || arg2 > 4096) {
        fail(`resource ${index} MMIO BAR has invalid parent or range`);
      }
      validateMmioParent(resource, index, resources, rights, arch);
      break;
    case "mem_broker":
      if (arg0 > MAX_MEM_BROKER_PAGES || arg1 || arg2 || parent) {
        fail(`resource ${index} memory broker quota or arguments are invalid`);
      }
      break;
    case "block_snapshot":
      if (arg0 < 2 || arg0 >= 16 || arg1 || arg2 || parent) {
        fail(`resource ${index} block snapshot ID or arguments are invalid`);
      }
      break;
    case "firmware_blob": {
      const firmwareId = unsigned(resource.firmware_id, 32,
                                  `resource ${index} firmware_id`);
      const sizeBytes = unsigned(resource.size_bytes, 32,
                                 `resource ${index} size_bytes`);
      if (arg0 || arg1 || arg2 || parent || !sizeBytes ||
          sizeBytes > MAX_FIRMWARE_BYTES ||
          resources.slice(0, index).some((previous) => previous &&
            previous.type === "firmware_blob" &&
            previous.firmware_id === firmwareId)) {
        fail(`resource ${index} firmware blob ID, size, or fields are invalid`);
      }
      break;
    }
    case "driver_module_image": {
      const moduleId = unsigned(resource.module_id, 32,
                                `resource ${index} module_id`);
      const manifestId32 = unsigned(manifestId, 32,
                                    `manifest ${index} ID for module image`);
      const sizeBytes = unsigned(resource.size, 32,
                                 `resource ${index} module image size`);
      if (!moduleId || moduleId !== manifestId32 ||
          !sizeBytes || sizeBytes > MAX_DRIVER_MODULE_IMAGE_BYTES ||
          typeof resource.sha256 !== "string" ||
          !/^[0-9a-f]{64}$/.test(resource.sha256) ||
          typeof resource.file !== "string" ||
          ![`driver-module-${moduleId.toString(16).padStart(8, "0")}-${resource.sha256}.ko`,
            `driver-module-${moduleId.toString(16).padStart(8, "0")}-${resource.sha256}.sys`]
            .includes(resource.file) ||
          arg0 || arg1 || arg2 || parent ||
          resources.slice(0, index).some((previous) => previous &&
            previous.type === "driver_module_image")) {
        fail(`resource ${index} driver module image ID, size, digest, file, or fields are invalid`);
      }
      break;
    }
  }
}

function validateMmioParent(resource, index, resources, rights, arch) {
  const parentIndex = resource.parent_resource ?? 0;
  const parent = resources[parentIndex];
  const pciParent = parent && isPciSelector(parent.type);
  const supportedParent = resource.type === "mmio_bar"
    ? pciParent
    : arch === "aarch64"
      ? parent && parent.type === "platform_device"
      : pciParent;
  if (!supportedParent) {
    fail(`resource ${index} MMIO parent is unsupported for ${arch}`);
  }
  const parentRights = rightsMask(parent.rights);
  if ((parentRights & (RIGHTS.read | RIGHTS.write)) !==
      (RIGHTS.read | RIGHTS.write) ||
      (rights & (RIGHTS.read | RIGHTS.write) & ~parentRights)) {
    fail(`resource ${index} MMIO rights must fit its read/write PCI parent`);
  }
}

function compile(config, arch = "x86_64") {
  if (arch !== "x86_64" && arch !== "aarch64") {
    fail("architecture must be x86_64 or aarch64");
  }
  if (!config || typeof config !== "object" || Array.isArray(config)) {
    fail("manifest root must be a JSON object");
  }
  const resources = config.resources ?? [];
  if (!Array.isArray(resources) || resources.length > 32) {
    fail("resources must be an array of at most 32 entries");
  }
  const restart = config.restart ?? {};
  const ioPort = config.io_port ?? {};
  if (!restart || typeof restart !== "object" || Array.isArray(restart) ||
      !ioPort || typeof ioPort !== "object" || Array.isArray(ioPort)) {
    fail("restart and io_port must be JSON objects");
  }
  const ioBase = unsigned(ioPort.base ?? 0, 16, "io_port.base");
  const ioCount = unsigned(ioPort.count ?? 0, 16, "io_port.count");
  if (arch === "aarch64" && (ioBase || ioCount)) {
    fail("AArch64 driver manifests cannot grant port I/O");
  }
  if (ioCount > 256 || ioBase + ioCount > 0x10000) {
    fail("io_port range must contain at most 256 ports and fit in 16 bits");
  }
  const protectedIoRanges = [
    [0x0000, 0x000f], [0x0020, 0x0021], [0x0040, 0x0043],
    [0x0060, 0x0064], [0x0070, 0x0077], [0x0080, 0x0080],
    [0x00a0, 0x00a1], [0x00c0, 0x00df], [0x00f0, 0x00ff],
    [0x03f8, 0x03ff], [0x0cf8, 0x0cff],
  ];
  if (ioCount && protectedIoRanges.some(([first, last]) =>
      ioBase <= last && ioBase + ioCount > first)) {
    fail("io_port range overlaps protected kernel control or console ports");
  }
  if (resources.filter((resource) => resource &&
      resource.type === "mem_broker").length > 1) {
    fail("a manifest may contain at most one memory broker resource");
  }
  const privateEndpointIds = new Set();
  for (const [index, resource] of resources.entries()) {
    if (!resource || resource.type !== "endpoint_private") continue;
    const endpointId = unsigned(resource.arg0 ?? 0, 64,
                                `resource ${index} arg0`);
    if (privateEndpointIds.has(endpointId)) {
      fail(`private endpoint slot ${endpointId} is declared more than once`);
    }
    privateEndpointIds.add(endpointId);
  }
  const snapshotIndex = resources.findIndex((resource) => resource &&
    resource.type === "block_snapshot");
  const brokerIndex = resources.findIndex((resource) => resource &&
    resource.type === "mem_broker");
  if (resources.filter((resource) => resource &&
        resource.type === "block_snapshot").length > 1 ||
      (snapshotIndex >= 0 &&
       (brokerIndex < 0 || brokerIndex >= snapshotIndex))) {
    fail("block snapshot authority requires an earlier memory broker and may appear once");
  }
  if (arch === "aarch64") {
    const devices = resources
      .map((resource, index) => ({ resource, index }))
      .filter(({ resource }) => resource &&
        (resource.type === "platform_device" ||
         resource.type === "pci_match" ||
         resource.type === "pci_match_subsystem"));
    if (!devices.length) {
      const brokers = resources.filter((resource) => resource &&
        resource.type === "mem_broker");
      const serviceEndpoints = resources.filter((resource) => resource &&
        resource.type === "endpoint_private" &&
        unsigned(resource.arg0 ?? 0, 64, "private endpoint ID") === 1);
      const otherResources = resources.filter((resource) => resource &&
        resource.type !== "mem_broker" &&
        resource.type !== "driver_module_image" &&
        resource.type !== "endpoint_manifest" &&
        !(resource.type === "endpoint_private" &&
          unsigned(resource.arg0 ?? 0, 64, "private endpoint ID") === 1));
      if (brokers.length !== 1 || serviceEndpoints.length > 1 ||
          otherResources.length) {
        fail("AArch64 software-only manifests require one memory broker and allow only the managed driver service endpoint, manifest endpoint links, and a validated driver module image");
      }
    }
    const irqLines = new Set();
    for (const { resource: device, index } of devices) {
      const irqChildren = resources.filter((resource) => resource &&
        resource.type === "irq" && resource.parent_resource === index);
      const mmioType = device.type === "platform_device"
        ? "mmio_region" : "mmio_bar";
      const mmioChildren = resources.filter((resource) => resource &&
        resource.type === mmioType && resource.parent_resource === index);
      const irqCountInvalid = device.type === "platform_device"
        ? irqChildren.length !== 1
        : irqChildren.length > 1;
      if (irqCountInvalid || !mmioChildren.length) {
        fail(`AArch64 device resource ${index} has invalid IRQ or MMIO children`);
      }
      for (const irq of irqChildren) {
        const line = irq.arg0;
        if (line && irqLines.has(line))
          fail("AArch64 manifest contains a duplicate SPI");
        if (line) irqLines.add(line);
      }
    }
  }

  const header = Buffer.alloc(HEADER_SIZE);
  const restartIrq = unsigned(restart.irq ?? UINT32_MAX, 32, "restart.irq");
  const restartLimit = unsigned(restart.limit ?? 0, 32, "restart.limit");
  const restartWindow = unsigned(restart.window_ticks ?? 0, 64,
                                 "restart.window_ticks");
  if (restartLimit === 0) {
    if (restartIrq !== UINT32_MAX || restartWindow !== 0) {
      fail("disabled restart requires irq=UINT32_MAX and window_ticks=0");
    }
  } else if (restartIrq < (arch === "aarch64" ? 32 : 0) ||
             restartIrq >= (arch === "aarch64" ? 1020 : 24) ||
             restartWindow === 0 ||
             !resources.some((resource) => resource &&
               resource.type === "irq" && resource.arg0 === restartIrq)) {
    fail("enabled restart requires a matching IRQ resource and nonzero window");
  }
  if (arch === "aarch64" && restartLimit &&
      (restartLimit > 3 || restartWindow > 6000)) {
    fail("AArch64 restart is limited to three attempts per window of at most 6000 ticks");
  }
  const totalSize = HEADER_SIZE + resources.length * RESOURCE_SIZE;
  header.writeBigUInt64LE(MAGIC, 0);
  header.writeUInt32LE(2, 8);
  header.writeUInt32LE(HEADER_SIZE, 12);
  header.writeUInt32LE(totalSize, 16);
  header.writeBigUInt64LE(BigInt(unsigned(config.id, 64, "id")), 24);
  header.writeBigUInt64LE(BigInt(unsigned(config.entry, 64, "entry")), 32);
  header.writeBigUInt64LE(BigInt(unsigned(config.user_stack, 64, "user_stack")), 40);
  header.writeBigUInt64LE(BigInt(restartWindow), 48);
  header.writeUInt32LE(restartIrq, 56);
  header.writeUInt32LE(restartLimit, 60);
  header.writeUInt32LE(resources.length, 64);
  header.writeUInt16LE(ioBase, 72);
  header.writeUInt16LE(ioCount, 74);
  fixedString(config.name, 32, "name").copy(header, 80);
  fixedString(config.image_module, 64, "image_module").copy(header, 112);

  const records = resources.map((resource, index) => {
    if (!resource || typeof resource !== "object" || Array.isArray(resource) ||
        !Object.hasOwn(RESOURCE_TYPES, resource.type)) {
      fail(`resource ${index} has an unknown type`);
    }
    const record = Buffer.alloc(RESOURCE_SIZE);
    const rights = rightsMask(resource.rights ?? [],
                              resource.type === "irq_optional");
    validateResourceRights(resource.type, rights, index);
    validateResourceShape(resource, index, resources, rights, ioBase, ioCount,
                          arch, config.id);
    if (rights & RIGHTS.grant && resource.type !== "mem_broker") {
      fail(`resource ${index} may request CAP_GRANT only for a memory broker`);
    }
    record.writeUInt8(RESOURCE_TYPES[resource.type], 0);
    record.writeUInt8(rights, 1);
    record.writeUInt16LE(unsigned(resource.reserved ?? 0, 16,
                                  `resource ${index} reserved`), 2);
    const parentResource = unsigned(resource.parent_resource ?? 0, 32,
                                    `resource ${index} parent_resource`);
    /* IRQ parent 0 is reserved for legacy serial; PCI parents are encoded
     * one-based so resource index 0 remains representable. */
    const parentWire = resource.type === "irq" &&
      resource.parent_resource !== undefined ? parentResource + 1 :
      parentResource;
    record.writeUInt32LE(unsigned(parentWire, 32,
                                  `resource ${index} encoded parent_resource`), 4);
    for (const [field, offset] of [["arg0", 8], ["arg1", 16], ["arg2", 24]]) {
      let value = resource[field] ?? 0;
      if (resource.type === "driver_module_image") {
        value = field === "arg0" ? resource.module_id :
          field === "arg1" ? resource.size : 0;
      } else if (resource.type === "platform_device" &&
          resource.compatible !== undefined) {
        value = field === "arg1"
          ? AARCH64_PLATFORM_MATCHES[resource.compatible]
          : 0;
      } else if (resource.type === "pci_match_subsystem" &&
                 field === "arg2") {
        value = unsigned(resource.subsystem_vendor_id, 16,
                         `resource ${index} subsystem_vendor_id`) * 0x10000 +
                unsigned(resource.subsystem_device_id, 16,
                         `resource ${index} subsystem_device_id`);
      } else if (resource.type === "firmware_blob") {
        value = field === "arg0" ? resource.firmware_id
          : field === "arg1" ? resource.size_bytes : 0;
      }
      record.writeBigUInt64LE(BigInt(unsigned(value, 64,
                                              `resource ${index} ${field}`)), offset);
    }
    return record;
  });
  return Buffer.concat([header, ...records]);
}

let arch = "x86_64";
let configPath;
let outputPath;
if (process.argv.length === 4) {
  configPath = process.argv[2];
  outputPath = process.argv[3];
} else if (process.argv.length === 6 && process.argv[2] === "--arch") {
  arch = process.argv[3];
  configPath = process.argv[4];
  outputPath = process.argv[5];
} else {
  console.error("usage: node make-driver-manifest.js [--arch x86_64|aarch64] <config.json> <output>");
  process.exit(2);
}

try {
  const payload = compile(JSON.parse(fs.readFileSync(configPath, "utf8")), arch);
  fs.mkdirSync(path.dirname(outputPath), { recursive: true });
  fs.writeFileSync(outputPath, payload);
  console.log(`${outputPath}: ${payload.length} bytes`);
} catch (error) {
  console.error(`manifest generation failed: ${error.message}`);
  process.exit(1);
}
