#!/usr/bin/env node
"use strict";

const fs = require("node:fs");
const path = require("node:path");

const BLOCK_SIZE = 1024;
// The boot-provisioned RAM disk is copied by the bounded bootdisk service.
// Keep the image at 2 MiB; the previous 8 MiB container exceeded that service's
// 4 MiB limit even when almost all blocks were free.
const BLOCK_COUNT = 2048;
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
const FIRST_APP_INODE = 13;
const MAX_INDIRECT_POINTERS = BLOCK_SIZE / 4;
const MAX_FILE_DATA_BLOCKS = 12 + MAX_INDIRECT_POINTERS;
const MAX_FILE_BYTES = MAX_FILE_DATA_BLOCKS * BLOCK_SIZE;
const MAX_APP_SET_BYTES = 1024 * 1024;
const image = Buffer.alloc(BLOCK_SIZE * BLOCK_COUNT);
const content = Buffer.from(
  "This file is served from the ext filesystem through lwext4 and VFS.\r\n",
  "ascii",
);
const repoRoot = fs.realpathSync(path.resolve(__dirname, ".."));

function fail(message) {
  throw new Error(message);
}

function put16(offset, value) { image.writeUInt16LE(value, offset); }
function put32(offset, value) { image.writeUInt32LE(value >>> 0, offset); }

function expectObject(value, label, fields) {
  if (!value || typeof value !== "object" || Array.isArray(value))
    fail(`${label} must be a JSON object`);
  const keys = Object.keys(value);
  if (keys.length !== fields.length || fields.some((field) => !keys.includes(field)))
    fail(`${label} must contain exactly: ${fields.join(", ")}`);
}

function isInsideRepo(target) {
  const relative = path.relative(repoRoot, target);
  return relative !== "" && relative !== ".." &&
    !relative.startsWith(`..${path.sep}`) && !path.isAbsolute(relative);
}

function readRepoElf(elfPath, label) {
  if (typeof elfPath !== "string" || !elfPath ||
      Buffer.byteLength(elfPath, "utf8") > 240 || elfPath.includes("\\") ||
      path.posix.isAbsolute(elfPath) || elfPath.includes(":") ||
      !elfPath.endsWith(".elf"))
    fail(`${label}.elfPath must be a repo-relative .elf path using '/'`);
  const components = elfPath.split("/");
  if (components.some((part) => !part || part === "." || part === ".."))
    fail(`${label}.elfPath contains an unsafe path component`);

  const unresolved = path.resolve(repoRoot, ...components);
  if (!isInsideRepo(unresolved))
    fail(`${label}.elfPath resolves outside the repository`);
  let current = repoRoot;
  for (const component of components) {
    current = path.join(current, component);
    const metadata = fs.lstatSync(current);
    if (metadata.isSymbolicLink())
      fail(`${label}.elfPath contains a symbolic link`);
  }
  const resolved = fs.realpathSync(unresolved);
  if (!isInsideRepo(resolved))
    fail(`${label}.elfPath resolves outside the repository`);

  const fd = fs.openSync(resolved, "r");
  try {
    const metadata = fs.fstatSync(fd);
    if (!metadata.isFile() || metadata.size <= 0 || metadata.size > MAX_FILE_BYTES)
      fail(`${label}.elfPath must be a nonempty regular file no larger than ${MAX_FILE_BYTES} bytes`);
    const bytes = Buffer.allocUnsafe(metadata.size);
    let offset = 0;
    while (offset < bytes.length) {
      const received = fs.readSync(fd, bytes, offset, bytes.length - offset, offset);
      if (!received) fail(`${label}.elfPath changed or ended while being read`);
      offset += received;
    }
    const extra = Buffer.allocUnsafe(1);
    if (fs.readSync(fd, extra, 0, 1, bytes.length) !== 0 ||
        fs.fstatSync(fd).size !== metadata.size)
      fail(`${label}.elfPath changed while being read`);
    return bytes;
  } finally {
    fs.closeSync(fd);
  }
}

function readBoundedInput(inputPath, label, maximumSize = MAX_FILE_BYTES) {
  const fd = fs.openSync(inputPath, "r");
  try {
    const metadata = fs.fstatSync(fd);
    if (!metadata.isFile() || metadata.size > maximumSize)
      fail(`${label} must be a regular file no larger than ${maximumSize} bytes`);
    if (metadata.size === 0) return Buffer.alloc(0);
    const bytes = Buffer.allocUnsafe(metadata.size);
    let offset = 0;
    while (offset < bytes.length) {
      const received = fs.readSync(fd, bytes, offset, bytes.length - offset, offset);
      if (!received) fail(`${label} changed or ended while being read`);
      offset += received;
    }
    const extra = Buffer.allocUnsafe(1);
    if (fs.readSync(fd, extra, 0, 1, bytes.length) !== 0 ||
        fs.fstatSync(fd).size !== metadata.size)
      fail(`${label} changed while being read`);
    return bytes;
  } finally {
    fs.closeSync(fd);
  }
}

function validateElf(bytes, targetISA, label) {
  const expectedMachine = targetISA === "x86_64" ? 62 : 183;
  if (bytes.length < 20 || bytes[0] !== 0x7F ||
      bytes[1] !== 0x45 || bytes[2] !== 0x4C || bytes[3] !== 0x46 ||
      bytes[4] !== 2 || bytes[5] !== 1 ||
      bytes.readUInt16LE(18) !== expectedMachine)
    fail(`${label}.elfPath is not a little-endian ELF64 image for ${targetISA}`);
}

function readAppSet(appSetPath) {
  if (!appSetPath) return [];
  const jsonBytes = readBoundedInput(appSetPath, "app set", MAX_APP_SET_BYTES);
  if (jsonBytes.length === 0)
    fail("app set must be a nonempty JSON file");
  const jsonText = jsonBytes.toString("utf8");
  if (!Buffer.from(jsonText, "utf8").equals(jsonBytes))
    fail("app set is not valid UTF-8");

  let appSet;
  try {
    appSet = JSON.parse(jsonText);
  } catch (error) {
    fail(`app set is not valid JSON: ${error.message}`);
  }
  expectObject(appSet, "app set", ["formatVersion", "targetISA", "applications"]);
  if (appSet.formatVersion !== 1)
    fail("app set formatVersion must be 1");
  if (appSet.targetISA !== "x86_64" && appSet.targetISA !== "aarch64")
    fail("app set targetISA must be x86_64 or aarch64");
  if (!Array.isArray(appSet.applications))
    fail("app set applications must be a JSON array");
  if (appSet.applications.length > INODE_COUNT - FIRST_APP_INODE + 1)
    fail(`app set exceeds the ${INODE_COUNT - FIRST_APP_INODE + 1}-application inode limit`);

  const appIdPattern = /^(?:[a-z0-9](?:[a-z0-9-]{0,61}[a-z0-9])?\.)+[a-z0-9](?:[a-z0-9-]{0,61}[a-z0-9])?$/;
  const slugPattern = /^[a-z0-9](?:[a-z0-9-]{0,61}[a-z0-9])?$/;
  const seenIds = new Set();
  const seenSlugs = new Set();
  const applications = [];
  for (let index = 0; index < appSet.applications.length; ++index) {
    const application = appSet.applications[index];
    const label = `app set applications[${index}]`;
    expectObject(application, label,
      ["id", "slug", "moduleTag", "elfPath", "bootFilename"]);
    const { id, slug, moduleTag, elfPath, bootFilename } = application;
    if (typeof id !== "string" || Buffer.byteLength(id, "utf8") > 128 ||
        !appIdPattern.test(id))
      fail(`${label}.id is not a valid OS application ID`);
    if (typeof slug !== "string" || !slugPattern.test(slug) ||
        id.slice(id.lastIndexOf(".") + 1) !== slug)
      fail(`${label}.slug must be the final application ID component`);
    if (typeof moduleTag !== "string" || moduleTag !== `osapp:${slug}`)
      fail(`${label}.moduleTag must be osapp:<slug>`);
    const expectedBootFilename = appSet.targetISA === "x86_64"
      ? `osapp-${slug}.elf` : `osapp-${slug}-aarch64.elf`;
    if (typeof bootFilename !== "string" ||
        bootFilename !== expectedBootFilename ||
        Buffer.byteLength(bootFilename, "ascii") > 255)
      fail(`${label}.bootFilename must be osapp-<slug>.elf and fit an ext2 name`);
    if (seenIds.has(id) || seenSlugs.has(slug))
      fail(`${label} duplicates an application ID or slug`);
    seenIds.add(id);
    seenSlugs.add(slug);

    const bytes = readRepoElf(elfPath, label);
    validateElf(bytes, appSet.targetISA, label);
    applications.push({
      id,
      slug,
      filename: `${slug}.elf`,
      bootFilename,
      bytes,
    });
  }
  return applications;
}

const args = process.argv.slice(2);
const output = args.shift();
if (!output)
  fail("usage: make-ext2-image.js <output> [Linux child ELF] [OS-native Hello ELF] [--app-set <json>]");

const positional = [];
let appSetPath = null;
for (let index = 0; index < args.length; ++index) {
  if (args[index] === "--app-set") {
    if (appSetPath !== null || index + 1 >= args.length || args[index + 1].startsWith("--"))
      fail("--app-set requires one JSON path and may be specified once");
    appSetPath = args[++index];
  } else if (args[index].startsWith("--")) {
    fail(`unknown option: ${args[index]}`);
  } else {
    positional.push(args[index]);
  }
}
if (positional.length > 2)
  fail("usage: make-ext2-image.js <output> [Linux child ELF] [OS-native Hello ELF] [--app-set <json>]");

const linuxBytes = positional[0]
  ? readBoundedInput(positional[0], "Linux child image")
  : Buffer.alloc(0);
const helloBytes = positional[1]
  ? readBoundedInput(positional[1], "OS-native Hello image")
  : Buffer.alloc(0);
if (positional[0] && linuxBytes.length > MAX_FILE_BYTES)
  fail(`Linux child image exceeds the ${MAX_FILE_BYTES}-byte ext2 inode limit`);
const appSetApplications = readAppSet(appSetPath);
if (appSetPath) {
  if (helloBytes.length)
    fail("do not combine the legacy Hello ELF argument with --app-set; include Hello in the app set instead");
}

const applications = [];
if (helloBytes.length) {
  applications.push({
    id: "org.os.example.hello",
    slug: "hello",
    filename: "hello.elf",
    bytes: helloBytes,
  });
}
applications.push(...appSetApplications);
if (applications.length > INODE_COUNT - FIRST_APP_INODE + 1)
  fail(`application set exceeds the ${INODE_COUNT - FIRST_APP_INODE + 1}-application inode limit`);
const applicationNames = new Set();
for (const application of applications) {
  const nameBytes = Buffer.from(application.filename, "ascii");
  if (!nameBytes.length || nameBytes.length > 255 ||
      nameBytes.toString("ascii") !== application.filename ||
      applicationNames.has(application.filename))
    fail(`invalid or duplicate ext2 application filename: ${application.filename}`);
  applicationNames.add(application.filename);
  if (!application.bytes.length || application.bytes.length > MAX_FILE_BYTES)
    fail(`application ${application.filename} is empty or exceeds ${MAX_FILE_BYTES} bytes`);
}

/* This one-group ext2 image is a boot-provisioned RAM volume, not persistent
 * package storage. Keep its layout bounded by its single block and inode maps. */
let nextFileBlock = FIRST_FILE_BLOCK;

function reserveBlocks(count, label) {
  if (!Number.isInteger(count) || count < 0 || count > BLOCK_COUNT - nextFileBlock)
    fail(`${label} does not fit in the ext2 demo image`);
  const blocks = [];
  for (let index = 0; index < count; ++index)
    blocks.push(nextFileBlock++);
  return blocks;
}

function writeInode(number, mode, size, links, blocks, sectors) {
  if (!Number.isInteger(number) || number < 1 || number > INODE_COUNT ||
      !Number.isInteger(size) || size < 0 || size > 0xFFFFFFFF ||
      !Number.isInteger(links) || links < 0 || links > 0xFFFF ||
      !Array.isArray(blocks) || blocks.length > MAX_FILE_DATA_BLOCKS + 1 ||
      !Number.isInteger(sectors) || sectors < 0 || sectors > 0xFFFFFFFF)
    fail(`inode ${number} has out-of-range ext2 metadata`);
  const offset = INODE_TABLE * BLOCK_SIZE + (number - 1) * INODE_SIZE;
  put16(offset + 0, mode);
  put32(offset + 4, size);
  put32(offset + 8, 0x6724A000);
  put32(offset + 12, 0x6724A000);
  put32(offset + 16, 0x6724A000);
  put16(offset + 26, links);
  put32(offset + 28, sectors);
  for (let index = 0; index < Math.min(blocks.length, 12); ++index)
    put32(offset + 40 + index * 4, blocks[index]);
  if (blocks.length > 12)
    put32(offset + 40 + 12 * 4, blocks[12]);
}

function inodeBlockList(dataBlocks, indirectBlock, label) {
  if (dataBlocks.length > MAX_FILE_DATA_BLOCKS)
    fail(`${label} exceeds the ext2 single-indirect block limit`);
  const inodeBlocks = dataBlocks.slice(0, 12);
  if (dataBlocks.length > 12) {
    if (!indirectBlock) fail(`${label} is missing its ext2 indirect block`);
    inodeBlocks.push(indirectBlock);
    for (let index = 12; index < dataBlocks.length; ++index)
      put32(indirectBlock * BLOCK_SIZE + (index - 12) * 4,
        dataBlocks[index]);
  }
  return inodeBlocks;
}

function allocateFile(number, bytes, executable, label) {
  if (!bytes.length) return;
  if (bytes.length > MAX_FILE_BYTES)
    fail(`${label} exceeds the ${MAX_FILE_BYTES}-byte ext2 inode limit`);
  const dataBlockCount = Math.ceil(bytes.length / BLOCK_SIZE);
  const indirectBlockCount = dataBlockCount > 12 ? 1 : 0;
  const allocated = reserveBlocks(dataBlockCount + indirectBlockCount, label);
  const dataBlocks = allocated.slice(0, dataBlockCount);
  const indirectBlock = indirectBlockCount ? allocated[dataBlockCount] : 0;
  for (let index = 0; index < dataBlockCount; ++index) {
    const start = index * BLOCK_SIZE;
    bytes.copy(image, dataBlocks[index] * BLOCK_SIZE, start,
      Math.min(start + BLOCK_SIZE, bytes.length));
  }
  const blocks = inodeBlockList(dataBlocks, indirectBlock, label);
  writeInode(number, executable ? 0x81ED : 0x81A4, bytes.length, 1,
    blocks, (dataBlockCount + indirectBlockCount) * 2);
}

function packDirectory(entries, label) {
  const blocks = [{ entries: [], used: 0 }];
  for (const [name, inode, type] of entries) {
    const nameBytes = Buffer.from(name, "ascii");
    if (!nameBytes.length || nameBytes.length > 255 ||
        nameBytes.toString("ascii") !== name ||
        !Number.isInteger(inode) || inode < 1 || inode > INODE_COUNT ||
        (type !== 1 && type !== 2))
      fail(`${label} contains an invalid ext2 directory entry`);
    const minimum = (8 + nameBytes.length + 3) & ~3;
    if (minimum > BLOCK_SIZE)
      fail(`${label} entry name exceeds one ext2 directory block`);
    let block = blocks[blocks.length - 1];
    if (block.used + minimum > BLOCK_SIZE) {
      blocks.push({ entries: [], used: 0 });
      block = blocks[blocks.length - 1];
    }
    block.entries.push({ name, nameBytes, inode, type, minimum });
    block.used += minimum;
  }
  for (const block of blocks) {
    for (const entry of block.entries)
      entry.recordLength = entry.minimum;
    const last = block.entries[block.entries.length - 1];
    if (!last) fail(`${label} generated an empty directory block`);
    last.recordLength = last.minimum + BLOCK_SIZE - block.used;
  }
  if (blocks.length > MAX_FILE_DATA_BLOCKS)
    fail(`${label} exceeds the ext2 directory inode block limit`);
  return blocks;
}

function writeDirectory(directoryBlocks, layout, inodeNumber, links,
                        indirectBlock, label) {
  if (directoryBlocks.length !== layout.length || !layout.length)
    fail(`${label} block layout does not match its ext2 inode`);
  for (let blockIndex = 0; blockIndex < layout.length; ++blockIndex) {
    const blockNumber = directoryBlocks[blockIndex];
    if (blockNumber < 1 || blockNumber >= BLOCK_COUNT)
      fail(`${label} contains an invalid ext2 block pointer`);
    let offset = blockNumber * BLOCK_SIZE;
    const blockEnd = offset + BLOCK_SIZE;
    for (const entry of layout[blockIndex].entries) {
      if (entry.recordLength < entry.minimum ||
          entry.recordLength > 0xFFFF || offset + entry.recordLength > blockEnd)
        fail(`${label} has an invalid ext2 directory record length`);
      put32(offset, entry.inode);
      put16(offset + 4, entry.recordLength);
      image[offset + 6] = entry.nameBytes.length;
      image[offset + 7] = entry.type;
      entry.nameBytes.copy(image, offset + 8);
      offset += entry.recordLength;
    }
    if (offset !== blockEnd)
      fail(`${label} directory block does not fill 1 KiB`);
  }
  const allocated = directoryBlocks.slice();
  if (indirectBlock) {
    allocated.push(indirectBlock);
  }
  const inodeBlocks = inodeBlockList(directoryBlocks, indirectBlock, label);
  writeInode(inodeNumber, 0x41ED, directoryBlocks.length * BLOCK_SIZE,
    links, inodeBlocks, allocated.length * 2);
}

const appDirectoryEntries = [[".", APPS_INODE, 2], ["..", SYSTEM_INODE, 2]];
let nextAppInode = FIRST_APP_INODE;
const applicationInodes = [];
for (const application of applications) {
  if (nextAppInode > INODE_COUNT)
    fail("applications exceed the ext2 inode table capacity");
  application.inode = nextAppInode++;
  applicationInodes.push(application.inode);
  appDirectoryEntries.push([application.filename, application.inode, 1]);
}
const appDirectoryLayout = packDirectory(appDirectoryEntries, "/system/apps");
const appDirectoryBlocks = [APPS_DIR_BLOCK];
if (appDirectoryLayout.length > 1)
  appDirectoryBlocks.push(...reserveBlocks(appDirectoryLayout.length - 1,
    "/system/apps directory growth"));
const appDirectoryIndirectBlock = appDirectoryBlocks.length > 12
  ? reserveBlocks(1, "/system/apps directory indirect block")[0]
  : 0;

allocateFile(4, linuxBytes, true, "/linux-exec-child");
for (const application of applications)
  allocateFile(application.inode, application.bytes, true,
    `/system/apps/${application.filename}`);

const rootEntries = [
  [".", 2, 2], ["..", 2, 2], ["README.TXT", 3, 1],
  ["system", SYSTEM_INODE, 2],
];
if (linuxBytes.length) rootEntries.push(["linux-exec-child", 4, 1]);
const rootLayout = packDirectory(rootEntries, "/");
const systemLayout = packDirectory([
  [".", SYSTEM_INODE, 2], ["..", 2, 2], ["apps", APPS_INODE, 2],
], "/system");
const rootBlocks = [ROOT_DIR_BLOCK];
const systemBlocks = [SYSTEM_DIR_BLOCK];
if (rootLayout.length !== 1 || systemLayout.length !== 1)
  fail("static root directories unexpectedly exceed one block");

const lastAllocatedBlock = nextFileBlock - 1;
const freeBlocks = BLOCK_COUNT - lastAllocatedBlock - 1;
const allocatedInodes = 12 + applications.length;
const freeInodes = INODE_COUNT - allocatedInodes;
if (freeInodes < 0 || freeBlocks < 0)
  fail("generated image exceeds its ext2 block or inode capacity");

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
for (let index = 0; index < 16; ++index)
  image[sb + 104 + index] = (index * 29 + 7) & 0xFF;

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
// The ext2 bitmap is one full block even when the final filesystem group is
// smaller; mark bits beyond s_blocks_count as unavailable.
for (let bit = BLOCK_COUNT - 1; bit < BLOCK_SIZE * 8; ++bit)
  image[BLOCK_BITMAP * BLOCK_SIZE + (bit >> 3)] |= 1 << (bit & 7);
function markInode(number) {
  if (!Number.isInteger(number) || number < 1 || number > INODE_COUNT)
    fail(`cannot mark out-of-range ext2 inode ${number}`);
  const bit = number - 1;
  image[INODE_BITMAP * BLOCK_SIZE + (bit >> 3)] |= 1 << (bit & 7);
}
for (let inode = 1; inode <= 10; ++inode) markInode(inode);
markInode(SYSTEM_INODE);
markInode(APPS_INODE);
for (const inode of applicationInodes) markInode(inode);

writeDirectory(rootBlocks, rootLayout, 2, 3, 0, "/");
writeDirectory(systemBlocks, systemLayout, SYSTEM_INODE, 3, 0, "/system");
writeDirectory(appDirectoryBlocks, appDirectoryLayout, APPS_INODE, 2,
  appDirectoryIndirectBlock, "/system/apps");
writeInode(3, 0x81A4, content.length, 1, [README_BLOCK], 2);
content.copy(image, README_BLOCK * BLOCK_SIZE);

fs.writeFileSync(output, image);
process.stdout.write(
  `created ext2 demo volume: ${image.length} bytes; ` +
  `${applications.length} OS-native app image(s) installed\n`,
);
