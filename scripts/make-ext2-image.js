#!/usr/bin/env node
"use strict";

const fs = require("node:fs");

const BLOCK_SIZE = 1024;
const BLOCK_COUNT = 8192;
const INODE_COUNT = 128;
const INODE_SIZE = 128;
const INODE_TABLE_BLOCKS = INODE_COUNT * INODE_SIZE / BLOCK_SIZE;
const BLOCK_BITMAP = 3;
const INODE_BITMAP = 4;
const INODE_TABLE = 5;
const ROOT_DIR_BLOCK = INODE_TABLE + INODE_TABLE_BLOCKS;
const README_BLOCK = ROOT_DIR_BLOCK + 1;
const SYSTEM_DIR_BLOCK = README_BLOCK + 1;
const APPS_DIR_BLOCK = SYSTEM_DIR_BLOCK + 1;
const FIRST_FILE_BLOCK = APPS_DIR_BLOCK + 1;
const SYSTEM_INODE = 11;
const APPS_INODE = 12;
const HELLO_INODE = 13;
const image = Buffer.alloc(BLOCK_SIZE * BLOCK_COUNT);
const content = Buffer.from(
  "This file is served from the ext filesystem through lwext4 and VFS.\r\n",
  "ascii",
);

function put16(offset, value) { image.writeUInt16LE(value, offset); }
function put32(offset, value) { image.writeUInt32LE(value >>> 0, offset); }

const output = process.argv[2];
if (!output)
  throw new Error("usage: make-ext2-image.js <output> [Linux child ELF] [OS-native Hello ELF]");
const linuxBytes = process.argv[3]
  ? fs.readFileSync(process.argv[3]) : Buffer.alloc(0);
const helloBytes = process.argv[4]
  ? fs.readFileSync(process.argv[4]) : Buffer.alloc(0);

/* Minimal one-group 1 KiB-block ext2 image. Its one block bitmap covers the
 * full 8192-block group. It is mounted as a private RAM copy and is volatile;
 * this image is boot provisioning, not an in-OS package installer. */
let nextFileBlock = FIRST_FILE_BLOCK;
let lastAllocatedBlock = APPS_DIR_BLOCK;

function writeInode(number, mode, size, links, blocks, sectors) {
  const offset = INODE_TABLE * BLOCK_SIZE + (number - 1) * INODE_SIZE;
  put16(offset + 0, mode);
  put32(offset + 4, size);
  put32(offset + 8, 0x6724A000);
  put32(offset + 12, 0x6724A000);
  put32(offset + 16, 0x6724A000);
  put16(offset + 26, links);
  put32(offset + 28, sectors);
  for (let i = 0; i < Math.min(blocks.length, 12); ++i)
    put32(offset + 40 + i * 4, blocks[i]);
  if (blocks.length > 12) put32(offset + 40 + 12 * 4, blocks[12]);
}

function allocateFile(number, bytes, executable) {
  if (!bytes.length) return;
  const dataBlocks = Math.ceil(bytes.length / BLOCK_SIZE);
  const indirectCount = Math.max(0, dataBlocks - 12);
  if (indirectCount > BLOCK_SIZE / 4)
    throw new Error(`inode ${number} exceeds ext2 single-indirect limit`);
  const data = [];
  for (let i = 0; i < dataBlocks; ++i) data.push(nextFileBlock++);
  const indirect = indirectCount ? nextFileBlock++ : 0;
  if (nextFileBlock - 1 >= BLOCK_COUNT)
    throw new Error("executables do not fit in the ext2 demo image");

  for (let i = 0; i < dataBlocks; ++i) {
    const start = i * BLOCK_SIZE;
    bytes.copy(image, data[i] * BLOCK_SIZE, start,
               Math.min(start + BLOCK_SIZE, bytes.length));
  }
  const inodeBlocks = data.slice(0, 12);
  if (indirect) {
    inodeBlocks.push(indirect);
    for (let i = 12; i < dataBlocks; ++i)
      put32(indirect * BLOCK_SIZE + (i - 12) * 4, data[i]);
  }
  writeInode(number, executable ? 0x81ED : 0x81A4, bytes.length, 1,
             inodeBlocks, (dataBlocks + (indirect ? 1 : 0)) * 2);
  lastAllocatedBlock = nextFileBlock - 1;
}

function writeDirectory(block, entries) {
  let offset = block * BLOCK_SIZE;
  for (let i = 0; i < entries.length; ++i) {
    const [name, inode, type] = entries[i];
    const nameBytes = Buffer.from(name, "ascii");
    const minimum = (8 + nameBytes.length + 3) & ~3;
    const recordLength = i === entries.length - 1
      ? BLOCK_SIZE - (offset - block * BLOCK_SIZE) : minimum;
    if (recordLength < minimum || recordLength > 0xFFFF)
      throw new Error(`invalid ext2 directory record for ${name}`);
    put32(offset, inode);
    put16(offset + 4, recordLength);
    image[offset + 6] = nameBytes.length;
    image[offset + 7] = type;
    nameBytes.copy(image, offset + 8);
    offset += recordLength;
  }
  if (offset !== (block + 1) * BLOCK_SIZE)
    throw new Error("ext2 directory did not fill its block");
}

allocateFile(4, linuxBytes, true);
allocateFile(HELLO_INODE, helloBytes, true);

const freeBlocks = BLOCK_COUNT - lastAllocatedBlock - 1;
let allocatedInodes = 12; // ext2-reserved 1..10, plus system and apps dirs
if (helloBytes.length) ++allocatedInodes;
const freeInodes = INODE_COUNT - allocatedInodes;

/* Superblock. */
const sb = BLOCK_SIZE;
put32(sb + 0, INODE_COUNT);
put32(sb + 4, BLOCK_COUNT);
put32(sb + 12, freeBlocks);
put32(sb + 16, freeInodes);
put32(sb + 20, 1); // first data block
put32(sb + 24, 0); // log2(block size / 1024)
put32(sb + 28, 0); // log2(fragment size / 1024)
put32(sb + 32, 8192);
put32(sb + 36, 8192);
put32(sb + 40, INODE_COUNT);
put16(sb + 56, 0xEF53);
put16(sb + 58, 1); // valid filesystem
put16(sb + 60, 1); // continue on errors
put32(sb + 76, 1); // dynamic revision
put32(sb + 84, 11); // first non-reserved inode
put16(sb + 88, INODE_SIZE);
put32(sb + 96, 2); // FILETYPE directory entries
put32(sb + 100, 1); // SPARSE_SUPER read-only compatible feature
image.write("OS-EXT2-DEMO", sb + 120, "ascii");
for (let i = 0; i < 16; ++i) image[sb + 104 + i] = (i * 29 + 7) & 0xFF;

/* One block group: block bitmap, inode bitmap, inode table. */
const gd = 2 * BLOCK_SIZE;
put32(gd + 0, BLOCK_BITMAP);
put32(gd + 4, INODE_BITMAP);
put32(gd + 8, INODE_TABLE);
put16(gd + 12, freeBlocks);
put16(gd + 14, freeInodes);
put16(gd + 16, 3); // root, system and apps directories

for (let block = 1; block <= lastAllocatedBlock; ++block) {
  const bit = block - 1; // bitmap bit zero describes first_data_block (1)
  image[BLOCK_BITMAP * BLOCK_SIZE + (bit >> 3)] |= 1 << (bit & 7);
}
function markInode(number) {
  const bit = number - 1;
  image[INODE_BITMAP * BLOCK_SIZE + (bit >> 3)] |= 1 << (bit & 7);
}
for (let inode = 1; inode <= 10; ++inode) markInode(inode);
markInode(SYSTEM_INODE);
markInode(APPS_INODE);
if (helloBytes.length) markInode(HELLO_INODE);

writeInode(2, 0x41ED, BLOCK_SIZE, 3, [ROOT_DIR_BLOCK], 2);
writeInode(3, 0x81A4, content.length, 1, [README_BLOCK], 2);
writeInode(SYSTEM_INODE, 0x41ED, BLOCK_SIZE, 3, [SYSTEM_DIR_BLOCK], 2);
writeInode(APPS_INODE, 0x41ED, BLOCK_SIZE, 2, [APPS_DIR_BLOCK], 2);
content.copy(image, README_BLOCK * BLOCK_SIZE);

const rootEntries = [
  [".", 2, 2], ["..", 2, 2], ["README.TXT", 3, 1],
  ["system", SYSTEM_INODE, 2],
];
if (linuxBytes.length) rootEntries.push(["linux-exec-child", 4, 1]);
writeDirectory(ROOT_DIR_BLOCK, rootEntries);
writeDirectory(SYSTEM_DIR_BLOCK, [
  [".", SYSTEM_INODE, 2], ["..", 2, 2], ["apps", APPS_INODE, 2],
]);
const appEntries = [[".", APPS_INODE, 2], ["..", SYSTEM_INODE, 2]];
if (helloBytes.length) appEntries.push(["hello.elf", HELLO_INODE, 1]);
writeDirectory(APPS_DIR_BLOCK, appEntries);

fs.writeFileSync(output, image);
process.stdout.write(`created ext2 demo volume: ${image.length} bytes\n`);
