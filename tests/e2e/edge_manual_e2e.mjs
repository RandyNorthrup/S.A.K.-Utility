// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// Live check of the manual install in Microsoft Edge: Edge's force-install policy refuses a Chrome
// Web Store id on a PC no organization manages, so Edge users load the release's
// browser-extension folder by hand. This loads that folder (browser/shared-extension, the
// store's key, so the store id) into a dedicated Edge exactly as "Load unpacked" does, with S.A.K.'s
// host registered under Edge's key as S.A.K. registers it, and checks that S.A.K.'s bridge
// attaches through it, works on a page, and that S.A.K. reports the extension as seen, at the
// version it needs.
//
// Runs ONLY on a disposable test PC (run_live_e2e.ps1 checks the computer name).
//
// Usage: node tests/e2e/edge_manual_e2e.mjs --edge=<msedge.exe> --sak=<sak_utility.exe>

import assert from "node:assert/strict";
import { waitForExtensionAttached } from "./extension_attach.mjs";
import { startFixtureServer } from "./fixture_server.mjs";
import { McpClient } from "./mcp_client.mjs";
import { startIsolatedChrome } from "./sak_isolated_chrome.mjs";

const SEEN_FRESH_MS = 300000;

function argument(name) {
  const prefix = `--${name}=`;
  const found = process.argv.find((value) => value.startsWith(prefix));
  return found ? found.slice(prefix.length) : "";
}

async function main() {
  const edge = argument("edge");
  const sak = argument("sak");
  assert.ok(edge && sak, "--edge and --sak are required");
  const checks = [];
  const check = (condition, label) => {
    checks.push({ check: label, status: condition ? "passed" : "failed" });
    console.log(`${condition ? "PASS" : "FAIL"} ${label}`);
  };
  const fixture = await startFixtureServer();
  const client = new McpClient(sak, {
    ...process.env,
    SAK_WIN32_MCP_MODE: "1",
    SAK_WIN32_MCP_BROWSER_HOST: "1",
    WIN32_MCP_RESULT_ENVELOPE: "true",
    WIN32_MCP_REDACT_SENSITIVE_OUTPUT: "true",
  });
  let browser = null;
  let failure = null;
  try {
    await client.request("tools/list", {});
    // Edge is Chromium: the same DevTools pipe loads the folder, as Load unpacked does.
    browser = await startIsolatedChrome({ chrome: edge, executable: sak });
    check(true, "Edge loads the browser-extension folder unpacked under the store id");
    await client.request("initialize", {
      protocolVersion: "2024-11-05",
      capabilities: {},
      clientInfo: { name: "sak-edge-manual-e2e", version: "1" },
    });
    await waitForExtensionAttached((tool, args) => client.tool(tool, args));
    check(true, "S.A.K.'s bridge attaches through Edge's copy");

    const opened = await client.json("browser_new_tab", { url: `${fixture.origin}/?browser=edge` });
    const found = await client.tool("browser_find", {
      tab_id: opened.tab_id,
      text: "Fixture text input",
    });
    check(!found.isError && found.text.includes("Fixture text input"), "S.A.K. works on a page in Edge");

    const status = await client.json("browser_extension_status");
    const seen = status.extension_seen || {};
    check(
      seen.version === status.extension_version && Date.now() - Number(seen.at_ms) < SEEN_FRESH_MS,
      "S.A.K. reports the extension in Edge as seen, at the version it needs",
    );
  } catch (error) {
    failure = error;
  } finally {
    await client.tool("browser_release", {}).catch(() => {});
    await client.close();
    if (browser) {
      await browser.close();
    }
    await fixture.close();
  }
  const failed = checks.filter((entry) => entry.status !== "passed");
  const report = {
    ok: failure === null && failed.length === 0 && checks.length === 4,
    checks,
    error: failure ? String(failure.stack || failure) : null,
  };
  console.log(JSON.stringify(report, null, 2));
  process.exitCode = report.ok ? 0 : 1;
}

main();
