const fs = require("fs");
const https = require("https");
const path = require("path");
const { createHash } = require("crypto");
const { execFileSync } = require("child_process");

const REPO = "AroseEditor/hammer";
const VERSION = "v" + require("./package.json").version;

const TARGETS = {
  "linux-x64": "hammer-linux-x86_64",
  "darwin-x64": "hammer-macos-x86_64",
  "darwin-arm64": "hammer-macos-arm64",
  "win32-x64": "hammer-windows-x86_64.exe",
};

function targetName() {
  const key = `${process.platform}-${process.arch}`;
  return TARGETS[key] || null;
}

function binaryPath() {
  const name = process.platform === "win32" ? "hammer.exe" : "hammer";
  return path.join(__dirname, "bin", name);
}

function get(url, redirectsLeft = 5) {
  return new Promise((resolve, reject) => {
    https
      .get(url, { headers: { "User-Agent": "hammer-load-installer" } }, (response) => {
        const status = response.statusCode;
        if (status >= 300 && status < 400 && response.headers.location) {
          if (redirectsLeft === 0) return reject(new Error("too many redirects"));
          response.resume();
          return resolve(get(response.headers.location, redirectsLeft - 1));
        }
        if (status !== 200) {
          response.resume();
          return reject(new Error(`${url} returned ${status}`));
        }
        const chunks = [];
        response.on("data", (chunk) => chunks.push(chunk));
        response.on("end", () => resolve(Buffer.concat(chunks)));
        response.on("error", reject);
      })
      .on("error", reject);
  });
}

async function download(asset, destination) {
  const base = `https://github.com/${REPO}/releases/download/${VERSION}`;
  const binary = await get(`${base}/${asset}`);

  let expected = null;
  try {
    expected = (await get(`${base}/${asset}.sha256`)).toString().trim().split(/\s+/)[0];
  } catch {
    expected = null;
  }

  if (expected) {
    const actual = createHash("sha256").update(binary).digest("hex");
    if (actual !== expected) {
      throw new Error(`checksum mismatch for ${asset}: expected ${expected}, got ${actual}`);
    }
  }

  fs.mkdirSync(path.dirname(destination), { recursive: true });
  fs.writeFileSync(destination, binary, { mode: 0o755 });
}

function buildFromSource(destination) {
  const source = path.join(__dirname, "..");
  if (!fs.existsSync(path.join(source, "CMakeLists.txt"))) return false;

  const build = path.join(source, "build", "npm");
  execFileSync("cmake", ["-S", source, "-B", build, "-DCMAKE_BUILD_TYPE=Release"], {
    stdio: "inherit",
  });
  execFileSync("cmake", ["--build", build, "--config", "Release"], { stdio: "inherit" });

  const name = process.platform === "win32" ? "hammer.exe" : "hammer";
  for (const candidate of [path.join(build, name), path.join(build, "Release", name)]) {
    if (fs.existsSync(candidate)) {
      fs.mkdirSync(path.dirname(destination), { recursive: true });
      fs.copyFileSync(candidate, destination);
      fs.chmodSync(destination, 0o755);
      return true;
    }
  }
  return false;
}

async function main() {
  const destination = binaryPath();
  if (fs.existsSync(destination)) return;

  const asset = targetName();
  if (!asset) {
    console.error(
      `hammer: no prebuilt binary for ${process.platform}-${process.arch}; building from source`
    );
  } else {
    try {
      await download(asset, destination);
      return;
    } catch (error) {
      console.error(`hammer: download failed (${error.message}); building from source`);
    }
  }

  try {
    if (buildFromSource(destination)) return;
  } catch (error) {
    console.error(`hammer: build failed (${error.message})`);
  }

  console.error(
    "hammer: could not obtain a binary. Install cmake and a C++20 compiler, " +
      "or grab a release from https://github.com/" + REPO + "/releases"
  );
  process.exitCode = 1;
}

main();
