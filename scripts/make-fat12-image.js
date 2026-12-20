#!/usr/bin/env node
"use strict";

const fs = require("node:fs");

const SECTOR_SIZE = 512;
const TOTAL_SECTORS = 2880;
const FAT_SECTORS = 9;
const ROOT_ENTRIES = 224;
const ROOT_SECTORS = 14;
const DATA_START = 1 + 2 * FAT_SECTORS + ROOT_SECTORS;
const image = Buffer.alloc(SECTOR_SIZE * TOTAL_SECTORS);

function put16(offset, value) { image.writeUInt16LE(value, offset); }
function put32(offset, value) { image.writeUInt32LE(value, offset); }

/* FAT12 BPB for a 1.44 MiB floppy-style volume. */
image[0] = 0xEB;
image[1] = 0x3C;
image[2] = 0x90;
image.write("OS ", 3, 8, "ascii");
put16(11, SECTOR_SIZE);
image[13] = 1;
put16(14, 1);
image[16] = 2;
put16(17, ROOT_ENTRIES);
put16(19, TOTAL_SECTORS);
image[21] = 0xF0;
put16(22, FAT_SECTORS);
put16(24, 18);
put16(26, 2);
put32(28, 0);
put32(32, 0);
image[36] = 0;
image[38] = 0x29;
put32(39, 0x20261125);
image.write("OS RAM ", 43, 11, "ascii");
image.write("FAT12   ", 54, 8, "ascii");
image[510] = 0x55;
image[511] = 0xAA;

const fatOffset = SECTOR_SIZE;
image[fatOffset] = 0xF0;
image[fatOffset + 1] = 0xFF;
image[fatOffset + 2] = 0xFF;

function setFatCluster(cluster, value) {
  const offset = fatOffset + cluster + Math.floor(cluster / 2);
  if (cluster & 1) {
    image[offset] = (image[offset] & 0x0F) | ((value & 0x00F) << 4);
    image[offset + 1] = (value >> 4) & 0xFF;
  } else {
    image[offset] = value & 0xFF;
    image[offset + 1] = (image[offset + 1] & 0xF0) |
      ((value >> 8) & 0x0F);
  }
}

/* Cluster 2: README.TXT. Cluster 3: /etc directory. Clusters 4-5:
 * /etc/passwd and /etc/group. */
setFatCluster(2, 0xFFF);
setFatCluster(3, 0xFFF);
setFatCluster(4, 0xFFF);
setFatCluster(5, 0xFFF);
image.copy(image, fatOffset + FAT_SECTORS * SECTOR_SIZE, fatOffset,
  fatOffset + FAT_SECTORS * SECTOR_SIZE);

function directoryEntry(offset, name, attributes, cluster, size) {
  if (name.length !== 11)
    throw new Error(`directory entry name must be exactly 11 characters: ${name}`);
  image.write(name, offset, 11, "ascii");
  image[offset + 11] = attributes;
  put16(offset + 26, cluster);
  put32(offset + 28, size);
}

const readme = Buffer.from(
  "This file is served from the boot FAT12 volume through FatFs and VFS.\r\n",
  "ascii",
);
const passwd = Buffer.from("root:x:0:0:root:/:/bin/sh\n", "ascii");
const group = Buffer.from("root:x:0:\n", "ascii");
const rootOffset = (1 + 2 * FAT_SECTORS) * SECTOR_SIZE;
const etcOffset = (DATA_START + 1) * SECTOR_SIZE;

directoryEntry(rootOffset, "README  TXT", 0x20, 2, readme.length);
directoryEntry(rootOffset + 32, "ETC        ", 0x10, 3, 0);
directoryEntry(etcOffset, ".          ", 0x10, 3, 0);
directoryEntry(etcOffset + 32, "..         ", 0x10, 0, 0);
directoryEntry(etcOffset + 64, "PASSWD     ", 0x20, 4, passwd.length);
directoryEntry(etcOffset + 96, "GROUP      ", 0x20, 5, group.length);
readme.copy(image, DATA_START * SECTOR_SIZE);
passwd.copy(image, (DATA_START + 2) * SECTOR_SIZE);
group.copy(image, (DATA_START + 3) * SECTOR_SIZE);

const output = process.argv[2];
if (!output) throw new Error("usage: node make-fat12-image.js <output>");
fs.writeFileSync(output, image);
process.stdout.write(`created FAT12 boot volume: ${image.length} bytes\n`);
