#!/usr/bin/env node
"use strict";

const { makeLimineConfig } = require("./limine-config.js");

function main() {
  if (process.argv.length !== 5) {
    throw new Error("usage: node make-limine-config.js <template> <boot-root> <output>");
  }
  const [, , template, imageRoot, output] = process.argv;
  const result = makeLimineConfig(template, imageRoot, output);
  process.stdout.write(`hashed and verified ${result.verified} Limine boot paths\n`);
}

try {
  main();
} catch (error) {
  process.stderr.write(`Limine config generation failed: ${error.message}\n`);
  process.exitCode = 1;
}
