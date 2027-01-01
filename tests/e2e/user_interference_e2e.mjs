// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

// Live: the assistant keeps driving ITS tab while the technician works in the same browser.
// Adapted from chrome-control-mcp's tests/e2e/user_interference_e2e.mjs for S.A.K.: the server is
// sak_utility.exe in its MCP mode with the browser host on, the browser is a dedicated Chrome for
// Testing (sak_isolated_chrome.mjs), and the technician's hands are its DevTools endpoint.
//
// What it proves, each as its own check:
//   - every call bound to the assistant's tab_id acts on that tab while the technician opens a new
//     foreground tab, clicks another tab in the middle of the task, and opens a window;
//   - a call that names no tab acts on the assistant's own current tab, never the one in front;
//   - the assistant never changes which tab is in front;
//   - a tab the technician closed is refused by name, and so is a tab another assistant session
//     holds;
//   - the toolbar switch stops every session at once, and the bridge comes back when it is
//     switched on again.
//
// ONLY on a disposable test PC (run_live_e2e.ps1 checks the computer name).
// Usage: node tests/e2e/user_interference_e2e.mjs --chrome=<chrome.exe> --sak=<sak_utility.exe>

import assert from "node:assert/strict";
import { existsSync } from "node:fs";

import { evaluateIn, extensionWorker } from "./devtools.mjs";
import { waitForExtensionAttached } from "./extension_attach.mjs";
import { startFixtureServer } from "./fixture_server.mjs";
import { McpClient, refFor } from "./mcp_client.mjs";
import { decodePng } from "./png.mjs";
import {
  openTarget,
  pageTargets,
  startIsolatedChrome,
  userActivates,
  userCloses,
} from "./sak_isolated_chrome.mjs";

const sleep = (milliseconds) => new Promise((resolve) => setTimeout(resolve, milliseconds));

function argument(name) {
  const prefix = `--${name}=`;
  const found = process.argv.find((value) => value.startsWith(prefix));
  return found ? found.slice(prefix.length) : "";
}

// The MCP server exactly as the assistant's gateway starts the browser host: MCP mode, the
// browser bridge on, results enveloped and redacted.
function startServer(executable) {
  return new McpClient(executable, {
    ...process.env,
    SAK_WIN32_MCP_MODE: "1",
    SAK_WIN32_MCP_BROWSER_HOST: "1",
    WIN32_MCP_RESULT_ENVELOPE: "true",
    WIN32_MCP_REDACT_SENSITIVE_OUTPUT: "true",
  });
}

async function initialize(client, name) {
  await client.request("initialize", {
    protocolVersion: "2024-11-05",
    capabilities: {},
    clientInfo: { name, version: "1" },
  });
  await waitForExtensionAttached((tool, args) => client.tool(tool, args));
}

function activeTab(listing) {
  return listing.tabs.find((tab) => tab.active);
}

async function main() {
  const chrome = argument("chrome") || process.env.CHROME_PATH || "";
  const executable = argument("sak");
  assert.ok(existsSync(chrome), `Chrome for Testing not found: ${chrome}`);
  assert.ok(existsSync(executable), `sak_utility.exe not found: ${executable}`);

  const checks = [];
  const check = (condition, label) => {
    checks.push({ check: label, status: condition ? "passed" : "failed" });
    process.stderr.write(`${condition ? "PASS" : "FAIL"} ${label}\n`);
  };
  const fixture = await startFixtureServer();
  const client = startServer(executable);
  let other = null;
  let browser = null;
  let failure = null;
  try {
    // The server first: the extension finds a server by its record, which it publishes at start.
    await client.request("tools/list", {});
    browser = await startIsolatedChrome({ chrome, executable });
    await initialize(client, "sak-interference-e2e");

    // The relay Chrome started told the app the extension answered, and which version: what the
    // panel's "Connected" rests on.
    const status = await client.json("browser_extension_status");
    const seen = status.extension_seen || {};
    check(
      seen.version === status.extension_version && Date.now() - Number(seen.at_ms) < 300000,
      "the relay reports the extension and its version to the app",
    );

    const opened = await client.json("browser_new_tab", { url: `${fixture.origin}/` });
    const mine = opened.tab_id;
    check(Number.isInteger(mine), "browser_new_tab returns the tab's id");
    let found = await client.tool("browser_find", { tab_id: mine, text: "Fixture text input" });
    check(!found.isError && found.text.includes("Fixture text input"), "find reads the session's tab");

    // The technician opens a page of their own in front.
    const user = await openTarget(browser.port, `${fixture.origin}/page2?user=tab`, {
      background: false,
    });
    await sleep(1500);
    const snapshot = (await client.tool("browser_snapshot", { tab_id: mine })).text;
    check(
      !snapshot.includes("user=tab") && snapshot.includes('"Fixture text input"'),
      "a snapshot bound to the session's tab reads it after the technician opened a tab",
    );
    const unnamed = (await client.tool("browser_snapshot")).text;
    check(
      unnamed.includes('"Fixture text input"'),
      "a call naming no tab acts on the session's current tab, not the one in front",
    );
    const front = activeTab(await client.json("browser_tabs"));
    check(String(front?.url).includes("user=tab"), "the technician's tab is the one in front");

    // Mid-task: the ref comes from the session's tab, then the technician clicks another tab,
    // then the action runs. It must land where the ref came from.
    const input = refFor(snapshot, "Fixture text input");
    const second = await openTarget(browser.port, `${fixture.origin}/page2?user=second`);
    await userActivates(browser.port, second.id);
    await sleep(500);
    await client.json("browser_type", { tab_id: mine, ref: input, text: "session-typed" });
    const typed = await client.json("browser_get_value", { tab_id: mine, ref: input });
    check(typed.value === "session-typed", "typing lands in the session's tab after the technician switched tabs");
    const shot = await client.tool("browser_screenshot", { tab_id: mine });
    const image = shot.result?.content?.find((block) => block.type === "image");
    const decoded = image ? decodePng(Buffer.from(image.data, "base64")) : null;
    check(
      !shot.isError && decoded !== null && decoded.width > 100 && decoded.height > 100,
      "a screenshot of the session's tab while another is in front",
    );
    await client.json("browser_click", {
      tab_id: mine,
      ref: refFor((await client.tool("browser_snapshot", { tab_id: mine })).text, "Fixture click button"),
    });
    const stillFront = (await pageTargets(browser.port))[0];
    check(
      stillFront?.id === second.id || String(stillFront?.url).includes("user=second"),
      "the technician's tab is still in front after the session typed and clicked",
    );

    // A tab the session opened and the technician closed is refused by name.
    const extra = await client.json("browser_new_tab", { url: `${fixture.origin}/page2?session=extra` });
    // The session's current tab is now the one it just opened; a call naming its first tab
    // still acts on that tab, never on the current one.
    const named = (await client.tool("browser_snapshot", { tab_id: mine })).text;
    check(
      named.includes('"Fixture text input"') && !named.includes("session=extra"),
      "a call naming the first tab acts on it after the session opened another",
    );
    const extraTarget = (await pageTargets(browser.port)).find((page) =>
      String(page.url).includes("session=extra"),
    );
    if (extraTarget) {
      await userCloses(browser.port, extraTarget.id);
    }
    await sleep(1000);
    const gone = await client.tool("browser_snapshot", { tab_id: extra.tab_id });
    check(
      gone.isError && /has closed|not one of this session's tabs/.test(gone.text),
      "a tab the technician closed is refused, by name",
    );

    // Another assistant session (a second browser-host server) holds its own tab; this session
    // is refused that tab.
    other = startServer(executable);
    await initialize(other, "sak-interference-e2e-other");
    const theirs = await other.json("browser_new_tab", { url: `${fixture.origin}/page2?session=other` });
    const foreign = await client.tool("browser_snapshot", { tab_id: theirs.tab_id });
    check(
      foreign.isError && foreign.text.includes("another S.A.K. assistant session"),
      "a tab another session holds is refused, naming that it is held",
    );

    // The toolbar switch: every session stops at once, and comes back when switched on.
    const worker = await extensionWorker({ port: browser.port });
    assert.ok(worker, "the extension's service worker is not running");
    await evaluateIn(worker.webSocketDebuggerUrl, "onActionClicked()");
    await sleep(1500);
    const paused = await client.tool("browser_tabs");
    const pausedOther = await other.tool("browser_tabs", {});
    check(paused.isError && pausedOther.isError, "the toolbar switch stops every session");
    const resumedWorker = await extensionWorker({ port: browser.port });
    await evaluateIn(resumedWorker.webSocketDebuggerUrl, "onActionClicked()");
    await waitForExtensionAttached((tool, args) => client.tool(tool, args));
    check(true, "the bridge comes back when the switch is turned on again");
  } catch (error) {
    failure = error;
  } finally {
    for (const session of [client, other]) {
      if (session) {
        await session.tool("browser_release", {}).catch(() => {});
        await session.close();
      }
    }
    if (browser) {
      await browser.close();
    }
    await fixture.close();
  }

  const failed = checks.filter((entry) => entry.status !== "passed");
  const report = {
    ok: failure === null && failed.length === 0 && checks.length === 14,
    checks,
    error: failure ? String(failure.stack || failure) : null,
  };
  process.stdout.write(`${JSON.stringify(report, null, 2)}\n`);
  process.exitCode = report.ok ? 0 : 1;
  setTimeout(() => process.exit(), 500).unref();
}

await main();
