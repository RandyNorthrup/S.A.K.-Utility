// S.A.K. Utility -- Workflows canvas: the page itself. It opens the workflow the Workflows tab
// selects, lets the technician change it on the board and in the inspector, has S.A.K. check
// it as they go (at most one check per pause in editing), and saves it over the revision it was
// opened at. A save that is no longer over what is stored is refused and offered a reload,
// never merged. Deleting, the reason for a save that removes steps, importing and exporting are
// S.A.K.'s own dialogs, not the page's. The page draws no status line: S.A.K.'s status bar
// says what each change did. A run of the stored workflow (Step by step or Run all) is shown in
// the run view (run.js) in place of the board.
'use strict';

// One block: what this file declares stays its own (classic scripts share one global scope).
{
  const NS = window.SakFlows;
  const dom = NS.dom;
  const bridge = NS.bridge;
  const S = NS.state;
  const model = NS.model;

  const CHECK_PAUSE_MS = 400;

  const ui = {};
  let checkTimer = null;
  let lastChecked = '';
  let busy = false;
  // A selection that arrived before the schema: opened once the page has started.
  let pendingSelect = null;

  // -- Notices -----------------------------------------------------------------------------

  // One notice at a time, with its choices; a later one replaces it.
  function notice(text, choices) {
    dom.clear(ui.notice);
    ui.notice.hidden = false;
    ui.notice.append(dom.el('span', 'notice-text', text));
    (choices || []).forEach(function (choice) {
      ui.notice.append(dom.button(choice.label, choice.title, function () {
        clearNotice();
        choice.run();
      }));
    });
    ui.notice.append(dom.button('Dismiss', 'Hide this message', clearNotice, 'btn btn-quiet'));
  }

  function clearNotice() {
    dom.clear(ui.notice);
    ui.notice.hidden = true;
  }

  function failed(reply) {
    if (reply.code !== 'cancelled') {
      notice(reply.error || 'S.A.K. refused the request.');
    }
  }

  // -- Drawing -----------------------------------------------------------------------------

  function titleText() {
    if (!S.doc) {
      return '';
    }
    return (S.doc.name || S.flowId) + (S.dirty ? ' (not saved)' : '');
  }

  function updateToolbar() {
    const running = NS.run.shown();
    const open = Boolean(S.doc) && !running;
    const editable = open && !S.builtIn && S.canWrite;
    ui.title.textContent = titleText();
    ui.editTools.forEach(function (control) { control.disabled = !editable; });
    ui.openTools.forEach(function (control) { control.disabled = !open; });
    ui.save.disabled = !editable || !S.dirty || busy;
    ui.undo.disabled = !editable || S.undo.length === 0;
    ui.redo.disabled = !editable || S.redo.length === 0;
    ui.remove.disabled = !editable;
    ui.runTools.forEach(function (control) { control.disabled = !open || S.dirty; });
    ui.empty.hidden = open || running;
    ui.main.hidden = !open;
  }

  function refresh() {
    NS.board.render();
    NS.inspector.render();
    updateToolbar();
  }

  // After a field edit in the inspector: the inspector already shows the new value, and
  // drawing it again would take the focus from the field the technician moved to.
  function edited() {
    NS.board.render();
    updateToolbar();
  }

  function inspectorHasFocus() {
    return ui.inspector.contains(document.activeElement);
  }

  NS.refresh = refresh;
  NS.edited = edited;

  NS.select = function (selection) {
    S.sel = selection;
    NS.board.refreshSelection();
    NS.inspector.showEdit();
  };

  // -- Checking ----------------------------------------------------------------------------

  function runCheck() {
    if (!S.doc) {
      return;
    }
    const text = model.docText();
    // Never the same document twice in a row: S.A.K. drops repeated identical messages.
    if (text === lastChecked) {
      return;
    }
    lastChecked = text;
    const id = S.flowId;
    bridge.request('check', { id: id, doc: text }).then(function (reply) {
      if (!reply.ok || id !== S.flowId || text !== model.docText()) {
        return;
      }
      S.findings = reply.findings;
      Object.assign(S.partDocs, reply.parts || {});
      NS.board.render();
      if (!inspectorHasFocus()) {
        NS.inspector.render();
      }
    });
  }

  function checkSoon() {
    clearTimeout(checkTimer);
    checkTimer = setTimeout(runCheck, CHECK_PAUSE_MS);
  }

  NS.onDocumentChanged = function () {
    checkSoon();
    updateToolbar();
  };

  // -- Opening -----------------------------------------------------------------------------

  function show(reply) {
    model.load(reply);
    lastChecked = model.docText();
    clearNotice();
    NS.inspector.showEdit();
    refresh();
    NS.board.fit();
  }

  function openFlow(id) {
    if (!id) {
      model.unload();
      refresh();
      return Promise.resolve();
    }
    return bridge.request('open', { id: id }).then(function (reply) {
      if (!reply.ok) {
        model.unload();
        refresh();
        failed(reply);
        return;
      }
      show(reply);
    });
  }

  // The tab selected a workflow. Unsaved changes are never dropped without asking.
  function selected(id) {
    if (!S.schema) {
      pendingSelect = id;
      return;
    }
    if (id === S.flowId && S.doc) {
      return;
    }
    if (!S.dirty) {
      openFlow(id);
      return;
    }
    notice('"' + (S.doc.name || S.flowId) + '" has changes that are not saved.', [
      { label: 'Save them', title: 'Save, then open the other workflow',
        run: function () { save().then(function (ok) { if (ok) { openFlow(id); } }); } },
      { label: 'Discard them', title: 'Drop the changes and open the other workflow',
        run: function () { openFlow(id); } }
    ]);
  }

  function listAgain() {
    return bridge.request('list', {}).then(function (reply) {
      if (reply.ok) {
        S.items = reply.items;
        S.canWrite = reply.can_write;
        updateToolbar();
      }
    });
  }

  // -- Saving ------------------------------------------------------------------------------

  function staleNotice() {
    notice('This workflow was changed elsewhere after you opened it, so your changes were not ' +
      'saved.', [
      { label: 'Reload', title: 'Open the stored workflow; your changes here are dropped',
        run: function () { S.dirty = false; openFlow(S.flowId); } }
    ]);
  }

  function saved(reply, text) {
    if (reply.ok) {
      S.rev = reply.revision;
      S.dirty = text !== model.docText();
      updateToolbar();
      return true;
    }
    if (reply.code === 'stale') {
      staleNotice();
    } else if (reply.code === 'invalid' && reply.findings) {
      S.findings = reply.findings;
      refresh();
      failed(reply);
    } else {
      failed(reply);
    }
    return false;
  }

  function save() {
    if (!S.doc || busy || S.builtIn) {
      return Promise.resolve(false);
    }
    busy = true;
    updateToolbar();
    const text = model.docText();
    return bridge.request('save', { id: S.flowId, doc: text, base: S.rev }).then(function (reply) {
      busy = false;
      return saved(reply, text);
    });
  }

  // -- The workflow's commands -------------------------------------------------------------

  function showHistory() {
    bridge.request('history', { id: S.flowId }).then(function (reply) {
      if (!reply.ok) {
        failed(reply);
        return;
      }
      NS.inspector.showHistory(reply.versions, function (version) {
        bridge.request('restore', { id: S.flowId, version: version, base: S.rev })
          .then(function (result) {
            if (result.ok) {
              S.dirty = false;
              openFlow(S.flowId);
            } else if (result.code === 'stale') {
              staleNotice();
            } else {
              failed(result);
            }
          });
      });
    });
  }

  function addPart(part) {
    bridge.request('part', { id: part.id }).then(function (reply) {
      if (!reply.ok) {
        failed(reply);
        return;
      }
      const where = NS.board.viewCenter();
      const node = model.addPartNode(part.id, reply.doc, where[0], where[1]);
      S.sel = { node: node.id };
      NS.inspector.showEdit();
      refresh();
    });
  }

  function showParts() {
    bridge.request('parts', {}).then(function (reply) {
      if (!reply.ok) {
        failed(reply);
        return;
      }
      S.parts = reply.parts;
      NS.inspector.showParts(addPart);
    });
  }

  function addStep(kind) {
    const where = NS.board.viewCenter();
    const node = model.addNode(kind, where[0], where[1]);
    S.sel = { node: node.id };
    NS.inspector.showEdit();
    refresh();
  }

  function deleteSelected() {
    if (S.sel && S.sel.node) {
      model.removeNode(S.sel.node);
    } else if (S.sel && typeof S.sel.edge === 'number') {
      model.removeEdge(S.sel.edge);
    } else {
      return;
    }
    NS.select(null);
    refresh();
  }

  // A run is of the workflow as stored: unsaved changes are saved first or not run at all.
  function runFlow(mode) {
    if (!S.doc || S.dirty) {
      notice('Save this workflow before you run it.');
      return;
    }
    NS.run.start(S.flowId, mode);
  }

  function simple(type, fields) {
    bridge.request(type, fields).then(function (reply) {
      if (!reply.ok) {
        failed(reply);
      }
    });
  }

  function undoRedo(forward) {
    if (forward ? model.redo() : model.undo()) {
      NS.inspector.showEdit();
      refresh();
    }
  }

  // -- Building the page -------------------------------------------------------------------

  function kindMenu() {
    const menu = dom.select([{ value: '', label: 'Add step...' }], '', function (kind) {
      menu.value = '';
      if (kind) {
        addStep(kind);
      }
    });
    menu.classList.add('toolbar-select');
    menu.title = 'Add a step of the kind you choose';
    ui.kindMenu = menu;
    return menu;
  }

  // The kinds come with the schema, after the page is built.
  function fillKindMenu() {
    model.schemaList('kinds').forEach(function (kind) {
      const option = dom.el('option', '', kind);
      option.value = kind;
      ui.kindMenu.append(option);
    });
  }

  function editButtons() {
    ui.undo = dom.button('Undo', 'Undo the last change (Ctrl+Z)', function () { undoRedo(false); });
    ui.redo = dom.button('Redo', 'Redo (Ctrl+Y)', function () { undoRedo(true); });
    ui.editTools = [kindMenu(),
      dom.button('Add part...', 'Add a step that uses a part from the library', showParts),
      dom.button('Delete selected', 'Remove the selected step or connection (Delete)',
        deleteSelected)];
    return ui.editTools.concat([ui.undo, ui.redo]);
  }

  function openButtons() {
    ui.save = dom.button('Save', 'Save this workflow (Ctrl+S)', function () { save(); },
      'btn btn-primary');
    ui.remove = dom.button('Delete...', 'Move this workflow to the workflow trash',
      function () { simple('remove', { id: S.flowId }); });
    ui.openTools = [
      dom.button('Fit', 'Show the whole workflow (F)', function () { NS.board.fit(); }),
      dom.button('Check', 'Check this workflow now', function () { lastChecked = ''; runCheck(); }),
      dom.button('Versions', 'Show the kept versions of this workflow', showHistory),
      dom.button('Duplicate', 'Make an editable copy of this workflow',
        function () { simple('duplicate', { id: S.flowId }); }),
      dom.button('Export...', 'Save this workflow as a .sakflow file',
        function () { simple('export', { id: S.flowId }); })];
    ui.runTools = [
      dom.button('Step by step', 'Run this workflow, asking before every step',
        function () { runFlow('assisted'); }),
      dom.button('Run all', 'Run this workflow without asking, after one confirmation; a ' +
        'step that can erase data or stop Windows from starting is refused',
        function () { runFlow('unattended'); })];
    return ui.openTools.concat(ui.runTools, [ui.remove, ui.save]);
  }

  function buildToolbar() {
    const bar = dom.el('div', 'toolbar');
    ui.title = dom.el('span', 'toolbar-title', '');
    bar.append(...editButtons(), dom.el('span', 'toolbar-gap', ''), ui.title,
      dom.el('span', 'toolbar-gap', ''), ...openButtons());
    return bar;
  }

  function buildEmpty() {
    const empty = dom.el('div', 'empty');
    empty.append(dom.el('p', 'muted', 'Select a workflow in the library to see it here.'),
      dom.button('Import...', 'Review a .sakflow file and add its workflow',
        function () { simple('import', {}); }));
    return empty;
  }

  function buildPage() {
    const root = document.getElementById('app');
    ui.notice = dom.el('div', 'notice');
    ui.notice.hidden = true;
    ui.empty = buildEmpty();
    ui.main = dom.el('div', 'main');
    const board = dom.el('div', 'board');
    const inspector = dom.el('aside', 'inspector');
    ui.inspector = inspector;
    ui.main.append(board, inspector);
    const run = dom.el('section', 'run');
    root.append(buildToolbar(), ui.notice, ui.empty, ui.main, run);
    NS.board.init(board);
    NS.inspector.init(inspector);
    NS.run.init(run, updateToolbar);
    updateToolbar();
  }

  // -- Keys --------------------------------------------------------------------------------

  function typing(event) {
    const tag = event.target.tagName;
    return tag === 'INPUT' || tag === 'TEXTAREA' || tag === 'SELECT';
  }

  // Ctrl+S saves anywhere; the other keys act on the board, never inside a text box (where
  // Ctrl+Z is the box's own undo).
  function boardKey(event) {
    const ctrl = event.ctrlKey || event.metaKey;
    const key = String(event.key || '').toLowerCase();
    const keys = ctrl ? { z: function () { undoRedo(false); }, y: function () { undoRedo(true); } }
      : { delete: deleteSelected, f: function () { NS.board.fit(); } };
    return keys[key] || null;
  }

  function onKey(event) {
    if ((event.ctrlKey || event.metaKey) && String(event.key || '').toLowerCase() === 's') {
      event.preventDefault();
      save();
      return;
    }
    if (typing(event) || !S.doc || model.readOnly()) {
      return;
    }
    const action = boardKey(event);
    if (action) {
      event.preventDefault();
      action();
    }
  }

  // -- Start -------------------------------------------------------------------------------

  // The colours S.A.K.'s status bar gives an error and a warning in the current theme, for a
  // finding's border and level (flows.css: --flows-error, --flows-warning). The words and the
  // border's weight say the severity; the colour only matches the rest of S.A.K.
  function applyTones(tones) {
    if (!tones || typeof tones !== 'object') {
      return;
    }
    dom.rootColour('--flows-error', tones.error);
    dom.rootColour('--flows-warning', tones.warning);
  }

  function start() {
    Promise.all([bridge.request('schema', {}), bridge.request('ready', {}), listAgain()])
      .then(function (replies) {
        if (!replies[0].ok || !replies[1].ok) {
          notice('The workflow canvas could not start: ' +
            (replies[0].error || replies[1].error || 'S.A.K. refused it.'));
          return;
        }
        S.schema = replies[0];
        S.canWrite = replies[1].can_write;
        applyTones(replies[1].tones);
        NS.run.show(replies[1].run);
        fillKindMenu();
        openFlow(pendingSelect !== null ? pendingSelect : replies[1].select);
        pendingSelect = null;
      });
  }

  function lost() {
    notice('The workflow canvas cannot reach S.A.K. Close the Workflows tab and open it again.');
  }

  function boot() {
    buildPage();
    document.addEventListener('keydown', onKey);
    bridge.onPush('select', function (message) { selected(message.id || ''); });
    bridge.onPush('catalog', function () { listAgain(); });
    bridge.onPush('theme', function (message) { applyTones(message.tones); });
    bridge.onPush('run_event', function (message) { NS.run.show(message.run); });
    bridge.connect(start, lost);
  }

  if (document.readyState === 'loading') {
    document.addEventListener('DOMContentLoaded', boot);
  } else {
    boot();
  }
}
