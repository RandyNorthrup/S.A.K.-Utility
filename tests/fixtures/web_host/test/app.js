// Web host test page (tests/unit/test_web_host_pages.cpp): it reaches the host only through the
// bridge's document events (W-D14), reports what the page could and could not do, and echoes what
// the host sends. It also sends what the bridge world must drop, before its hello.
(function () {
  'use strict';
  const toHost = function (detail) {
    document.dispatchEvent(new CustomEvent('sak-to-host', { detail: detail }));
  };
  const send = function (message) { toHost(JSON.stringify(message)); };
  let reported = false;
  document.addEventListener('sak-to-page', function (event) {
    const message = JSON.parse(event.detail);
    if (message.sak === 'host-ready') {
      if (reported) { return; }
      reported = true;
      let fetched = 'not-tried';
      fetch('https://example.invalid/').then(
        function () { fetched = 'reached'; },
        function () { fetched = 'refused'; }
      ).finally(function () {
        send({
          type: 'ready',
          inlineScriptRan: window.inlineScriptRan === true,
          fetched: fetched,
          qtInPageWorld: typeof qt
        });
      });
      return;
    }
    if (message.type === 'echo') {
      send({ type: 'echoed', text: message.text });
    }
  });
  // Dropped by the bridge world, never answered: not a string, not JSON, no type, a "sak" key.
  toHost({ type: 'ready' });
  toHost('not json');
  send({ text: 'no type' });
  send({ sak: 'to-host', type: 'ready' });
  send({ sak: 'hello' });
})();
