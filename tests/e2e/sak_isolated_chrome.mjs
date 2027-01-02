// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

// A dedicated Chrome for Testing for S.A.K.'s live browser suites, adapted from
// chrome-control-mcp's tests/e2e/isolated_chrome.mjs. It runs ONLY on a disposable test PC
// (testpc1 or testpc2; run_live_e2e.ps1 checks the computer name): it writes the current user's
// Chrome native-messaging registration for S.A.K.'s host, which a technician's own PC must never
// have rewritten by a test, and puts it back afterwards.
//
// Pairing: S.A.K.'s server and the relay Chrome starts are the same executable, and both find the
// bridge's rendezvous records in data\browser_bridge beside it, so a build tree's sak_utility.exe
// pairs with the browser whose registration names that same executable and with nothing else.
// The extension is the shared Chrome Control MCP one S.A.K. vendors (browser/shared-extension),
// loaded through the DevTools protocol (Extensions.loadUnpacked over --remote-debugging-pipe):
// Chrome for Testing 157 ignores --load-extension, with or without the
// DisableLoadExtensionCommandLineSwitch feature turned off (seen on testpc2). Its manifest's key
// is the Chrome Web Store's public key, so it loads under the store id, which the host manifest
// allows. Further hosts (Chrome Control MCP's own, for the two-app test) are registered beside
// S.A.K.'s the same way, and every registration is put back afterwards.
//
// The extension reaches S.A.K.'s host only while an administrator's policy for it holds
// sakHostEnabled (chrome.storage.managed), as S.A.K.'s Turn on writes it. The harness writes that
// value for every browser it may start -- Chrome's key, Chrome for Testing's own (it reads
// Software\Policies\Google\Chrome for Testing, not Chrome's: seen on testpc2) and Edge's -- and
// takes away exactly what it added afterwards, so it runs elevated, as the lab's jobs do.

import { execFileSync, spawn } from "node:child_process";
import { mkdtemp, readFile, rm, writeFile } from "node:fs/promises";
import os from "node:os";
import path from "node:path";
import { fileURLToPath } from "node:url";

export const EXTENSION_ID = "mbkacllnbffbadcajpkkpelifdkfgcbd";
export const HOST_NAME = "com.sak.browsercontrol";
// Chrome and Edge each look for a native host under their own key; S.A.K. registers both.
const hostKeys = (name) => [
  `HKCU\\Software\\Google\\Chrome\\NativeMessagingHosts\\${name}`,
  `HKCU\\Software\\Microsoft\\Edge\\NativeMessagingHosts\\${name}`,
];

// Where each browser reads the extension's policy (HKCU), and the value that turns S.A.K.'s host on.
const POLICY_ROOTS = [
  "HKCU\\Software\\Policies\\Google\\Chrome",
  "HKCU\\Software\\Policies\\Google\\Chrome for Testing",
  "HKCU\\Software\\Policies\\Microsoft\\Edge",
];
const POLICY_TAIL = ["3rdparty", "extensions", EXTENSION_ID, "policy"];
export const SAK_HOST_POLICY = "sakHostEnabled";

const here = path.dirname(fileURLToPath(import.meta.url));
export const repoRoot = path.resolve(here, "..", "..");
export const extensionDir = path.join(repoRoot, "browser", "shared-extension");

const sleep = (milliseconds) =>
  new Promise((resolve) => setTimeout(resolve, milliseconds));

// The registration's current value (the manifest path), or null when there is none.
function registeredManifest(key) {
  try {
    const out = execFileSync("reg.exe", ["query", key, "/ve"], {
      encoding: "utf8",
      stdio: ["ignore", "pipe", "ignore"],
    });
    const match = /REG_SZ\s+(.+)\s*$/m.exec(out);
    return match ? match[1].trim() : null;
  } catch (_error) {
    return null;
  }
}

function setRegistration(key, manifestPath) {
  execFileSync("reg.exe", ["add", key, "/ve", "/t", "REG_SZ", "/d", manifestPath, "/f"], {
    stdio: "ignore",
  });
}

function removeRegistration(key) {
  try {
    execFileSync("reg.exe", ["delete", key, "/f"], { stdio: "ignore" });
  } catch (_error) {
    // Not there: nothing to remove.
  }
}

function keyExists(key) {
  try {
    execFileSync("reg.exe", ["query", key], { stdio: "ignore" });
    return true;
  } catch (_error) {
    return false;
  }
}

function regQuiet(args) {
  try {
    execFileSync("reg.exe", args, { stdio: "ignore" });
  } catch (_error) {
    // Already as wanted (a value or key that is not there).
  }
}

// The keys from each browser's policy root down to the extension's policy key, outermost first.
function policyChains() {
  return POLICY_ROOTS.map((root) => {
    const chain = [root];
    for (const part of POLICY_TAIL) {
      chain.push(`${chain[chain.length - 1]}\\${part}`);
    }
    return chain;
  });
}

// The value under @p policyKey, or null when there is none.
function hostPolicyValue(policyKey) {
  try {
    const out = execFileSync("reg.exe", ["query", policyKey, "/v", SAK_HOST_POLICY], {
      encoding: "utf8",
      stdio: ["ignore", "pipe", "ignore"],
    });
    const match = /REG_DWORD\s+0x([0-9a-f]+)/i.exec(out);
    return match ? parseInt(match[1], 16) : null;
  } catch (_error) {
    return null;
  }
}

// Turn S.A.K.'s host on (or off) for the extension in every browser's policy, as an administrator
// does. Returns a function that puts back exactly what was there: the keys this created are
// removed, a value that was there before is left as it was.
export function setSakHostPolicy(on) {
  const restores = policyChains().map((chain) => {
    const created = chain.filter((key) => !keyExists(key));
    const policyKey = chain[chain.length - 1];
    const before = created.includes(policyKey) ? null : hostPolicyValue(policyKey);
    if (on) {
      execFileSync(
        "reg.exe",
        ["add", policyKey, "/v", SAK_HOST_POLICY, "/t", "REG_DWORD", "/d", "1", "/f"],
        { stdio: "ignore" },
      );
    } else {
      regQuiet(["delete", policyKey, "/v", SAK_HOST_POLICY, "/f"]);
    }
    return () => {
      if (before === null) {
        regQuiet(["delete", policyKey, "/v", SAK_HOST_POLICY, "/f"]);
      } else {
        regQuiet(["add", policyKey, "/v", SAK_HOST_POLICY, "/t", "REG_DWORD", "/d", String(before), "/f"]);
      }
      for (const key of [...created].reverse()) {
        regQuiet(["delete", key, "/f"]);
      }
    };
  });
  return () => restores.forEach((restore) => restore());
}

// Open @p url in a background tab through the browser's own DevTools endpoint. Returns
// {id, webSocketDebuggerUrl} as /json/new does.
export async function openTarget(port, url, { background = true, newWindow = false } = {}) {
  const base = `http://127.0.0.1:${port}`;
  const version = await (await fetch(`${base}/json/version`)).json();
  const socket = new WebSocket(version.webSocketDebuggerUrl);
  try {
    await new Promise((resolve, reject) => {
      socket.onopen = resolve;
      socket.onerror = () => reject(new Error("the browser's DevTools socket failed"));
    });
    const { targetId } = await browserCall(socket, 1, "Target.createTarget", {
      url,
      background,
      newWindow,
    });
    return {
      id: targetId,
      webSocketDebuggerUrl: `ws://127.0.0.1:${port}/devtools/page/${encodeURIComponent(targetId)}`,
    };
  } finally {
    socket.close();
  }
}

// One call over an open browser-level DevTools socket; resolves to its result.
function browserCall(socket, id, method, params) {
  return new Promise((resolve, reject) => {
    const timer = setTimeout(() => reject(new Error(`${method} timed out`)), 15000);
    socket.onmessage = (event) => {
      const message = JSON.parse(event.data);
      if (message.id === id) {
        clearTimeout(timer);
        if (message.error) {
          reject(new Error(message.error.message));
        } else {
          resolve(message.result);
        }
      }
    };
    socket.send(JSON.stringify({ id, method, params }));
  });
}

// What a technician's own hand does in the browser, through its DevTools endpoint: bring a tab
// to the front (a click on it in the tab strip), or close it.
export async function userActivates(port, targetId) {
  await browserLevel(port, "Target.activateTarget", { targetId });
}

export async function userCloses(port, targetId) {
  await browserLevel(port, "Target.closeTarget", { targetId });
}

async function browserLevel(port, method, params) {
  const version = await (await fetch(`http://127.0.0.1:${port}/json/version`)).json();
  const socket = new WebSocket(version.webSocketDebuggerUrl);
  try {
    await new Promise((resolve, reject) => {
      socket.onopen = resolve;
      socket.onerror = () => reject(new Error("the browser's DevTools socket failed"));
    });
    return await browserCall(socket, 1, method, params);
  } finally {
    socket.close();
  }
}

// The page targets the browser lists, in its order.
export async function pageTargets(port) {
  const list = await (await fetch(`http://127.0.0.1:${port}/json/list`)).json();
  return list.filter((entry) => entry.type === "page");
}

// One DevTools call over the browser's --remote-debugging-pipe (messages end in a NUL byte), the
// only transport Chrome serves the Extensions domain on. Resolves to the call's result.
function pipeCall(browser, method, params) {
  const toBrowser = browser.stdio[3];
  const fromBrowser = browser.stdio[4];
  return new Promise((resolve, reject) => {
    let buffered = "";
    const timer = setTimeout(() => {
      fromBrowser.off("data", onData);
      reject(new Error(`${method} timed out`));
    }, 30000);
    function onData(chunk) {
      buffered += chunk.toString("utf8");
      let end = buffered.indexOf("\0");
      while (end >= 0) {
        const message = JSON.parse(buffered.slice(0, end));
        buffered = buffered.slice(end + 1);
        end = buffered.indexOf("\0");
        if (message.id === 1) {
          clearTimeout(timer);
          fromBrowser.off("data", onData);
          if (message.error) {
            reject(new Error(message.error.message));
          } else {
            resolve(message.result);
          }
          return;
        }
      }
    }
    fromBrowser.on("data", onData);
    toBrowser.write(JSON.stringify({ id: 1, method, params }) + "\0");
  });
}

// Register native host @p name for @p executable through a manifest in @p root; returns a
// function that puts the registration back as it was.
async function registerHost(root, name, executable) {
  const manifestPath = path.join(root, `${name}.json`);
  await writeFile(
    manifestPath,
    JSON.stringify(
      {
        name,
        description: `${name} native messaging host (live e2e)`,
        path: executable,
        type: "stdio",
        allowed_origins: [`chrome-extension://${EXTENSION_ID}/`],
      },
      null,
      2,
    ),
  );
  const restores = hostKeys(name).map((key) => {
    const previous = registeredManifest(key);
    setRegistration(key, manifestPath);
    return () => (previous ? setRegistration(key, previous) : removeRegistration(key));
  });
  return () => restores.forEach((restore) => restore());
}

// Start the browser for @p executable (the sak_utility.exe under test), with @p hosts
// ([{name, executable}]) registered too, and S.A.K.'s host turned on by policy unless @p sakPolicy
// is false. Returns {port, profile, close}. The registrations and policy values it changes are put
// back by close().
export async function startIsolatedChrome({
  chrome,
  executable,
  headed = false,
  hosts = [],
  sakPolicy = true,
}) {
  const root = await mkdtemp(path.join(os.tmpdir(), "sak-e2e-"));
  const profile = path.join(root, "profile");
  const putBack = [setSakHostPolicy(sakPolicy), await registerHost(root, HOST_NAME, executable)];
  for (const host of hosts) {
    putBack.push(await registerHost(root, host.name, host.executable));
  }
  let stderr = "";
  let exited = false;
  const browser = spawn(
    chrome,
    [
      `--user-data-dir=${profile}`,
      "--remote-debugging-pipe",
      "--enable-unsafe-extension-debugging",
      "--no-first-run",
      "--no-default-browser-check",
      "--disable-search-engine-choice-screen",
      "--window-size=1280,900",
      ...(headed ? [] : ["--headless=new"]),
      "--remote-debugging-port=0",
      "about:blank",
    ],
    // fd 3 carries DevTools messages to the browser, fd 4 its answers (--remote-debugging-pipe).
    { stdio: ["ignore", "ignore", "pipe", "pipe", "pipe"] },
  );
  browser.stderr.setEncoding("utf8");
  browser.stderr.on("data", (chunk) => {
    stderr += chunk;
  });
  browser.on("error", (error) => {
    exited = true;
    stderr += `\n${error}`;
  });
  browser.once("exit", () => {
    exited = true;
  });
  const close = async () => {
    if (!exited) {
      // The whole tree: Chrome's renderers and utility processes outlive a killed browser
      // process, and their open connections keep the fixture server from closing.
      try {
        execFileSync("taskkill.exe", ["/PID", String(browser.pid), "/T", "/F"], {
          stdio: "ignore",
        });
      } catch (_error) {
        browser.kill();
      }
      await Promise.race([new Promise((resolve) => browser.once("exit", resolve)), sleep(10000)]);
    }
    for (const restore of putBack) {
      restore();
    }
    await rm(root, { recursive: true, force: true, maxRetries: 20, retryDelay: 100 });
  };
  let port = 0;
  for (let attempt = 0; attempt < 120 && !exited && !port; attempt += 1) {
    const text = await readFile(path.join(profile, "DevToolsActivePort"), "utf8").catch(() => "");
    port = Number(text.split(/\r?\n/)[0]) || 0;
    if (!port) {
      await sleep(250);
    }
  }
  if (!port) {
    await close();
    throw new Error(`The isolated browser did not start: ${stderr}`);
  }
  try {
    const loaded = await pipeCall(browser, "Extensions.loadUnpacked", { path: extensionDir });
    if (loaded.id !== EXTENSION_ID) {
      throw new Error(`the extension loaded as ${loaded.id}, not ${EXTENSION_ID}`);
    }
  } catch (error) {
    await close();
    throw new Error(`The extension did not load: ${error.message}`);
  }
  // Developer mode is left off: it matters only for the extension reloading itself, which this
  // harness does not exercise (the node suites do), and it was one more page to drive in a
  // headless browser for nothing.
  return { port, profile, close, stderr: () => stderr };
}
