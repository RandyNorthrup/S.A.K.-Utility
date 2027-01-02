// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

// S.A.K. Utility -- Workflows canvas: the board. Steps are boxes on a world that pans and zooms;
// connections are SVG paths between them. Drag a box to move it, drag from its port (the dot
// at its foot) onto another box to connect them, drag the background to pan, and use the wheel
// to zoom. A built-in workflow can be looked at, never moved or connected.
'use strict';

// One block: what this file declares stays its own (classic scripts share one global scope).
{
  const NS = window.SakFlows;
  const dom = NS.dom;
  const S = NS.state;
  const model = NS.model;

  const ZOOM_MIN = 0.3;
  const ZOOM_MAX = 2;
  const ZOOM_STEP = 1.1;
  const FIT_MARGIN = 40;
  const START_OFFSET = 40;
  const CURVE = 40;
  const DRAG_THRESHOLD = 3;
  const COMMAND_PREVIEW = 60;

  const cam = { x: START_OFFSET, y: START_OFFSET, z: 1 };
  const boxes = new Map();
  let board = null;
  let world = null;
  let wires = null;
  let layer = null;
  let gesture = null;

  function init(container) {
    board = container;
    world = dom.el('div', 'world');
    wires = dom.svg('svg', { class: 'wires', width: 1, height: 1 });
    layer = dom.el('div', 'nodes');
    world.append(wires, layer);
    board.append(world);
    board.addEventListener('pointerdown', onPointerDown);
    board.addEventListener('wheel', onWheel, { passive: false });
    window.addEventListener('pointermove', onPointerMove);
    window.addEventListener('pointerup', onPointerUp);
    applyCamera();
  }

  function applyCamera() {
    world.style.setProperty('transform',
      'translate(' + cam.x + 'px, ' + cam.y + 'px) scale(' + cam.z + ')');
  }

  // -- Boxes -------------------------------------------------------------------------------

  function commandPreview(view) {
    const action = view.action;
    if (!action || !action.args) {
      return '';
    }
    const text = String(action.args.command || action.args.id || action.tool || '');
    const line = text.split('\n')[0];
    return line.length > COMMAND_PREVIEW ? line.slice(0, COMMAND_PREVIEW) + '...' : line;
  }

  function findingBadge(node) {
    const found = model.findingsForNode(node.id);
    if (found.length === 0) {
      return null;
    }
    const errors = found.filter(function (f) { return f.level === 'error'; }).length;
    if (errors > 0) {
      return dom.el('span', 'badge badge-error', NS.counted(errors, 'error'));
    }
    return dom.el('span', 'badge badge-warning', NS.counted(found.length, 'warning'));
  }

  function boxHead(node, view) {
    const head = dom.el('div', 'node-head');
    head.append(dom.el('span', 'node-kind', node.part ? 'part: ' + view.kind : view.kind || 'step'));
    if (view.risk) {
      head.append(dom.el('span', 'node-risk', NS.words(view.risk)));
    }
    const badge = findingBadge(node);
    if (badge) {
      head.append(badge);
    }
    return head;
  }

  function nodeBox(node) {
    const view = model.viewOf(node);
    const box = dom.el('div', 'node kind-' + (view.kind || 'step'));
    box.dataset.id = node.id;
    box.tabIndex = 0;
    dom.px(box, 'left', node.x || 0);
    dom.px(box, 'top', node.y || 0);
    box.append(boxHead(node, view), dom.el('div', 'node-title', view.title || '(untitled)'));
    if (view.sub) {
      box.append(dom.el('div', 'node-sub', view.sub));
    }
    const command = commandPreview(view);
    if (command) {
      box.append(dom.el('div', 'node-command', command));
    }
    if (!model.readOnly()) {
      box.append(dom.el('div', 'port', ''));
    }
    markBox(box, node);
    return box;
  }

  function markBox(box, node) {
    const found = model.findingsForNode(node.id);
    box.classList.toggle('sel', Boolean(S.sel && S.sel.node === node.id));
    box.classList.toggle('has-error', found.some(function (f) { return f.level === 'error'; }));
    box.classList.toggle('has-warning', found.length > 0);
  }

  function render() {
    dom.clear(layer);
    boxes.clear();
    model.nodes().forEach(function (node) {
      const box = nodeBox(node);
      layer.append(box);
      boxes.set(node.id, box);
    });
    drawWires();
  }

  function refreshSelection() {
    model.nodes().forEach(function (node) {
      const box = boxes.get(node.id);
      if (box) {
        markBox(box, node);
      }
    });
    drawWires();
  }

  // -- Connections -------------------------------------------------------------------------

  function anchors(a, b, attach) {
    if (attach) {
      return [a.offsetLeft + a.offsetWidth, a.offsetTop + a.offsetHeight / 2,
        b.offsetLeft, b.offsetTop + b.offsetHeight / 2];
    }
    return [a.offsetLeft + a.offsetWidth / 2, a.offsetTop + a.offsetHeight,
      b.offsetLeft + b.offsetWidth / 2, b.offsetTop];
  }

  function wirePath(points, attach) {
    const sx = points[0];
    const sy = points[1];
    const tx = points[2];
    const ty = points[3];
    if (attach) {
      return 'M' + sx + ' ' + sy + ' C' + (sx + CURVE) + ' ' + sy + ' ' + (tx - CURVE) + ' ' +
        ty + ' ' + tx + ' ' + ty;
    }
    return 'M' + sx + ' ' + sy + ' C' + sx + ' ' + (sy + CURVE) + ' ' + tx + ' ' + (ty - CURVE) +
      ' ' + tx + ' ' + ty;
  }

  function wireClass(edge, index) {
    const selected = S.sel && S.sel.edge === index;
    const found = model.findingsForEdge(edge).length > 0;
    return 'wire wire-' + (edge.type || 'flow') + (selected ? ' sel' : '') +
      (found ? ' has-finding' : '');
  }

  function wireGroup(edge, index) {
    const a = boxes.get(edge.from);
    const b = boxes.get(edge.to);
    if (!a || !b) {
      return null;
    }
    const attach = edge.type === 'attach';
    const points = anchors(a, b, attach);
    const path = wirePath(points, attach);
    const group = dom.svg('g', {});
    group.append(dom.svg('path', { d: path, class: 'wire-hit', 'data-index': index }),
      dom.svg('path', { d: path, class: wireClass(edge, index) }));
    if (edge.label) {
      const label = dom.svg('text', { x: (points[0] + points[2]) / 2, y: (points[1] + points[3]) / 2,
        class: 'wire-label' });
      label.textContent = edge.label;
      group.append(label);
    }
    return group;
  }

  // The SVG covers the whole world a step may stand in (the schema's coordinate limit each way),
  // so a connection anywhere can be clicked: SVG content outside its element is not hit-tested.
  function drawWires() {
    const extent = model.limit('coord');
    wires.setAttribute('width', String(2 * extent));
    wires.setAttribute('height', String(2 * extent));
    dom.px(wires, 'left', -extent);
    dom.px(wires, 'top', -extent);
    dom.clear(wires);
    const shifted = dom.svg('g', { transform: 'translate(' + extent + ' ' + extent + ')' });
    model.edges().forEach(function (edge, index) {
      const group = wireGroup(edge, index);
      if (group) {
        shifted.append(group);
      }
    });
    if (gesture && gesture.temp) {
      shifted.append(gesture.temp);
    }
    wires.append(shifted);
  }

  // -- Gestures ----------------------------------------------------------------------------

  function toWorld(clientX, clientY) {
    const rect = board.getBoundingClientRect();
    return [(clientX - rect.left - cam.x) / cam.z, (clientY - rect.top - cam.y) / cam.z];
  }

  function startDrag(event, id) {
    const node = model.nodeById(id);
    gesture = { kind: 'drag', id: id, x0: event.clientX, y0: event.clientY,
      nx: node.x || 0, ny: node.y || 0, moved: false };
  }

  function startConnect(event, id) {
    const temp = dom.svg('path', { class: 'wire wire-temp', d: '' });
    gesture = { kind: 'connect', id: id, temp: temp, moved: true };
    moveConnect(event);
  }

  function startPan(event) {
    gesture = { kind: 'pan', x0: event.clientX, y0: event.clientY, cx: cam.x, cy: cam.y,
      moved: false };
  }

  function onPointerDown(event) {
    if (event.button !== 0 || !S.doc) {
      return;
    }
    const target = event.target;
    const box = target.closest('.node');
    if (target.closest('.port') && box) {
      startConnect(event, box.dataset.id);
    } else if (box) {
      startDrag(event, box.dataset.id);
    } else if (target.closest('.wire-hit')) {
      NS.select({ edge: Number(target.getAttribute('data-index')) });
    } else {
      startPan(event);
    }
    event.preventDefault();
  }

  function farEnough(event) {
    return Math.abs(event.clientX - gesture.x0) > DRAG_THRESHOLD ||
      Math.abs(event.clientY - gesture.y0) > DRAG_THRESHOLD;
  }

  function moveDrag(event) {
    if (model.readOnly() || (!gesture.moved && !farEnough(event))) {
      return;
    }
    if (!gesture.moved) {
      model.remember();
      gesture.moved = true;
    }
    const x = gesture.nx + (event.clientX - gesture.x0) / cam.z;
    const y = gesture.ny + (event.clientY - gesture.y0) / cam.z;
    model.moveNode(gesture.id, x, y);
    const node = model.nodeById(gesture.id);
    const box = boxes.get(gesture.id);
    dom.px(box, 'left', node.x);
    dom.px(box, 'top', node.y);
    drawWires();
  }

  function moveConnect(event) {
    const box = boxes.get(gesture.id);
    const sx = box.offsetLeft + box.offsetWidth / 2;
    const sy = box.offsetTop + box.offsetHeight;
    const point = toWorld(event.clientX, event.clientY);
    gesture.temp.setAttribute('d', wirePath([sx, sy, point[0], point[1]], false));
    drawWires();
  }

  function movePan(event) {
    gesture.moved = gesture.moved || farEnough(event);
    cam.x = gesture.cx + event.clientX - gesture.x0;
    cam.y = gesture.cy + event.clientY - gesture.y0;
    applyCamera();
  }

  function onPointerMove(event) {
    if (!gesture) {
      return;
    }
    const handlers = { drag: moveDrag, connect: moveConnect, pan: movePan };
    handlers[gesture.kind](event);
  }

  function endConnect(event) {
    const under = document.elementFromPoint(event.clientX, event.clientY);
    const box = under ? under.closest('.node') : null;
    if (box && model.addEdge(gesture.id, box.dataset.id)) {
      render();
    }
  }

  function onPointerUp(event) {
    if (!gesture) {
      return;
    }
    const done = gesture;
    if (done.kind === 'connect') {
      endConnect(event);
    } else if (done.kind === 'drag' && done.moved) {
      model.changed();
    } else if (done.kind === 'drag') {
      NS.select({ node: done.id });
    } else if (!done.moved) {
      NS.select(null);
    }
    gesture = null;
    drawWires();
  }

  function zoomAt(clientX, clientY, factor) {
    const before = toWorld(clientX, clientY);
    cam.z = Math.max(ZOOM_MIN, Math.min(ZOOM_MAX, cam.z * factor));
    const rect = board.getBoundingClientRect();
    cam.x = clientX - rect.left - before[0] * cam.z;
    cam.y = clientY - rect.top - before[1] * cam.z;
    applyCamera();
  }

  function onWheel(event) {
    event.preventDefault();
    zoomAt(event.clientX, event.clientY, event.deltaY < 0 ? ZOOM_STEP : 1 / ZOOM_STEP);
  }

  function zoomBy(factor) {
    const rect = board.getBoundingClientRect();
    zoomAt(rect.left + rect.width / 2, rect.top + rect.height / 2, factor);
  }

  // -- Framing -----------------------------------------------------------------------------

  function bounds() {
    const box = { x0: Infinity, y0: Infinity, x1: -Infinity, y1: -Infinity };
    boxes.forEach(function (element) {
      box.x0 = Math.min(box.x0, element.offsetLeft);
      box.y0 = Math.min(box.y0, element.offsetTop);
      box.x1 = Math.max(box.x1, element.offsetLeft + element.offsetWidth);
      box.y1 = Math.max(box.y1, element.offsetTop + element.offsetHeight);
    });
    return box;
  }

  function fit() {
    if (boxes.size === 0) {
      cam.x = START_OFFSET;
      cam.y = START_OFFSET;
      cam.z = 1;
      applyCamera();
      return;
    }
    const box = bounds();
    const rect = board.getBoundingClientRect();
    const width = box.x1 - box.x0 + 2 * FIT_MARGIN;
    const height = box.y1 - box.y0 + 2 * FIT_MARGIN;
    cam.z = Math.max(ZOOM_MIN, Math.min(1, rect.width / width, rect.height / height));
    cam.x = (rect.width - (box.x1 - box.x0) * cam.z) / 2 - box.x0 * cam.z;
    cam.y = FIT_MARGIN - box.y0 * cam.z;
    applyCamera();
  }

  function viewCenter() {
    const rect = board.getBoundingClientRect();
    return toWorld(rect.left + rect.width / 2, rect.top + rect.height / 3);
  }

  function focusNode(id) {
    const box = boxes.get(id);
    if (box) {
      box.focus();
    }
  }

  NS.board = {
    init: init,
    render: render,
    refreshSelection: refreshSelection,
    fit: fit,
    zoomBy: zoomBy,
    viewCenter: viewCenter,
    focusNode: focusNode
  };
}
