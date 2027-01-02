// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// Live check of the administrator's switch: the shared extension reaches S.A.K.'s native host only
// while Chrome's policy for it holds sakHostEnabled, which S.A.K.'s Turn on writes under
// Software\Policies (writable by administrators only). With S.A.K.'s host registered and its
// server running but no policy, Chrome never starts S.A.K.'s host at all -- not at startup, not on
// the extension's own retries, not on a toolbar click -- and the assistant's browser tools find no
// extension. Once the policy is written and Chrome has reread it (chrome://policy's Reload), with
// the browser still running, the extension connects and S.A.K. works on a page; once it is removed
// and reread, the session ends.
//
// Runs ONLY on a disposable test PC (run_live_e2e.ps1 checks the computer name): it writes the
// current user's native-messaging registration and the extension's browser policy, and puts both
// back afterwards.
//
// Usage: node tests/e2e/policy_gate_e2e.mjs --chrome=<chrome.exe> --sak=<sak_utility.exe>

import assert from "node:assert/strict";
import { execFileSync } from "node:child_process";
import { evaluateIn, extensionWorker } from "./devtools.mjs";
import { waitForExtensionAttached } from "./extension_attach.mjs";
import { startFixtureServer } from "./fixture_server.mjs";
import { McpClient } from "./mcp_client.mjs";
import {
  EXTENSION_ID,
  SAK_HOST_POLICY,
  openTarget,
  setSakHostPolicy,
  startIsolatedChrome,
} from "./sak_isolated_chrome.mjs";

// Long enough for the extension's start-up attempt, a reconnect alarm (30 s) and the retries a
// toolbar click forces, had any of them been allowed.
const WITHOUT_POLICY_WATCH_MS = 45000;
// Chrome rereads the registry's policy at start and on its own schedule, which a test cannot wait
// for (testpc2, 2026-11-17: a value written a minute after start was not read in two minutes), so
// the test asks Chrome to reload it, as chrome://policy's "Reload policies" does, and allows this
// long for the extension to act on the change.
const POLICY_CHANGE_DEADLINE_MS = 150000;
const NOT_ATTACHED = "extension is not attached";
const sleep = (ms) => new Promise((resolve) => setTimeout(resolve, ms));

function argument(name) {
  const prefix = `--${name}=`;
  const found = process.argv.find((value) => value.startsWith(prefix));
  return found ? found.slice(prefix.length) : "";
}

// The native hosts Chrome has started for this extension: S.A.K.'s executable with the
// extension's origin as its argument, which is how Chrome launches a host.
function hostLaunches(executable) {
  const name = executable.split(/[\\/]/).pop();
  const script =
    `@(Get-CimInstance Win32_Process -Filter "Name='${name}'" | ` +
    `Where-Object { [string]$_.CommandLine -like '*chrome-extension://${EXTENSION_ID}/*' }).Count`;
  const out = execFileSync("powershell.exe", ["-NoProfile", "-Command", script], {
    encoding: "utf8",
  });
  return Number(out.trim());
}

// Have Chrome reread its policy now, as chrome://policy's "Reload policies" button does.
async function reloadPolicies(port) {
  const page = await openTarget(port, "chrome://policy");
  await sleep(3000);
  await evaluateIn(page.webSocketDebuggerUrl, "chrome.send('reloadPolicies'); 0");
}

async function main() {
  const chrome = argument("chrome");
  const sak = argument("sak");
  assert.ok(chrome && sak, "--chrome and --sak are required");
  const checks = [];
  // One line for each check, whatever the browser answered into its label.
  const check = (condition, text) => {
    const label = text.replace(/\r|\n/g, "");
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
  let policyBack = null;
  let failure = null;
  try {
    await client.request("tools/list", {});
    await client.request("initialize", {
      protocolVersion: "2024-11-05",
      capabilities: {},
      clientInfo: { name: "sak-policy-gate-e2e", version: "1" },
    });
    // S.A.K.'s host registered and its server running; the policy off.
    browser = await startIsolatedChrome({ chrome, executable: sak, sakPolicy: false });
    const started = Date.now();
    let worker = null;
    while (!worker && Date.now() - started < 30000) {
      worker = await extensionWorker({ port: browser.port });
      await sleep(500);
    }
    assert.ok(worker, "the extension's service worker did not start");
    const managed = await evaluateIn(
      worker.webSocketDebuggerUrl,
      "chrome.storage.managed.get(null).then((v) => JSON.stringify(v))",
    );
    check(!managed.includes(SAK_HOST_POLICY), "without the policy the extension reads none");
    // Every way the extension asks for a host, forced: its retry, the alarm's, the user's click.
    await evaluateIn(
      worker.webSocketDebuggerUrl,
      "reconnectHub(SAK_HUB); reconnectEveryHost(); connect(SAK_HUB, { force: true }); 0",
    );
    await sleep(WITHOUT_POLICY_WATCH_MS);
    const launched = hostLaunches(sak);
    const sessions = await evaluateIn(
      (await extensionWorker({ port: browser.port })).webSocketDebuggerUrl,
      "[...sessions].filter((s) => s.hub === SAK_HUB).length",
    );
    const tabs = await client.tool("browser_tabs", {});
    check(
      launched === 0 && sessions === 0 && tabs.isError && tabs.text.includes(NOT_ATTACHED),
      "without the policy Chrome never starts S.A.K.'s host, though it is registered " +
        `(${launched} host processes, ${sessions} sessions)`,
    );

    // The administrator turns it on, the browser still running.
    policyBack = setSakHostPolicy(true);
    await reloadPolicies(browser.port);
    const took = await waitForExtensionAttached(
      (tool, args) => client.tool(tool, args),
      POLICY_CHANGE_DEADLINE_MS,
    );
    check(true, `with the policy written, S.A.K.'s bridge attaches (${Math.round(took / 1000)} s)`);
    const opened = await client.json("browser_new_tab", { url: `${fixture.origin}/?gate=on` });
    const found = await client.tool("browser_find", {
      tab_id: opened.tab_id,
      text: "Fixture text input",
    });
    check(!found.isError && found.text.includes("Fixture text input"), "S.A.K. works on a page");

    // And off again: the session ends, and the assistant's tools find no extension.
    policyBack();
    policyBack = null;
    await reloadPolicies(browser.port);
    const off = Date.now();
    let detached = false;
    while (!detached && Date.now() - off < POLICY_CHANGE_DEADLINE_MS) {
      const reply = await client.tool("browser_tabs", {});
      detached = reply.isError && reply.text.includes(NOT_ATTACHED);
      if (!detached) {
        await sleep(2000);
      }
    }
    check(
      detached,
      `with the policy removed, S.A.K.'s session ends (${Math.round((Date.now() - off) / 1000)} s)`,
    );
  } catch (error) {
    failure = error;
  } finally {
    await client.tool("browser_release", {}).catch(() => {});
    await client.close();
    if (policyBack) {
      policyBack();
    }
    if (browser) {
      await browser.close();
    }
    await fixture.close();
  }
  const failed = checks.filter((entry) => entry.status !== "passed");
  const report = {
    ok: failure === null && failed.length === 0 && checks.length === 5,
    checks,
    error: failure ? String(failure.stack || failure) : null,
  };
  console.log(JSON.stringify(report, null, 2));
  process.exitCode = report.ok ? 0 : 1;
}

main();
