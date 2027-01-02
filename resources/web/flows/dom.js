// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

// S.A.K. Utility -- Workflows canvas: the DOM helpers every other file builds with.
//
// The page's CSP allows no inline script or style and its Trusted Types policy allows no HTML
// sink, so the canvas never parses markup: every element is made with createElement or
// createElementNS, every text is set with textContent, and every style goes through the CSSOM
// (classList and style.setProperty). This file is loaded first and makes the one namespace the
// others add to.
'use strict';

// One block: what this file declares stays its own (classic scripts share one global scope).
{
  const SVG_NS = 'http://www.w3.org/2000/svg';
  const NS = {};
  window.SakFlows = NS;

  function el(tag, className, text) {
    const node = document.createElement(tag);
    if (className) {
      node.className = className;
    }
    if (text !== undefined && text !== null) {
      node.textContent = String(text);
    }
    return node;
  }

  function svg(tag, attributes) {
    const node = document.createElementNS(SVG_NS, tag);
    Object.keys(attributes || {}).forEach(function (key) {
      node.setAttribute(key, String(attributes[key]));
    });
    return node;
  }

  function clear(node) {
    while (node.firstChild) {
      node.removeChild(node.firstChild);
    }
  }

  function px(node, property, value) {
    node.style.setProperty(property, String(value) + 'px');
  }

  // A color S.A.K. sent, as a custom property on the root element that flows.css reads. Only
  // "#rrggbb" is taken; anything else is ignored, and the sheet keeps its own fallback.
  const HEX_COLOUR = /^#[0-9a-fA-F]{6}$/;
  function rootColour(property, value) {
    if (typeof value === 'string' && HEX_COLOUR.test(value)) {
      document.documentElement.style.setProperty(property, value);
    }
  }

  function button(label, title, onClick, className) {
    const node = el('button', className || 'btn', label);
    node.type = 'button';
    if (title) {
      node.title = title;
    }
    node.addEventListener('click', onClick);
    return node;
  }

  // A list in the box that draws its arrow, the one every list in S.A.K. has (flows.css): the
  // browser's own was another shape (screen check, 2027-01-01).
  function selectBox(list) {
    const box = el('span', 'select-box');
    box.append(list);
    return box;
  }

  function labelled(labelText, control) {
    const wrap = el('label', 'field');
    wrap.append(el('span', 'field-label', labelText),
      control.tagName === 'SELECT' ? selectBox(control) : control);
    return wrap;
  }

  // A one-line text box that commits on change (Enter or leaving the box), not per key, so one
  // edit is one undo step and one check.
  function textInput(value, maxLength, onCommit) {
    const input = el('input', 'control');
    input.type = 'text';
    input.value = value || '';
    if (maxLength) {
      input.maxLength = maxLength;
    }
    input.addEventListener('change', function () { onCommit(input.value); });
    return input;
  }

  function textArea(value, maxLength, rows, onCommit) {
    const area = el('textarea', 'control');
    area.value = value || '';
    area.rows = rows;
    if (maxLength) {
      area.maxLength = maxLength;
    }
    area.addEventListener('change', function () { onCommit(area.value); });
    return area;
  }

  function numberInput(value, onCommit) {
    const input = el('input', 'control control-number');
    input.type = 'number';
    input.value = value === undefined || value === null ? '' : String(value);
    input.addEventListener('change', function () { onCommit(input.value); });
    return input;
  }

  // options: strings, or {value, label} objects.
  function select(options, value, onCommit) {
    const box = el('select', 'control');
    options.forEach(function (option) {
      const item = el('option');
      item.value = typeof option === 'string' ? option : option.value;
      item.textContent = typeof option === 'string' ? option : option.label;
      box.append(item);
    });
    box.value = value || '';
    box.addEventListener('change', function () { onCommit(box.value); });
    return box;
  }

  function checkbox(checked, onCommit) {
    const box = el('input', 'check');
    box.type = 'checkbox';
    box.checked = Boolean(checked);
    box.addEventListener('change', function () { onCommit(box.checked); });
    return box;
  }

  // Every control below container read-only (a built-in workflow). A text keeps its normal color,
  // and can be scrolled, selected and copied: disabled, it was too faint to read.
  function setReadOnly(container, readOnly) {
    container.querySelectorAll('input, select, textarea, .btn-edit').forEach(function (control) {
      if (control.matches('textarea, input:not([type="checkbox"])')) {
        control.readOnly = readOnly;
      } else {
        control.disabled = readOnly;
      }
    });
  }

  // "1 error", "3 errors".
  NS.counted = function (count, noun) {
    return count + ' ' + noun + (count === 1 ? '' : 's');
  };

  // A name from the schema as a person reads it: "system_change" is "system change", as the
  // library's outline says it.
  NS.words = function (name) {
    return String(name || '').replace(/_/g, ' ');
  };

  // Those names as a list to choose from.
  NS.wordOptions = function (names) {
    return names.map(function (name) { return { value: name, label: NS.words(name) }; });
  };

  NS.dom = {
    el: el,
    svg: svg,
    clear: clear,
    px: px,
    rootColour: rootColour,
    button: button,
    labelled: labelled,
    textInput: textInput,
    textArea: textArea,
    numberInput: numberInput,
    select: select,
    selectBox: selectBox,
    checkbox: checkbox,
    setReadOnly: setReadOnly
  };
}
