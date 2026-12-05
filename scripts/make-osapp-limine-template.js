#!/usr/bin/env node
"use strict";

const fs = require("node:fs");
const path = require("node:path");

const REPOSITORY = path.resolve(__dirname, "..");
const APP_ID_RE = /^(?:[a-z0-9](?:[a-z0-9-]{0,61}[a-z0-9])?\.)+[a-z0-9](?:[a-z0-9-]{0,61}[a-z0-9])?$/;
const SLUG_RE = /^[a-z0-9-]{1,63}$/;
const SET_KEYS = ["formatVersion", "targetISA", "applications"];
const APP_KEYS = ["id", "slug", "moduleTag", "elfPath", "bootFilename"];

function fail(message) {
  throw new Error(message);
}

function insideRepository(absolutePath, label) {
  const relative = path.relative(REPOSITORY, absolutePath);
  if (!relative || relative === ".." || relative.startsWith(`..${path.sep}`) ||
      path.isAbsolute(relative)) {
    fail(`${label} must resolve inside the repository: ${absolutePath}`);
  }
  return relative;
}

function rejectLinks(absolutePath, label) {
  const relative = insideRepository(absolutePath, label);
  let current = REPOSITORY;
  for (const component of relative.split(path.sep)) {
    current = path.join(current, component);
    try {
      const details = fs.lstatSync(current);
      if (details.isSymbolicLink() ||
          (details.attributes !== undefined && (details.attributes & 0x400))) {
        fail(`${label} path contains a link or reparse point: ${current}`);
      }
    } catch (error) {
      if (error.code !== "ENOENT") throw error;
    }
  }
}

function resolveInput(value, label) {
  const candidate = path.resolve(REPOSITORY, value);
  insideRepository(candidate, label);
  rejectLinks(candidate, label);
  const resolved = fs.realpathSync(candidate);
  insideRepository(resolved, label);
  if (!fs.statSync(resolved).isFile()) fail(`${label} must be a regular file`);
  return resolved;
}

function safeOutputPath(value, inputs) {
  const output = path.resolve(REPOSITORY, value);
  insideRepository(output, "output config");
  rejectLinks(output, "output config");
  if (inputs.some((input) => path.resolve(input) === output)) {
    fail("output config must not overwrite either input");
  }
  const parent = path.dirname(output);
  if (!fs.existsSync(parent) || !fs.statSync(parent).isDirectory()) {
    fail(`output parent directory does not exist: ${parent}`);
  }
  return output;
}

function exactKeys(value, expected, label) {
  if (!value || typeof value !== "object" || Array.isArray(value)) {
    fail(`${label} must be an object`);
  }
  const actual = Object.keys(value).sort();
  const wanted = [...expected].sort();
  if (actual.length !== wanted.length ||
      actual.some((key, index) => key !== wanted[index])) {
    fail(`${label} must contain exactly: ${expected.join(", ")}`);
  }
}

function loadApplicationSet(setPath) {
  const text = fs.readFileSync(setPath, "utf8");
  if (text.startsWith("\uFEFF")) fail("application set must not contain a BOM");
  let set;
  try {
    set = JSON.parse(text);
  } catch (error) {
    fail(`application set is invalid JSON: ${error.message}`);
  }
  exactKeys(set, SET_KEYS, "application set");
  if (set.formatVersion !== 1 ||
      (set.targetISA !== "x86_64" && set.targetISA !== "aarch64") ||
      !Array.isArray(set.applications) || set.applications.length > 64) {
    fail("application set format, targetISA, or applications is invalid");
  }

  const seenIds = new Set();
  const seenSlugs = new Set();
  const seenBootFilenames = new Set();
  for (const [index, app] of set.applications.entries()) {
    const label = `applications[${index}]`;
    exactKeys(app, APP_KEYS, label);
    if (typeof app.id !== "string" || !APP_ID_RE.test(app.id)) {
      fail(`${label}.id is invalid`);
    }
    if (typeof app.slug !== "string" || !SLUG_RE.test(app.slug) ||
        app.id.split(".").at(-1) !== app.slug) {
      fail(`${label}.slug does not match the safe final ID component`);
    }
    if (app.moduleTag !== `osapp:${app.slug}`) {
      fail(`${label}.moduleTag does not match its slug`);
    }
    const expectedFilename = set.targetISA === "x86_64"
      ? `osapp-${app.slug}.elf` : `osapp-${app.slug}-aarch64.elf`;
    if (app.bootFilename !== expectedFilename) {
      fail(`${label}.bootFilename does not match targetISA and slug`);
    }
    if (typeof app.elfPath !== "string" || app.elfPath.includes("\\") ||
        path.posix.isAbsolute(app.elfPath) ||
        app.elfPath.split("/").some((part) => !part || part === "." || part === "..")) {
      fail(`${label}.elfPath must be a safe repository-relative POSIX path`);
    }
    if (path.posix.basename(app.elfPath) !== `${app.slug}.elf`) {
      fail(`${label}.elfPath must name the built <slug>.elf artifact`);
    }
    const elfPath = path.resolve(REPOSITORY, ...app.elfPath.split("/"));
    insideRepository(elfPath, `${label}.elfPath`);
    rejectLinks(elfPath, `${label}.elfPath`);
    const elfRealPath = fs.realpathSync(elfPath);
    insideRepository(elfRealPath, `${label}.elfPath`);
    const elfDetails = fs.statSync(elfRealPath);
    if (!elfDetails.isFile() || elfDetails.size === 0) {
      fail(`${label}.elfPath is missing or empty`);
    }
    if (seenIds.has(app.id)) fail(`duplicate application ID: ${app.id}`);
    if (seenSlugs.has(app.slug)) fail(`duplicate application slug: ${app.slug}`);
    if (seenBootFilenames.has(app.bootFilename)) {
      fail(`duplicate application boot filename: ${app.bootFilename}`);
    }
    seenIds.add(app.id);
    seenSlugs.add(app.slug);
    seenBootFilenames.add(app.bootFilename);
  }
  return set;
}

function lineEnding(line) {
  return line.endsWith("\r\n") ? "\r\n" : line.endsWith("\n") ? "\n" : "";
}

function makeTemplate(templateText, applicationSet) {
  const lines = templateText.match(/[^\n]*\n|[^\n]+$/g) || [];
  const pairs = [];
  for (let index = 0; index < lines.length; ++index) {
    const pathMatch = lines[index].match(/^([ \t]*)module_path:[ \t]*(\S+)[ \t]*(\r?\n)$/);
    if (!pathMatch) continue;
    const tagLine = lines[index + 1];
    const tagMatch = tagLine && tagLine.match(/^([ \t]*)module_string:[ \t]*(\S+)[ \t]*(\r?\n?)$/);
    if (!tagMatch) fail(`module_path at template line ${index + 1} has no paired module_string`);
    pairs.push({
      index,
      tag: tagMatch[2],
      pathIndent: pathMatch[1],
      tagIndent: tagMatch[1],
      pathEnding: pathMatch[3],
      tagEnding: lineEnding(tagLine),
    });
    ++index;
  }

  const appPairs = pairs.filter((pair) => pair.tag.startsWith("osapp:"));
  const replacement = appPairs[0] || pairs[0];
  if (applicationSet.applications.length && !replacement) {
    fail("template has no module pair whose indentation can anchor OS applications");
  }

  const remove = new Set(appPairs.map((pair) => pair.index));
  const insertAt = replacement ? replacement.index : -1;
  const pairNewline = replacement?.pathEnding || replacement?.tagEnding || "\n";
  const generated = replacement ? applicationSet.applications.map((app, index) => {
    const tagEnding = index + 1 < applicationSet.applications.length
      ? (replacement.tagEnding || pairNewline) : replacement.tagEnding;
    return `${replacement.pathIndent}module_path: boot():/${app.bootFilename}${replacement.pathEnding || pairNewline}` +
      `${replacement.tagIndent}module_string: ${app.moduleTag}${tagEnding}`;
  }) : [];

  const output = [];
  for (let index = 0; index < lines.length; ++index) {
    if (index === insertAt) output.push(...generated);
    if (remove.has(index)) {
      ++index;
      continue;
    }
    output.push(lines[index]);
  }
  return output.join("");
}

function main() {
  if (process.argv.length !== 5) {
    fail("usage: node make-osapp-limine-template.js <template> <app-set.json> <output>");
  }
  const templatePath = resolveInput(process.argv[2], "Limine template");
  const setPath = resolveInput(process.argv[3], "application set");
  const outputPath = safeOutputPath(process.argv[4], [templatePath, setPath]);
  const applicationSet = loadApplicationSet(setPath);
  const source = fs.readFileSync(templatePath, "utf8");
  const output = makeTemplate(source, applicationSet);
  const temporary = `${outputPath}.tmp-${process.pid}`;
  if (fs.existsSync(temporary)) fail(`temporary output already exists: ${temporary}`);
  try {
    fs.writeFileSync(temporary, output, { encoding: "utf8", flag: "wx" });
    fs.renameSync(temporary, outputPath);
  } finally {
    if (fs.existsSync(temporary)) fs.unlinkSync(temporary);
  }
  process.stdout.write(`Wrote ${applicationSet.applications.length} OS app module entries to ${outputPath}\n`);
}

try {
  main();
} catch (error) {
  process.stderr.write(`OS app Limine template: error: ${error.message}\n`);
  process.exitCode = 1;
}
