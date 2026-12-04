"use strict";

const crypto = require("node:crypto");
const fs = require("node:fs");
const path = require("node:path");

const BOOT_PREFIX = "boot():/";

function fail(message) {
  throw new Error(message);
}

function resolveBootFile(imageRoot, bootPath) {
  if (!bootPath.startsWith(BOOT_PREFIX)) {
    fail(`expected a ${BOOT_PREFIX} file path, got ${bootPath}`);
  }
  const root = fs.realpathSync(imageRoot);
  const relative = bootPath.slice(BOOT_PREFIX.length).replaceAll("/", path.sep);
  const absolute = path.resolve(root, relative);
  const realFile = fs.realpathSync(absolute);
  const fromRoot = path.relative(root, realFile);
  if (!fromRoot || fromRoot === ".." || fromRoot.startsWith(`..${path.sep}`) ||
      path.isAbsolute(fromRoot)) {
    fail(`boot path escapes the image root: ${bootPath}`);
  }
  return realFile;
}

function digestFile(filePath) {
  return crypto.createHash("blake2b512")
    .update(fs.readFileSync(filePath)).digest("hex");
}

function deduplicateModules(source) {
  const seen = new Map();
  return source.replace(
    /^([ \t]*module_path:[^\r\n]*\r?\n)([ \t]*module_string:[^\r\n]*)(\r?\n?)/gm,
    (pair, pathLine, stringLine, newline) => {
      const tagMatch = stringLine.match(/^\s*module_string:\s*(\S+)\s*$/);
      const pathMatch = pathLine.match(/^\s*module_path:\s*(\S+)\s*$/);
      if (!tagMatch || !pathMatch) {
        fail(`malformed Limine module pair: ${pair.trim()}`);
      }
      const tag = tagMatch[1];
      const previousPath = seen.get(tag);
      if (previousPath !== undefined) {
        if (previousPath !== pathMatch[1]) {
          fail(`duplicate Limine module tag has different paths: ${tag}`);
        }
        return "";
      }
      seen.set(tag, pathMatch[1]);
      return pathLine + stringLine + newline;
    },
  );
}

function makeLimineConfig(templatePath, imageRoot, outputPath) {
  const source = deduplicateModules(fs.readFileSync(templatePath, "utf8"));
  let pathCount = 0;
  const output = source.split(/(?<=\n)/).map((line) => {
    if (!/^\s*(?:path|module_path|dtb_path):/.test(line)) return line;
    const match = line.match(/^([ \t]*(?:path|module_path|dtb_path):[ \t]*)(\S+)([ \t]*\r?\n?)$/);
    if (!match) fail(`malformed Limine path line: ${line.trim()}`);
    const bootPath = match[2];
    if (bootPath.includes("#")) {
      fail(`template path already contains a digest: ${bootPath}`);
    }
    const digest = digestFile(resolveBootFile(imageRoot, bootPath));
    pathCount++;
    return `${match[1]}${bootPath}#${digest}${match[3]}`;
  }).join("");
  if (!pathCount) fail("Limine config contains no kernel/module paths");
  fs.writeFileSync(outputPath, output, "utf8");
  const verified = verifyLimineConfig(imageRoot, outputPath);
  return { generated: pathCount, verified };
}

function verifyLimineConfig(imageRoot, configPath) {
  const lines = fs.readFileSync(configPath, "utf8").split(/\r?\n/);
  let checked = 0;
  for (const line of lines) {
    if (!/^\s*(?:path|module_path|dtb_path):/.test(line)) continue;
    const match = line.match(/^\s*(?:path|module_path|dtb_path):\s*(\S+)\s*$/);
    if (!match) fail(`malformed Limine path line: ${line.trim()}`);
    const bootPath = match[1];
    const marker = bootPath.lastIndexOf("#");
    if (marker < 0) fail(`missing file digest in Limine path: ${bootPath}`);
    const unhashedPath = bootPath.slice(0, marker);
    const expected = bootPath.slice(marker + 1);
    if (!/^[0-9a-f]{128}$/.test(expected)) {
      fail(`invalid BLAKE2b-512 digest in Limine path: ${bootPath}`);
    }
    const actual = digestFile(resolveBootFile(imageRoot, unhashedPath));
    if (actual !== expected) fail(`digest mismatch for ${unhashedPath}`);
    checked++;
  }
  if (!checked) fail("Limine config contains no hashed kernel/module paths");
  return checked;
}

module.exports = { makeLimineConfig, verifyLimineConfig };
