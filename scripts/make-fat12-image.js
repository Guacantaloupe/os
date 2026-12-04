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
/* Cluster 2 terminates the single-file chain. */
image[fatOffset + 3] = 0xFF;
image[fatOffset + 4] = 0x0F;
image.copy(image, fatOffset + FAT_SECTORS * SECTOR_SIZE, fatOffset,
  fatOffset + FAT_SECTORS * SECTOR_SIZE);

const content = Buffer.from(
  "This file is served from the boot FAT12 volume through FatFs and VFS.\r\n",
  "ascii",
);
const rootOffset = (1 + 2 * FAT_SECTORS) * SECTOR_SIZE;
image.write("README  TXT", rootOffset, 11, "ascii");
image[rootOffset + 11] = 0x20;
put16(rootOffset + 26, 2);
put32(rootOffset + 28, content.length);
content.copy(image, DATA_START * SECTOR_SIZE);

const output = process.argv[2];
if (!output) throw new Error("usage: node make-fat12-image.js <output>");
fs.writeFileSync(output, image);
process.stdout.write(`created FAT12 boot volume: ${image.length} bytes\n`);
