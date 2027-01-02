// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

// S.A.K. Utility -- Workflows canvas: the inspector beside the board. With nothing selected it
// shows the workflow's own fields; with a step selected, the step (its action's command shown in
// full, with its risk class); with a connection selected, the connection. Below each, what the
// check found there. It also shows the parts library and the workflow's kept versions.
'use strict';

// One block: what this file declares stays its own (classic scripts share one global scope).
{
  const NS = window.SakFlows;
  const dom = NS.dom;
  const S = NS.state;
  const model = NS.model;

  const DEFAULT_TIMEOUT_SECONDS = 60;
  const BODY_ROWS = 5;
  const COMMAND_ROWS = 8;
  const SHORT_ROWS = 3;

  let panel = null;
  let mode = { kind: 'edit' };

  function init(container) {
    panel = container;
  }

  // Applies one field edit, then redraws the board (the inspector already shows it).
  function commit(target, key, transform) {
    return function (value) {
      model.setField(target, key, transform ? transform(value) : value);
      NS.edited();
    };
  }

  // A field whose value changes which fields the inspector shows (a step's kind).
  function commitAndRebuild(target, key) {
    return function (value) {
      model.setField(target, key, value);
      NS.refresh();
    };
  }

  function lines(value) {
    return String(value).split('\n').map(function (line) { return line.trim(); })
      .filter(function (line) { return line.length > 0; });
  }

  function section(title) {
    const box = dom.el('section', 'insp-section');
    box.append(dom.el('h2', 'insp-title', title));
    return box;
  }

  function readOnlyBlock(label, text, className) {
    const wrap = dom.el('div', 'field');
    wrap.append(dom.el('span', 'field-label', label), dom.el('div', className || 'readonly', text));
    return wrap;
  }

  // -- Findings ----------------------------------------------------------------------------

  function findingRow(finding) {
    const row = dom.el('button', 'finding finding-' + finding.level);
    row.type = 'button';
    row.append(dom.el('span', 'finding-level', finding.level),
      dom.el('span', 'finding-text', finding.message),
      dom.el('span', 'finding-where', finding.rule + (finding.path ? ' at ' + finding.path : '')));
    row.addEventListener('click', function () {
      const id = model.nodeIdOfPath(finding.path);
      if (id && model.nodeById(id)) {
        NS.select({ node: id });
        NS.board.focusNode(id);
      }
    });
    return row;
  }

  function findingsSection(found, title) {
    const box = section(title);
    if (found.length === 0) {
      box.append(dom.el('p', 'muted', 'The check found nothing here.'));
      return box;
    }
    found.forEach(function (finding) { box.append(findingRow(finding)); });
    return box;
  }

  // -- The workflow ------------------------------------------------------------------------

  function workflowSection() {
    const doc = S.doc;
    const box = section('Workflow');
    box.append(readOnlyBlock('Id', S.flowId),
      dom.labelled('Name', dom.textInput(doc.name, model.limit('name'), commit(doc, 'name'))),
      dom.labelled('Category', dom.select(model.schemaList('groups'), doc.group,
        commit(doc, 'group'))),
      dom.labelled('Icon', dom.select(model.schemaList('icons'), doc.icon, commit(doc, 'icon'))),
      dom.labelled('Summary', dom.textArea(doc.summary, model.limit('summary'), SHORT_ROWS,
        commit(doc, 'summary'))),
      dom.labelled('Order', dom.numberInput(doc.order, commit(doc, 'order', Number))));
    if (doc.copiedFrom) {
      box.append(readOnlyBlock('Copied from', doc.copiedFrom));
    }
    return box;
  }

  // -- A step ------------------------------------------------------------------------------

  function defaultArgs(tool) {
    const entry = model.schemaList('tools').find(function (t) { return t.name === tool; });
    if (entry && entry.shell) {
      return { command: '', timeout_seconds: DEFAULT_TIMEOUT_SECONDS };
    }
    return tool === 'sak_app_action' ? { id: '' } : {};
  }

  function toolEntry(tool) {
    return model.schemaList('tools').find(function (t) { return t.name === tool; }) || null;
  }

  function setTool(node, tool) {
    model.remember();
    if (!tool) {
      delete node.action;
      delete node.risk;
    } else {
      const entry = toolEntry(tool);
      node.action = { tool: tool, operation: entry.operations[0] || '', args: defaultArgs(tool) };
      node.risk = node.risk || model.schemaList('risks')[0];
    }
    model.changed();
    NS.refresh();
  }

  function argsEditor(action) {
    const area = dom.textArea(JSON.stringify(action.args || {}, null, 1), 0, SHORT_ROWS,
      function (value) {
        let parsed = null;
        try {
          parsed = JSON.parse(value);
        } catch (error) {
          area.classList.add('invalid');
          return;
        }
        area.classList.remove('invalid');
        commit(action, 'args')(parsed);
      });
    area.classList.add('mono');
    return dom.labelled('Arguments (JSON)', area);
  }

  function commandEditor(action, entry) {
    if (entry.shell) {
      const area = dom.textArea(action.args.command, model.limit('command'), COMMAND_ROWS,
        commit(action.args, 'command'));
      area.classList.add('mono');
      return [dom.labelled('Command (' + action.tool + ')', area),
        dom.labelled('Time limit (seconds)', dom.numberInput(action.args.timeout_seconds,
          commit(action.args, 'timeout_seconds', Number)))];
    }
    if (action.tool === 'sak_app_action') {
      return [dom.labelled('S.A.K. action id', dom.textInput(action.args.id, 0,
        commit(action.args, 'id'))), argsEditor(action)];
    }
    return [argsEditor(action)];
  }

  function actionSection(node) {
    const box = section('Action');
    const tools = [{ value: '', label: '(runs nothing)' }].concat(
      model.schemaList('tools').map(function (t) { return t.name; }));
    const action = node.action;
    box.append(dom.labelled('Tool', dom.select(tools, action ? action.tool : '',
      function (tool) { setTool(node, tool); })));
    const entry = action ? toolEntry(action.tool) : null;
    if (!action || !entry) {
      return box;
    }
    box.append(dom.labelled('Operation', dom.select(NS.wordOptions(entry.operations),
      action.operation, commit(action, 'operation'))));
    commandEditor(action, entry).forEach(function (field) { box.append(field); });
    box.append(dom.labelled('Risk class', dom.select(NS.wordOptions(model.schemaList('risks')),
      node.risk, commit(node, 'risk'))));
    return box;
  }

  // What a part's step does, shown in full and read-only: it is the part's to change.
  function actionReadOnly(view) {
    const box = section('Action');
    if (!view.action) {
      box.append(dom.el('p', 'muted', 'This step runs nothing.'));
      return box;
    }
    const args = view.action.args || {};
    box.append(readOnlyBlock('Tool', view.action.tool + ' / ' + NS.words(view.action.operation)),
      readOnlyBlock('Command', String(args.command || args.id || JSON.stringify(args)), 'mono'),
      readOnlyBlock('Risk class', NS.words(view.risk)));
    return box;
  }

  function kindFields(node) {
    const fields = [];
    if (node.kind === 'decision') {
      fields.push(dom.labelled('Decided by (technician, ai or result:<step>)',
        dom.textInput(node.decide, 0, commit(node, 'decide'))));
    }
    if (node.kind === 'goto') {
      const targets = [{ value: '', label: '(choose a workflow)' }].concat(
        S.items.map(function (item) { return { value: item.id, label: item.name }; }));
      fields.push(dom.labelled('Opens the workflow', dom.select(targets, node.goto,
        commit(node, 'goto'))));
    }
    return fields;
  }

  function stepFields(node) {
    const box = section('Step');
    box.append(readOnlyBlock('Id', node.id),
      dom.labelled('Kind', dom.select(model.schemaList('kinds'), node.kind,
        commitAndRebuild(node, 'kind'))),
      dom.labelled('Title', dom.textInput(node.title, model.limit('title'), commit(node, 'title'))),
      dom.labelled('Subtitle', dom.textInput(node.sub, model.limit('sub'), commit(node, 'sub'))),
      dom.labelled('What to do', dom.textArea(node.body, model.limit('body'), BODY_ROWS,
        commit(node, 'body'))),
      dom.labelled('Checks (one a line)', dom.textArea((node.checks || []).join('\n'), 0,
        SHORT_ROWS, commit(node, 'checks', lines))),
      dom.labelled('Evidence to keep', dom.textArea(node.evidence, model.limit('evidence'),
        SHORT_ROWS, commit(node, 'evidence'))),
      dom.labelled('Always', dom.checkbox(node.always, commit(node, 'always'))));
    kindFields(node).forEach(function (field) { box.append(field); });
    return box;
  }

  function partFields(node, view) {
    const box = section('Part');
    const part = S.parts.find(function (p) { return p.id === node.part; });
    box.append(readOnlyBlock('Id', node.id),
      readOnlyBlock('Uses the part', (part ? part.title + ' ' : '') + '(' + node.part + ')'),
      readOnlyBlock('Title', view.title || ''),
      readOnlyBlock('What to do', view.body || ''),
      dom.button('Make it a plain step', 'Copy the part\'s fields into this step to change them',
        function () { model.detachPart(node.id); NS.refresh(); }, 'btn btn-edit'));
    return box;
  }

  function nodeSections(node) {
    const view = model.viewOf(node);
    const sections = node.part ? [partFields(node, view), actionReadOnly(view)]
      : [stepFields(node), actionSection(node)];
    sections.push(dom.button('Delete step', 'Remove this step and its connections',
      function () {
        model.removeNode(node.id);
        NS.select(null);
        NS.refresh();
      }, 'btn btn-edit btn-danger'));
    sections.push(findingsSection(model.findingsForNode(node.id), 'Check'));
    return sections;
  }

  // -- A connection ------------------------------------------------------------------------

  function titleOf(id) {
    const node = model.nodeById(id);
    return node ? model.viewOf(node).title || id : id;
  }

  function edgeSections(index) {
    const edge = model.edges()[index];
    const box = section('Connection');
    box.append(readOnlyBlock('From', titleOf(edge.from)), readOnlyBlock('To', titleOf(edge.to)),
      dom.labelled('Type', dom.select(model.schemaList('edge_types'), edge.type,
        commit(edge, 'type'))),
      dom.labelled('Label', dom.textInput(edge.label, model.limit('edge_label'),
        commit(edge, 'label'))),
      dom.button('Delete connection', 'Remove this connection', function () {
        model.removeEdge(index);
        NS.select(null);
        NS.refresh();
      }, 'btn btn-edit btn-danger'));
    return [box, findingsSection(model.findingsForEdge(edge), 'Check')];
  }

  // -- Rendering ---------------------------------------------------------------------------

  function editSections() {
    const sel = S.sel;
    if (sel && sel.node && model.nodeById(sel.node)) {
      return nodeSections(model.nodeById(sel.node));
    }
    if (sel && typeof sel.edge === 'number' && model.edges()[sel.edge]) {
      return edgeSections(sel.edge);
    }
    return [workflowSection(), findingsSection(S.findings, 'Check: the whole workflow')];
  }

  function backButton() {
    return dom.button('Back', 'Back to the workflow\'s fields', function () {
      mode = { kind: 'edit' };
      render();
    });
  }

  function render() {
    if (!panel) {
      return;
    }
    dom.clear(panel);
    if (!S.doc) {
      return;
    }
    if (mode.kind !== 'edit') {
      panel.append(backButton());
      mode.build().forEach(function (box) { panel.append(box); });
      return;
    }
    if (S.builtIn) {
      panel.append(dom.el('p', 'note',
        'This workflow is built into S.A.K. and cannot be changed: duplicate it to make your own.'));
    }
    editSections().forEach(function (box) { panel.append(box); });
    dom.setReadOnly(panel, S.builtIn || !S.canWrite);
  }

  // -- The parts library and the kept versions ---------------------------------------------

  function partRow(part, onPick) {
    const row = dom.el('div', 'list-row');
    row.append(dom.el('span', 'list-main', part.title),
      dom.el('span', 'list-sub', part.id + (part.risk ? ' - ' + NS.words(part.risk) : '')),
      dom.button('Add', 'Add a step that uses this part', function () { onPick(part); },
        'btn btn-edit'));
    return row;
  }

  function showParts(onPick) {
    mode = { kind: 'parts', build: function () {
      const box = section('Parts library');
      if (S.parts.length === 0) {
        box.append(dom.el('p', 'muted', 'There are no parts.'));
      }
      S.parts.forEach(function (part) { box.append(partRow(part, onPick)); });
      dom.setReadOnly(box, S.builtIn || !S.canWrite);
      return [box];
    } };
    render();
  }

  // Restoring asks twice on the page: the version it replaces is kept, so it can be undone.
  function versionRow(version, onRestore) {
    const row = dom.el('div', 'list-row');
    const restore = dom.button('Restore', 'Put this version back', function () {
      if (restore.dataset.armed === 'yes') {
        onRestore(version.version);
        return;
      }
      restore.dataset.armed = 'yes';
      restore.textContent = 'Restore this version?';
    }, 'btn btn-edit');
    row.append(dom.el('span', 'list-main', version.when || version.version),
      dom.el('span', 'list-sub', [version.by, version.reason].filter(Boolean).join(': ')),
      restore);
    return row;
  }

  function showHistory(versions, onRestore) {
    mode = { kind: 'history', build: function () {
      const box = section('Kept versions');
      if (versions.length === 0) {
        box.append(dom.el('p', 'muted', 'No versions are kept for this workflow yet.'));
      }
      versions.forEach(function (version) { box.append(versionRow(version, onRestore)); });
      dom.setReadOnly(box, S.builtIn || !S.canWrite);
      return [box];
    } };
    render();
  }

  function showEdit() {
    mode = { kind: 'edit' };
    render();
  }

  NS.inspector = {
    init: init,
    render: render,
    showParts: showParts,
    showHistory: showHistory,
    showEdit: showEdit
  };
}
