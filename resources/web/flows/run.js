// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

// S.A.K. Utility -- Workflows canvas: the run view. It shows one workflow run as S.A.K. sends it
// (a "run_event" push): the checklist with each step's evidence or reason (and a running step's
// latest progress note, as text), the notices, and the
// cards S.A.K. waits on (an input, a step the technician did, a check, a decision, an approval).
// An answer goes back as "run_answer" and S.A.K. decides what it means: an approval is the
// approval service's and is judged again, and a step only S.A.K.'s confirmation dialog may
// confirm has no buttons here. The page counts nothing and draws no status: S.A.K.'s status bar
// says how far the run is.
'use strict';

// One block: what this file declares stays its own (classic scripts share one global scope).
{
  const NS = window.SakFlows;
  const dom = NS.dom;
  const bridge = NS.bridge;

  const STATUS_WORDS = {
    todo: 'To do',
    running: 'Running',
    waiting: 'Waiting for you',
    done: 'Done',
    failed: 'Failed',
    skipped: 'Skipped'
  };
  const MODE_WORDS = { assisted: 'Step by step', unattended: 'Run all' };
  const TEXT_MAX = 4096;

  const ui = {};
  let current = null;
  let onChange = null;

  // -- Talking to S.A.K. -------------------------------------------------------------------

  function showError(text) {
    ui.error.textContent = text;
    ui.error.hidden = false;
  }

  function send(type, fields) {
    ui.error.hidden = true;
    return bridge.request(type, fields).then(function (reply) {
      if (!reply.ok && reply.code !== 'cancelled') {
        showError(reply.error || 'S.A.K. refused the request.');
      }
      return reply;
    });
  }

  function answer(card, choice, text) {
    send('run_answer', { card: card.id, choice: choice, text: String(text || '') });
  }

  // -- Cards -------------------------------------------------------------------------------

  function textBox(label) {
    const area = dom.el('textarea', 'control');
    area.rows = 3;
    area.maxLength = TEXT_MAX;
    return { wrap: dom.labelled(label, area), area: area };
  }

  function choiceRow(card, box) {
    const row = dom.el('div', 'run-choices');
    card.choices.forEach(function (choice) {
      row.append(dom.button(choice.label, '', function () {
        answer(card, choice.id, box ? box.area.value : '');
      }));
    });
    return row;
  }

  function inputBody(card, body) {
    let control = null;
    if (card.choices.length > 0) {
      control = dom.select(card.choices.map(function (choice) {
        return { value: choice.id, label: choice.label || choice.id };
      }), card.choices[0].id, function () {});
    } else {
      control = dom.el('input', 'control');
      control.type = 'text';
      control.maxLength = TEXT_MAX;
    }
    body.append(dom.labelled('Value', control), dom.button('Use this value', '',
      function () { answer(card, '', control.value); }, 'btn btn-primary'));
  }

  function approvalBody(card, body) {
    const approval = card.approval || {};
    const subject = approval.subject || {};
    if (card.policy_class) {
      body.append(dom.el('div', 'muted', 'Risk: ' + NS.words(card.policy_class)));
    }
    if (subject.command) {
      body.append(dom.el('div', 'readonly mono run-command', subject.command));
    }
    if (approval.note) {
      body.append(dom.el('div', 'note', approval.note));
    }
    if (card.native) {
      body.append(dom.el('p', 'run-native',
        'Confirm or reject this step in S.A.K.\'s confirmation dialog.'));
      return;
    }
    const box = textBox('Reason (optional)');
    body.append(box.wrap, choiceRow(card, box));
  }

  function cardBody(card, body) {
    if (card.kind === 'input') {
      inputBody(card, body);
    } else if (card.kind === 'approval') {
      approvalBody(card, body);
    } else {
      const box = textBox(card.kind === 'choice' ? 'Note (optional)' : 'Evidence');
      body.append(box.wrap, choiceRow(card, box));
    }
  }

  function cardView(card) {
    const view = dom.el('div', 'run-card' + (card.native ? ' run-card-native' : ''));
    view.append(dom.el('div', 'run-card-title', card.title || card.node_id));
    if (card.text) {
      view.append(dom.el('div', 'readonly', card.text));
    }
    cardBody(card, view);
    if (card.error) {
      view.append(dom.el('div', 'run-error', card.error));
    }
    return view;
  }

  // -- The checklist and the finish --------------------------------------------------------

  function itemView(item) {
    const row = dom.el('div', 'list-row run-item');
    row.append(dom.el('span', 'list-main', item.title || item.node_id),
      dom.el('span', 'run-status', STATUS_WORDS[item.status] || item.status));
    const said = item.status === 'done' ? item.evidence : item.reason;
    if (said) {
      row.append(dom.el('span', 'list-sub', said));
    }
    // A running step's latest progress note comes from the tool that runs it: untrusted text,
    // shown as text only (dom.el sets textContent), never parsed as markup.
    if (item.status === 'running' && item.note) {
      row.append(dom.el('span', 'list-sub run-note', item.note));
    }
    return row;
  }

  function finishView(run) {
    const view = dom.el('div', 'run-finish');
    view.append(dom.el('p', '', run.state === 'abandoned'
      ? 'This run was closed before it finished: ' + (run.finish.end_reason || '')
      : 'This run is finished.'));
    (run.finish.refused || []).forEach(function (refused) {
      view.append(dom.el('div', 'note', refused.title + ': ' + refused.reason));
    });
    return view;
  }

  // -- Drawing -----------------------------------------------------------------------------

  function drawHead(run) {
    dom.clear(ui.head);
    ui.head.append(dom.el('span', 'run-title', run.flow_name || run.flow_id),
      dom.el('span', 'muted', MODE_WORDS[run.mode] || run.mode));
  }

  function drawButtons(run) {
    const open = run.state === 'open';
    ui.cancel.hidden = !open;
    ui.abandonOpen.hidden = !open;
    ui.close.hidden = open;
    if (!open) {
      ui.abandon.hidden = true;
    }
  }

  function draw() {
    const run = current;
    drawHead(run);
    drawButtons(run);
    dom.clear(ui.notices);
    (run.notices || []).forEach(function (text) {
      ui.notices.append(dom.el('div', 'note', text));
    });
    dom.clear(ui.cards);
    (run.cards || []).forEach(function (card) { ui.cards.append(cardView(card)); });
    dom.clear(ui.items);
    (run.items || []).forEach(function (item) { ui.items.append(itemView(item)); });
    dom.clear(ui.finish);
    if (run.finish) {
      ui.finish.append(finishView(run));
    }
  }

  function show(run) {
    if (!run || typeof run !== 'object' || !run.run_id) {
      return;
    }
    current = run;
    ui.root.hidden = false;
    draw();
    if (onChange) {
      onChange();
    }
  }

  function close() {
    current = null;
    ui.root.hidden = true;
    if (onChange) {
      onChange();
    }
  }

  function start(flowId, mode) {
    return send('run_start', { id: flowId, mode: mode, inputs: {} });
  }

  // -- Building ----------------------------------------------------------------------------

  function buildAbandon() {
    const box = textBox('Why is this run being closed before it finished?');
    ui.abandon = dom.el('div', 'run-abandon');
    ui.abandon.hidden = true;
    ui.abandon.append(box.wrap, dom.button('Close the run', 'Close this run with the reason above',
      function () {
        send('run_abandon', { reason: box.area.value }).then(function (reply) {
          if (reply.ok) {
            ui.abandon.hidden = true;
          }
        });
      }, 'btn btn-danger'));
  }

  function buildBar() {
    const bar = dom.el('div', 'run-bar');
    ui.head = dom.el('div', 'run-head');
    ui.cancel = dom.button('Cancel run', 'Stop the run; steps marked to always run still run',
      function () { send('run_cancel', {}); });
    ui.abandonOpen = dom.button('Close before it finishes...',
      'Close this run now, with a reason', function () { ui.abandon.hidden = false; });
    ui.close = dom.button('Back to the workflow', 'Leave the run view', close);
    bar.append(ui.head, dom.el('span', 'toolbar-gap', ''), ui.cancel, ui.abandonOpen, ui.close);
    return bar;
  }

  function init(root, changed) {
    onChange = changed;
    ui.root = root;
    ui.root.hidden = true;
    ui.error = dom.el('div', 'run-error');
    ui.error.hidden = true;
    ui.notices = dom.el('div', 'run-notices');
    ui.cards = dom.el('div', 'run-cards');
    ui.items = dom.el('div', 'run-items');
    ui.finish = dom.el('div', 'run-finish-host');
    buildAbandon();
    root.append(buildBar(), ui.abandon, ui.error, ui.finish, ui.notices, ui.cards,
      dom.el('div', 'insp-title', 'Steps'), ui.items);
  }

  NS.run = {
    init: init,
    show: show,
    start: start,
    shown: function () { return current !== null; }
  };
}
