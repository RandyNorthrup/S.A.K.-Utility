// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

// S.A.K. Utility -- Workflows canvas: the open workflow and every edit made to it.
//
// The page edits a copy of the stored document. Nothing here decides what is valid: S.A.K.
// checks the document (schema, policy rules) and the store decides what is saved. The
// enumerations (kinds, risks, tools, limits) come from S.A.K.'s "schema" reply, never from a
// list written here. A node that uses a part reads the part's fields (the schema's from_part
// keys) until it is made a plain step.
'use strict';

// One block: what this file declares stays its own (classic scripts share one global scope).
{
  const NS = window.SakFlows;
  const UNDO_LIMIT = 100;
  const MAX_ID_STEM = 56;

  const S = {
    schema: null,
    items: [],
    parts: [],
    partDocs: {},
    canWrite: true,
    flowId: '',
    doc: null,
    rev: '',
    builtIn: false,
    dirty: false,
    findings: [],
    sel: null,
    undo: [],
    redo: []
  };

  function nodes() {
    return S.doc ? S.doc.nodes : [];
  }

  function edges() {
    return S.doc ? S.doc.edges : [];
  }

  function nodeById(id) {
    return nodes().find(function (node) { return node.id === id; }) || null;
  }

  function itemById(id) {
    return S.items.find(function (item) { return item.id === id; }) || null;
  }

  function schemaList(key) {
    return S.schema ? S.schema[key] : [];
  }

  function limit(key) {
    return S.schema ? S.schema.limits[key] : 0;
  }

  // A node as it reads: one that uses a part takes the part's fields.
  function viewOf(node) {
    if (!node.part) {
      return node;
    }
    const part = S.partDocs[node.part];
    const view = Object.assign({}, node);
    if (!part) {
      view.kind = 'step';
      view.title = '(missing part ' + node.part + ')';
      return view;
    }
    schemaList('from_part').forEach(function (key) {
      if (part[key] !== undefined) {
        view[key] = part[key];
      }
    });
    return view;
  }

  // Nothing may be changed: a built-in, or no folder to save the technician's workflows into.
  function readOnly() {
    return S.builtIn || !S.canWrite;
  }

  function kindOf(node) {
    return viewOf(node).kind || 'step';
  }

  function isSideKind(kind) {
    return schemaList('side_kinds').indexOf(kind) >= 0;
  }

  // -- Loading -----------------------------------------------------------------------------

  function load(reply) {
    const doc = JSON.parse(reply.doc);
    doc.nodes = Array.isArray(doc.nodes) ? doc.nodes : [];
    doc.edges = Array.isArray(doc.edges) ? doc.edges : [];
    S.flowId = reply.id;
    S.doc = doc;
    S.rev = reply.revision;
    S.builtIn = Boolean(reply.built_in);
    S.partDocs = reply.parts || {};
    S.findings = reply.findings || [];
    S.dirty = false;
    S.sel = null;
    S.undo.length = 0;
    S.redo.length = 0;
  }

  function unload() {
    S.flowId = '';
    S.doc = null;
    S.rev = '';
    S.builtIn = false;
    S.findings = [];
    S.dirty = false;
    S.sel = null;
    S.undo.length = 0;
    S.redo.length = 0;
  }

  function docText() {
    return JSON.stringify(S.doc);
  }

  // -- Undo --------------------------------------------------------------------------------

  function remember() {
    S.undo.push(docText());
    if (S.undo.length > UNDO_LIMIT) {
      S.undo.shift();
    }
    S.redo.length = 0;
  }

  function changed() {
    S.dirty = true;
    if (NS.onDocumentChanged) {
      NS.onDocumentChanged();
    }
  }

  function step(from, to) {
    if (!S.doc || from.length === 0) {
      return false;
    }
    to.push(docText());
    S.doc = JSON.parse(from.pop());
    S.sel = null;
    changed();
    return true;
  }

  function undo() {
    return step(S.undo, S.redo);
  }

  function redo() {
    return step(S.redo, S.undo);
  }

  // -- Nodes and connections ----------------------------------------------------------------

  function snap(value) {
    const grid = limit('grid') || 1;
    const bound = limit('coord');
    const snapped = Math.round(value / grid) * grid;
    return Math.max(-bound, Math.min(bound, snapped));
  }

  function freeNodeId(stem) {
    const base = stem.slice(0, MAX_ID_STEM).replace(/-+$/, '') || 'step';
    let number = 1;
    while (nodeById(base + '-' + number)) {
      number += 1;
    }
    return base + '-' + number;
  }

  function titleFor(kind) {
    return kind.charAt(0).toUpperCase() + kind.slice(1);
  }

  function addNode(kind, x, y) {
    remember();
    const node = { id: freeNodeId(kind), kind: kind, title: titleFor(kind), x: snap(x), y: snap(y) };
    S.doc.nodes.push(node);
    changed();
    return node;
  }

  function addPartNode(partId, partDoc, x, y) {
    remember();
    S.partDocs[partId] = partDoc;
    const node = { id: freeNodeId(partId.replace(/^part-/, '')), part: partId, x: snap(x), y: snap(y) };
    S.doc.nodes.push(node);
    changed();
    return node;
  }

  function removeNode(id) {
    remember();
    S.doc.nodes = S.doc.nodes.filter(function (node) { return node.id !== id; });
    S.doc.edges = S.doc.edges.filter(function (edge) { return edge.from !== id && edge.to !== id; });
    changed();
  }

  function hasEdge(from, to) {
    return edges().some(function (edge) { return edge.from === from && edge.to === to; });
  }

  // A connection to or from a side note (rule, tool, gotcha) attaches it; any other is the
  // main path. Refused: a step to itself, or a connection that is already there.
  function addEdge(from, to) {
    const a = nodeById(from);
    const b = nodeById(to);
    if (!a || !b || from === to || hasEdge(from, to)) {
      return null;
    }
    const side = isSideKind(kindOf(a)) || isSideKind(kindOf(b));
    remember();
    const edge = { from: from, to: to, type: side ? 'attach' : 'flow' };
    S.doc.edges.push(edge);
    changed();
    return edge;
  }

  function removeEdge(index) {
    remember();
    S.doc.edges.splice(index, 1);
    changed();
  }

  function moveNode(id, x, y) {
    const node = nodeById(id);
    if (node) {
      node.x = snap(x);
      node.y = snap(y);
    }
  }

  // Sets one field; an empty value removes it (the stored form keeps nothing that says nothing).
  function setField(target, key, value) {
    remember();
    const empty = value === '' || value === null || value === undefined ||
      (Array.isArray(value) && value.length === 0);
    if (empty) {
      delete target[key];
    } else {
      target[key] = value;
    }
    changed();
  }

  // A part's node becomes a plain step holding the part's fields as they are now.
  function detachPart(id) {
    const node = nodeById(id);
    if (!node || !node.part || !S.partDocs[node.part]) {
      return;
    }
    const view = viewOf(node);
    remember();
    schemaList('from_part').forEach(function (key) {
      if (view[key] !== undefined) {
        node[key] = JSON.parse(JSON.stringify(view[key]));
      }
    });
    delete node.part;
    changed();
  }

  // -- Findings ----------------------------------------------------------------------------

  function findingsAt(prefix) {
    return S.findings.filter(function (finding) {
      return finding.path === prefix || finding.path.indexOf(prefix + '/') === 0;
    });
  }

  function findingsForNode(id) {
    return findingsAt('nodes/' + id);
  }

  function findingsForEdge(edge) {
    return findingsAt('edges/' + edge.from + '>' + edge.to);
  }

  function nodeIdOfPath(path) {
    const parts = String(path || '').split('/');
    return parts[0] === 'nodes' && parts.length > 1 ? parts[1] : '';
  }

  NS.state = S;
  NS.model = {
    nodes: nodes,
    edges: edges,
    nodeById: nodeById,
    itemById: itemById,
    schemaList: schemaList,
    limit: limit,
    viewOf: viewOf,
    readOnly: readOnly,
    kindOf: kindOf,
    isSideKind: isSideKind,
    load: load,
    unload: unload,
    docText: docText,
    remember: remember,
    changed: changed,
    undo: undo,
    redo: redo,
    addNode: addNode,
    addPartNode: addPartNode,
    removeNode: removeNode,
    addEdge: addEdge,
    removeEdge: removeEdge,
    moveNode: moveNode,
    setField: setField,
    detachPart: detachPart,
    findingsForNode: findingsForNode,
    findingsForEdge: findingsForEdge,
    nodeIdOfPath: nodeIdOfPath
  };
}
