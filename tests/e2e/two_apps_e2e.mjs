// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// Live check that one Chrome Control MCP extension serves S.A.K. Utility and Chrome Control MCP
// at once without either seeing the other: each app opens its own tab through its own native
// host; neither app's tab list shows the other's tab; acting on the other's tab is refused; each
// app's clipboard is its own; the toolbar switch stops both, and both come back.
//
// Runs ONLY on a disposable test PC (run_live_e2e.ps1 checks the computer name): it writes the
// current user's native-messaging registrations for both hosts and puts them back afterwards.
// The extension is S.A.K.'s vendored shared build (browser/shared-extension, the store's key);
// Chrome Control MCP's server is a released chrome_control_mcp.exe (it accepts the store id).
//
// Usage:
//   node tests/e2e/two_apps_e2e.mjs --chrome=<chrome.exe> --sak=<sak_utility.exe>
//        --chrome-control=<chrome_control_mcp.exe>

import assert from "node:assert/strict";
import { evaluateIn, extensionWorker } from "./devtools.mjs";
import { waitForExtensionAttached } from "./extension_attach.mjs";
import { startFixtureServer } from "./fixture_server.mjs";
import { McpClient } from "./mcp_client.mjs";
import { startIsolatedChrome } from "./sak_isolated_chrome.mjs";

const CHROME_CONTROL_HOST = "com.chromecontrolmcp.browser";
const sleep = (ms) => new Promise((resolve) => setTimeout(resolve, ms));

function argument(name) {
  const prefix = `--${name}=`;
  const found = process.argv.find((value) => value.startsWith(prefix));
  return found ? found.slice(prefix.length) : "";
}

// S.A.K.'s MCP server exactly as the assistant's gateway starts the browser host.
function startSak(executable) {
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

function tabIds(listing) {
  return (listing.tabs || []).map((tab) => tab.id ?? tab.tab_id);
}

async function main() {
  const chrome = argument("chrome");
  const sak = argument("sak");
  const chromeControl = argument("chrome-control");
  assert.ok(chrome && sak && chromeControl, "--chrome, --sak and --chrome-control are required");
  const checks = [];
  const check = (condition, label) => {
    checks.push({ check: label, status: condition ? "passed" : "failed" });
    console.log(`${condition ? "PASS" : "FAIL"} ${label}`);
  };
  const fixture = await startFixtureServer();
  const sakClient = startSak(sak);
  const ccClient = new McpClient(chromeControl);
  let browser = null;
  let failure = null;
  try {
    // The servers first: the extension finds a server by its record, which it publishes at start.
    await sakClient.request("tools/list", {});
    await ccClient.request("tools/list", {});
    browser = await startIsolatedChrome({
      chrome,
      executable: sak,
      hosts: [{ name: CHROME_CONTROL_HOST, executable: chromeControl }],
    });
    await initialize(sakClient, "sak-two-apps-e2e");
    await initialize(ccClient, "cc-two-apps-e2e");
    check(true, "both apps' bridges attach through one extension");

    const sakTab = (await sakClient.json("browser_new_tab", { url: `${fixture.origin}/?app=sak` }))
      .tab_id;
    const ccTab = (await ccClient.json("browser_new_tab", { url: `${fixture.origin}/?app=cc` }))
      .tab_id;
    check(Number.isInteger(sakTab) && Number.isInteger(ccTab), "each app opens a tab of its own");

    const sakSees = tabIds(await sakClient.json("browser_tabs"));
    const ccSees = tabIds(await ccClient.json("browser_tabs"));
    check(sakSees.includes(sakTab) && !sakSees.includes(ccTab),
      "S.A.K.'s tab list leaves out Chrome Control MCP's tab");
    check(ccSees.includes(ccTab) && !ccSees.includes(sakTab),
      "Chrome Control MCP's tab list leaves out S.A.K.'s tab");

    const sakOnCc = await sakClient.tool("browser_snapshot", { tab_id: ccTab });
    const ccOnSak = await ccClient.tool("browser_snapshot", { tab_id: sakTab });
    check(sakOnCc.isError && !sakOnCc.text.includes("app=cc"),
      "S.A.K. is refused Chrome Control MCP's tab");
    check(ccOnSak.isError && !ccOnSak.text.includes("app=sak"),
      "Chrome Control MCP is refused S.A.K.'s tab");

    await sakClient.tool("browser_clipboard", { action: "write", text: "sak-clipboard-only" });
    const ccRead = await ccClient.tool("browser_clipboard", { action: "read" });
    check(!ccRead.text.includes("sak-clipboard-only"), "each app's clipboard is its own");

    const worker = await extensionWorker({ port: browser.port });
    assert.ok(worker, "the extension's service worker is not running");
    await evaluateIn(worker.webSocketDebuggerUrl, "onActionClicked()");
    await sleep(1500);
    const sakPaused = await sakClient.tool("browser_tabs");
    const ccPaused = await ccClient.tool("browser_tabs");
    check(sakPaused.isError && ccPaused.isError, "the toolbar switch stops both apps");
    const resumed = await extensionWorker({ port: browser.port });
    await evaluateIn(resumed.webSocketDebuggerUrl, "onActionClicked()");
    await waitForExtensionAttached((tool, args) => sakClient.tool(tool, args));
    await waitForExtensionAttached((tool, args) => ccClient.tool(tool, args));
    check(true, "both apps come back when the switch is turned on again");
  } catch (error) {
    failure = error;
  } finally {
    for (const session of [sakClient, ccClient]) {
      await session.tool("browser_release", {}).catch(() => {});
      await session.close();
    }
    if (browser) {
      await browser.close();
    }
    await fixture.close();
  }
  const failed = checks.filter((entry) => entry.status !== "passed");
  const report = {
    ok: failure === null && failed.length === 0 && checks.length === 9,
    checks,
    error: failure ? String(failure.stack || failure) : null,
  };
  console.log(JSON.stringify(report, null, 2));
  process.exitCode = report.ok ? 0 : 1;
}

main();
