#!/usr/bin/env node
"use strict";

const crypto = require("node:crypto");
const fs = require("node:fs");
const path = require("node:path");
const { spawnSync } = require("node:child_process");
const { verifyLimineConfig } = require("./limine-config.js");

// Limine 12.11.1 stores the enrolled BLAKE2b-512 config digest as 128 ASCII
// hexadecimal characters immediately after this marker in the EFI image.
const CONFIG_HASH_MARKER = "++CONFIG_B2SUM_SIGNATURE++";
const CONFIG_HASH_LENGTH = 128;
const CONFIG_HASH_HEX = /^[0-9a-f]{128}$/i;
const CONFIG_HASH_RESET = /^0{128}$/;

function fail(message) {
  throw new Error(message);
}

function run(executable, args) {
  const result = spawnSync(executable, args, { encoding: "utf8" });
  if (result.error) fail(`could not run ${executable}: ${result.error.message}`);
  if (result.status !== 0) {
    fail(`${path.basename(executable)} failed (${result.status}): ` +
         (result.stderr || result.stdout || "no diagnostic output").trim());
  }
}

function verifyEnrolledConfigHash(efiPath, expectedHash) {
  if (!CONFIG_HASH_HEX.test(expectedHash) ||
      CONFIG_HASH_RESET.test(expectedHash)) {
    fail("expected Limine config digest is not an active 128-character hexadecimal value");
  }

  const image = fs.readFileSync(efiPath);
  const marker = Buffer.from(CONFIG_HASH_MARKER, "ascii");
  const markerOffset = image.indexOf(marker);
  if (markerOffset < 0) {
    fail(`Limine config-hash marker is missing from ${efiPath}`);
  }
  if (image.indexOf(marker, markerOffset + 1) >= 0) {
    fail(`Limine config-hash marker is not unique in ${efiPath}`);
  }

  const digestOffset = markerOffset + marker.length;
  if (digestOffset + CONFIG_HASH_LENGTH > image.length) {
    fail(`Limine config-hash marker is truncated in ${efiPath}`);
  }
  const enrolled = image
    .subarray(digestOffset, digestOffset + CONFIG_HASH_LENGTH)
    .toString("ascii");
  if (!CONFIG_HASH_HEX.test(enrolled)) {
    fail("enrolled Limine config digest is not 128 hexadecimal characters");
  }
  if (CONFIG_HASH_RESET.test(enrolled)) {
    fail("Limine config digest is in the reset/disabled state");
  }
  if (enrolled.toLowerCase() !== expectedHash.toLowerCase()) {
    fail("enrolled Limine config digest does not match limine.conf");
  }
  return enrolled;
}

function main() {
  if (process.argv.length !== 10) {
    fail("usage: node package-secure-boot.js <x86_64|aarch64> <esp-root> " +
         "<limine-tool> <sbsign> <sbverify> <private-key> <certificate> " +
         "<output-efi>");
  }
  const [, , arch, imageRootArg, limineTool, sbsign, sbverify, key, cert,
    outputArg] = process.argv;
  if (arch !== "x86_64" && arch !== "aarch64") {
    fail("architecture must be x86_64 or aarch64");
  }
  const imageRoot = path.resolve(imageRootArg);
  const efiName = arch === "x86_64" ? "BOOTX64.EFI" : "BOOTAA64.EFI";
  const sourceEfi = path.join(imageRoot, "EFI", "BOOT", efiName);
  const config = path.join(imageRoot, "limine.conf");
  const output = path.resolve(outputArg);
  for (const input of [sourceEfi, config, limineTool, sbsign, sbverify, key, cert]) {
    if (!fs.existsSync(input)) fail(`required input does not exist: ${input}`);
  }
  verifyLimineConfig(imageRoot, config);
  if (output === sourceEfi) fail("output EFI must not overwrite the unsigned input");
  if (fs.existsSync(output)) fail(`refusing to overwrite existing output: ${output}`);

  const configHash = crypto.createHash("blake2b512")
    .update(fs.readFileSync(config)).digest("hex");
  const outputDir = path.dirname(output);
  fs.mkdirSync(outputDir, { recursive: true });
  const tempDir = fs.mkdtempSync(path.join(outputDir, ".limine-secure-"));
  if (path.dirname(path.resolve(tempDir)) !== outputDir ||
      !path.basename(tempDir).startsWith(".limine-secure-")) {
    fail("temporary signing directory escaped the output directory");
  }
  const enrolled = path.join(tempDir, efiName);
  const signed = path.join(tempDir, `${efiName}.signed`);
  try {
    fs.copyFileSync(sourceEfi, enrolled);
    run(limineTool, ["enroll-config", enrolled, configHash]);
    run(sbsign, ["--key", key, "--cert", cert, "--output", signed, enrolled]);
    run(sbverify, ["--cert", cert, signed]);
    verifyEnrolledConfigHash(signed, configHash);
    fs.renameSync(signed, output);
  } finally {
    fs.rmSync(tempDir, { recursive: true, force: true });
  }
  process.stdout.write(`created signed EFI: ${output}\n` +
    `enrolled Limine config BLAKE2b-512: ${configHash}\n` +
    "Enroll the signing certificate in UEFI db before enabling Secure Boot.\n");
}

try {
  main();
} catch (error) {
  process.stderr.write(`Secure Boot packaging failed: ${error.message}\n`);
  process.exitCode = 1;
}
