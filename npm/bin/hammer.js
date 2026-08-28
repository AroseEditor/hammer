#!/usr/bin/env node
const fs = require("fs");
const path = require("path");
const { spawnSync } = require("child_process");

const name = process.platform === "win32" ? "hammer.exe" : "hammer";
const binary = path.join(__dirname, name);

if (!fs.existsSync(binary)) {
  console.error(
    "hammer: the native binary is missing. Run `npm rebuild hammer-load`, " +
      "or download one from https://github.com/AroseEditor/hammer/releases"
  );
  process.exit(1);
}

const result = spawnSync(binary, process.argv.slice(2), { stdio: "inherit" });
if (result.error) {
  console.error(`hammer: ${result.error.message}`);
  process.exit(1);
}
process.exit(result.status === null ? 1 : result.status);
