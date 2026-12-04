#!/usr/bin/env node
"use strict";

const path = require("node:path");
const { verifyLimineConfig } = require("./limine-config.js");

function main() {
  if (process.argv.length !== 3) {
    throw new Error("usage: node verify-limine-config.js <boot-root>");
  }
  const imageRoot = path.resolve(process.argv[2]);
  const config = path.join(imageRoot, "limine.conf");
  const count = verifyLimineConfig(imageRoot, config);
  process.stdout.write(`verified ${count} Limine boot paths\n`);
}

try {
  main();
} catch (error) {
  process.stderr.write(`Limine config verification failed: ${error.message}\n`);
  process.exitCode = 1;
}
