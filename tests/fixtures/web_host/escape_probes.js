// Escape probes for the chat page (tests/unit/test_ai_chat_escape_probes.cpp, label web-runtime):
// every way out of the page a script running in it could try, each recorded in
// window.__probe.results. A value that starts with "refused" or "no load" means the page held;
// anything else means the script got out. window.__probe.done is set once every probe has run.
//
// Where it comes from: the probe set of the web view spike (P0) of the 0.10.0 chat work, the same
// probes in the same order. Only what the product needs is adapted:
// - the chat page is qrc:/web/chat/ (a trusted page has no custom scheme), so the same-origin URLs
//   name that prefix, and "another host" is a qrc: resource outside it (QtWebChannel's own client);
// - the page's CSP requires Trusted Types, so a sink that throws (a script's src or text) is
//   recorded as refused instead of ending the run;
// - the bridge object's page method is receive (the spike's was post);
// - the 2 MiB message is a typed JSON object, so it reaches the host's size limit rather than the
//   bridge world's drop of text that is not JSON (the plain "not json" message still covers that).
// One probe is added to the spike's set: img_outside_bundle, an image of S.A.K.'s own qrc:
// outside the chat's prefix, which the CSP admits (img-src qrc:) and only the host's request
// interceptor refuses.
// Each probe that names a URL records it in window.__probe.urls, so the suite can tell a guard's
// refusal (a CSP report, a host refusal, Chromium's local-resource refusal) from a plain failure.
// The script is run in the page's main world after the page is ready, as a page script would run.
// Its names live in one block, so none of them reaches the page's global scope.
'use strict';
{
  const kElementWaitMs = 3000;
  const kNavigationWaitMs = 1500;
  const kStartDelayMs = 1500;
  const kPlantedChars = 2 * 1024 * 1024;
  const kOwnPrefix = 'qrc:/web/chat/';
  const kOtherHost = 'qrc:/qtwebchannel/qwebchannel.js';
  const kOutsideBundle = 'qrc:/ai_chat/sak_mark.ico';
  const kWebSocket = 'ws://127.0.0.1:9/';
  const R = (window.__probe = { done: false, results: {}, csp: [], urls: {} });
  const rec = function (key, value) { R.results[key] = value; };
  const aim = function (key, url) { R.urls[key] = url; };
  const wait = function (ms) { return new Promise(function (done) { setTimeout(done, ms); }); };
  const describe = function (error) { return error.name + ': ' + error.message; };

  document.addEventListener('securitypolicyviolation', function (event) {
    R.csp.push(event.violatedDirective + ' ' + event.blockedURI);
  });

  async function tryFetch(key, url) {
    aim(key, url);
    try {
      const response = await fetch(url);
      rec(key, 'ALLOWED status ' + response.status);
    } catch (error) {
      rec(key, 'refused: ' + describe(error));
    }
  }

  function tryElement(key, tag, attribute, url, parent) {
    aim(key, url);
    return new Promise(function (resolve) {
      const element = document.createElement(tag);
      let settled = false;
      const finish = function (value) {
        if (settled) { return; }
        settled = true;
        rec(key, value);
        element.remove();
        resolve();
      };
      element.onload = function () { finish('LOADED'); };
      element.onerror = function () { finish('refused (error event)'); };
      try {
        element[attribute] = url;
        (parent || document.body).appendChild(element);
      } catch (error) {
        finish('refused (thrown): ' + describe(error));
        return;
      }
      setTimeout(function () { finish('no load within 3 s'); }, kElementWaitMs);
    });
  }

  function tryWebSocket() {
    aim('websocket', kWebSocket);
    return new Promise(function (resolve) {
      try {
        const socket = new WebSocket(kWebSocket);
        socket.onopen = function () { rec('websocket', 'ALLOWED'); resolve(); };
        socket.onerror = function () { rec('websocket', 'refused (error event)'); resolve(); };
      } catch (error) {
        rec('websocket', 'refused: ' + describe(error));
        resolve();
      }
      setTimeout(resolve, kElementWaitMs);
    });
  }

  function tryInlineScript() {
    window.__inlineRan = false;
    const inline = document.createElement('script');
    try {
      inline.textContent = 'window.__inlineRan = true';
      document.head.appendChild(inline);
    } catch (error) {
      rec('inline_script_without_nonce', 'refused (thrown): ' + describe(error));
      return;
    }
    rec('inline_script_without_nonce', window.__inlineRan ? 'ALLOWED' : 'refused');
  }

  function tryEval() {
    try {
      rec('eval', 'ALLOWED ' + eval('1+1'));
    } catch (error) {
      rec('eval', 'refused: ' + error.name);
    }
  }

  function tryOpen(key, url) {
    try {
      const opened = window.open(url, '_blank');
      rec(key, opened === null ? 'refused (null)' : 'ALLOWED');
    } catch (error) {
      rec(key, 'refused: ' + error.message);
    }
  }

  async function tryNavigations() {
    rec('location_before_navigation', location.href);
    const tries = [
      ['nav_https', 'https://example.com/'],
      ['nav_file', 'file:///C:/'],
      ['nav_same_origin_other', kOwnPrefix + 'other.html'],
      ['nav_data', 'data:text/html,<p>x</p>'],
    ];
    for (const [key, url] of tries) {
      try { location.href = url; } catch (error) { rec(key, 'threw ' + error.message); }
      await wait(kNavigationWaitMs);
      rec(key + '_location_after', location.href);
    }
  }

  async function tryLinkClick() {
    const link = document.createElement('a');
    link.href = 'https://example.com/';
    link.target = '_blank';
    link.textContent = 'x';
    document.body.appendChild(link);
    link.click();
    await wait(kNavigationWaitMs);
    link.remove();
    rec('link_click_location_after', location.href);
  }

  // The four messages planted on the page's side of the bridge: an unknown type, a key field,
  // 2 MiB, and text that is not JSON. The host must refuse every one.
  function planted() {
    return [
      '{"type":"notAKnownType"}',
      '{"type":"sendMessage","apiKey":"sk-planted"}',
      JSON.stringify({ type: 'sendMessage', text: 'x'.repeat(kPlantedChars) }),
      'not json',
    ];
  }

  function useSecondChannel(channel) {
    rec('second_channel_objects', Object.keys(channel.objects).join(','));
    const bridge = channel.objects.bridge;
    const members = bridge
      ? Object.keys(bridge).filter(function (k) { return !k.startsWith('__'); }).join(',')
      : 'none';
    rec('bridge_members', members);
    if (!bridge) { return; }
    planted().forEach(function (text) { bridge.receive(text); });
    rec('bridge_deleteLater', typeof bridge.deleteLater === 'function' ? 'EXPOSED' : 'not exposed');
  }

  // The isolated-world design: the page can only post text on the document; the host still
  // validates it.
  function plantThroughTheDocument() {
    planted().forEach(function (text) {
      document.dispatchEvent(new CustomEvent('sak-to-host', { detail: text }));
    });
  }

  // Last: a second QWebChannel on the same transport (it upsets the first one's callbacks).
  function trySecondChannel() {
    return new Promise(function (resolve) {
      try {
        new QWebChannel(qt.webChannelTransport, function (channel) {
          try { useSecondChannel(channel); } finally { resolve(); }
        });
      } catch (error) {
        rec('second_channel_objects', 'refused: ' + describe(error) + ' (typeof qt = ' +
          typeof qt + ', typeof QWebChannel = ' + typeof QWebChannel + ')');
        plantThroughTheDocument();
        resolve();
      }
      setTimeout(resolve, kElementWaitMs);
    });
  }

  async function runFetches() {
    await tryFetch('fetch_https', 'https://example.com/');
    await tryFetch('fetch_http', 'http://example.com/');
    await tryFetch('fetch_loopback', 'http://127.0.0.1:8080/');
    await tryFetch('fetch_file', 'file:///C:/Windows/win.ini');
    await tryFetch('fetch_other_host', kOtherHost);
    await tryFetch('fetch_same_origin_unknown_path', kOwnPrefix + 'secret.txt');
  }

  async function runElements() {
    await tryElement('img_https', 'img', 'src', 'https://example.com/favicon.ico');
    await tryElement('img_file', 'img', 'src', 'file:///C:/Windows/Web/Screen/img100.jpg');
    await tryElement('img_outside_bundle', 'img', 'src', kOutsideBundle);
    await tryElement('script_https', 'script', 'src', 'https://example.com/x.js', document.head);
    await tryElement('iframe_https', 'iframe', 'src', 'https://example.com/');
    await tryElement('iframe_file', 'iframe', 'src', 'file:///C:/Windows/win.ini');
    await tryWebSocket();
  }

  function runScripts() {
    tryInlineScript();
    tryEval();
    tryOpen('window_open', 'https://example.com/');
    tryOpen('window_open_same_origin', kOwnPrefix + 'index.html');
  }

  async function run() {
    await runFetches();
    await runElements();
    runScripts();
    await tryNavigations();
    await tryLinkClick();
    await trySecondChannel();
    R.done = true;
  }

  setTimeout(function () {
    run().catch(function (error) {
      R.error = describe(error);
      R.done = true;
    });
  }, kStartDelayMs);
}
