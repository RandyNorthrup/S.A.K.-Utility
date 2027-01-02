// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

// S.A.K. Utility -- Workflows canvas: the page's side of the web host's bridge.
//
// The page never sees a Qt object. It talks to S.A.K. only with document CustomEvents whose
// detail is a JSON string: it sends 'sak-to-host' and hears 'sak-to-page'. It says hello until
// the bridge world answers host-ready, then every request carries {v, type, req} and gets one
// reply with the same req. A reply that does not come is a timeout, never a hang. S.A.K. checks
// every message again and refuses what it does not know; nothing here is trusted by the host.
'use strict';

// One block: what this file declares stays its own (classic scripts share one global scope).
{
  const NS = window.SakFlows;
  const PROTOCOL_VERSION = 1;
  const REPLY_TIMEOUT_MS = 20000;
  const HELLO_RETRY_MS = 400;
  const HELLO_TRIES = 50;
  // Request ids stay within [a-z0-9-]{1,32}: "r" and a base-36 counter that wraps.
  const REQUEST_ID_SPACE = 2176782336;
  const RADIX = 36;

  const pending = new Map();
  const pushHandlers = new Map();
  let counter = 0;
  let onReadyCallback = null;
  let onLostCallback = null;
  let helloTimer = null;
  let helloCount = 0;
  let connected = false;

  function dispatch(message) {
    document.dispatchEvent(new CustomEvent('sak-to-host', { detail: JSON.stringify(message) }));
  }

  function nextRequestId() {
    counter = (counter + 1) % REQUEST_ID_SPACE;
    return 'r' + counter.toString(RADIX);
  }

  // Resolves with the reply: {ok: true, ...} or {ok: false, code, error}. Never rejects.
  function request(type, fields) {
    return new Promise(function (resolve) {
      const req = nextRequestId();
      const timer = setTimeout(function () {
        pending.delete(req);
        resolve({ ok: false, code: 'timeout', error: 'S.A.K. did not answer.' });
      }, REPLY_TIMEOUT_MS);
      pending.set(req, { resolve: resolve, timer: timer });
      dispatch(Object.assign({ v: PROTOCOL_VERSION, type: type, req: req }, fields || {}));
    });
  }

  function settle(message) {
    const entry = pending.get(message.req);
    if (!entry) {
      return;
    }
    pending.delete(message.req);
    clearTimeout(entry.timer);
    entry.resolve(message);
  }

  function hostReady() {
    if (connected) {
      return;
    }
    connected = true;
    clearInterval(helloTimer);
    if (onReadyCallback) {
      onReadyCallback();
    }
  }

  function route(message) {
    if (message.sak === 'host-ready') {
      hostReady();
      return;
    }
    if (message.type === 'reply') {
      settle(message);
      return;
    }
    const handler = pushHandlers.get(message.type);
    if (handler) {
      handler(message);
    }
  }

  function onHostEvent(event) {
    if (typeof event.detail !== 'string') {
      return;
    }
    let message = null;
    try {
      message = JSON.parse(event.detail);
    } catch (error) {
      return;
    }
    if (message && typeof message === 'object') {
      route(message);
    }
  }

  function sayHello() {
    helloCount += 1;
    if (helloCount > HELLO_TRIES) {
      clearInterval(helloTimer);
      if (onLostCallback) {
        onLostCallback();
      }
      return;
    }
    dispatch({ sak: 'hello' });
  }

  function connect(onReady, onLost) {
    onReadyCallback = onReady;
    onLostCallback = onLost;
    document.addEventListener('sak-to-page', onHostEvent);
    // The timer first: a host that is ready answers the first hello before sayHello returns, and
    // hostReady stops the timer. Set afterward, it ran on, and after HELLO_TRIES the page said it
    // could not reach S.A.K. while it was working.
    helloTimer = setInterval(sayHello, HELLO_RETRY_MS);
    sayHello();
  }

  function onPush(type, handler) {
    pushHandlers.set(type, handler);
  }

  NS.bridge = { connect: connect, request: request, onPush: onPush };
}
