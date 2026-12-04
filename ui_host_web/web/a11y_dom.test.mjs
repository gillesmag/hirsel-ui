// Run: node --test ui_host_web/web/a11y_dom.test.mjs
import test from 'node:test';
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import { fileURLToPath } from 'node:url';

// The module is plain browser ESM in a .js file; load it as a module whatever Node's default.
const src = readFileSync(fileURLToPath(new URL('./a11y_dom.js', import.meta.url)), 'utf8');
const { A11Y_WORDS, FLAG, ROLE, ARIA_ROLES, decodeA11yNodes, a11yAttributes, syncA11yDom } =
  await import(`data:text/javascript;base64,${Buffer.from(src).toString('base64')}`);

class FakeElement {
  constructor() {
    this.attrs = new Map();
    this.children = [];
    this.parent = null;
    this.style = {};
    this.listeners = {};
    this.text = '';
    this.id = '';
  }
  getAttribute(n) { return this.attrs.has(n) ? this.attrs.get(n) : null; }
  setAttribute(n, v) { this.attrs.set(n, String(v)); }
  removeAttribute(n) { this.attrs.delete(n); }
  addEventListener(t, f) { this.listeners[t] = f; }
  get textContent() { return this.text; }
  set textContent(v) { this.text = v; this.children.forEach((c) => { c.parent = null; }); this.children = []; }
  remove() {
    if (!this.parent) return;
    this.parent.children.splice(this.parent.children.indexOf(this), 1);
    this.parent = null;
  }
  insertBefore(el, ref) {
    el.remove();
    const at = ref ? this.children.indexOf(ref) : this.children.length;
    this.children.splice(at, 0, el);
    el.parent = this;
  }
}
const doc = { createElement: () => new FakeElement() };

// Builds the wire from [{id, role, flags, rect, label, value, kids, now, min, max, level, pos, count}].
function wire(list, focused = 0xffffffff) {
  const words = new Uint32Array(list.length * A11Y_WORDS);
  const f = new Float32Array(words.buffer);
  const enc = new TextEncoder();
  const parts = [];
  let off = 0;
  const put = (s) => { const b = enc.encode(s || ''); parts.push(b); const at = off; off += b.length; return [at, b.length]; };
  list.forEach((n, i) => {
    const b = i * A11Y_WORDS;
    const [x, y, w, h] = n.rect || [0, 0, 10, 10];
    words[b] = n.id; words[b + 1] = n.role; words[b + 2] = n.flags || 0;
    f[b + 3] = x; f[b + 4] = y; f[b + 5] = w; f[b + 6] = h;
    [words[b + 7], words[b + 8]] = put(n.label);
    [words[b + 9], words[b + 10]] = put(n.value);
    words[b + 11] = n.kids || 0;
    f[b + 12] = n.now || 0; f[b + 13] = n.min || 0; f[b + 14] = n.max || 0;
    words[b + 15] = n.level || 0; words[b + 16] = n.pos || 0; words[b + 17] = n.count || 0;
  });
  const utf8 = new Uint8Array(off);
  let at = 0;
  for (const p of parts) { utf8.set(p, at); at += p.length; }
  return { a11y_dirty: true, a11y_focused_id: focused, a11y_nodes_le: new Uint8Array(words.buffer), a11y_utf8: utf8 };
}

test('every role number has an ARIA role', () => {
  assert.equal(ARIA_ROLES.length, 41);
  assert.equal(ARIA_ROLES[ROLE.SWITCH], 'switch');
  assert.equal(ARIA_ROLES[ROLE.MENU_ITEM_RADIO], 'menuitemradio');
  assert.equal(ARIA_ROLES[ROLE.LINK], 'link');
  assert.equal(ARIA_ROLES[ROLE.LABEL], null);
});

test('flags, ranges and positions become ARIA attributes', () => {
  const frame = wire([
    { id: 1, role: ROLE.WINDOW, kids: 5 },
    { id: 2, role: ROLE.CHECKBOX, label: 'All', flags: FLAG.CHECKABLE | FLAG.MIXED },
    { id: 3, role: ROLE.SLIDER, label: 'Volume', value: 'loud', flags: FLAG.RANGE | FLAG.VERTICAL, now: 3, min: 0, max: 10 },
    { id: 4, role: ROLE.TREE_ITEM, label: 'src', flags: FLAG.EXPANDABLE | FLAG.SELECTABLE | FLAG.SELECTED, level: 2, pos: 4, count: 90 },
    { id: 5, role: ROLE.TABLE, label: 'Runs', kids: 1 },
    { id: 6, role: ROLE.ROW, pos: 7, count: 500, kids: 1 },
    { id: 7, role: ROLE.CELL, label: 'ok', pos: 2, count: 4 },
    { id: 8, role: ROLE.COMBO_BOX, label: 'Theme', value: 'Dark', flags: FLAG.POPUP | FLAG.EXPANDABLE | FLAG.DISABLED },
  ]);
  const nodes = decodeA11yNodes(frame.a11y_nodes_le, frame.a11y_utf8);
  assert.deepEqual(nodes[0].children, [1, 2, 3, 4, 7]);
  assert.equal(nodes[6].parent, 5);
  const { attrs, texts } = a11yAttributes(nodes);
  assert.equal(attrs[1]['aria-checked'], 'mixed');
  assert.deepEqual(
    [attrs[2]['aria-valuenow'], attrs[2]['aria-valuemax'], attrs[2]['aria-valuetext'], attrs[2]['aria-orientation']],
    ['3', '10', 'loud', 'vertical'],
  );
  assert.deepEqual(
    [attrs[3]['aria-expanded'], attrs[3]['aria-selected'], attrs[3]['aria-level'], attrs[3]['aria-posinset'], attrs[3]['aria-setsize']],
    ['false', 'true', '2', '4', '90'],
  );
  assert.equal(attrs[4].role, 'grid');
  assert.deepEqual([attrs[4]['aria-rowcount'], attrs[4]['aria-colcount']], ['500', '4']);
  assert.equal(attrs[5]['aria-rowindex'], '7');
  assert.equal(attrs[6]['aria-colindex'], '2');
  assert.equal(attrs[6]['aria-posinset'], undefined);
  assert.deepEqual([attrs[7]['aria-haspopup'], attrs[7]['aria-disabled'], texts[7]], ['listbox', 'true', 'Dark']);
});

test('the mirror nests, keeps elements across updates and follows focus', () => {
  const root = new FakeElement();
  const canvas = new FakeElement();
  const clicks = [];
  const first = wire([
    { id: 1, role: ROLE.WINDOW, kids: 2, rect: [0, 0, 400, 300] },
    { id: 10, role: ROLE.TAB_LIST, label: 'Pages', kids: 2, rect: [20, 30, 200, 24] },
    { id: 11, role: ROLE.TAB, label: 'One', flags: FLAG.SELECTABLE | FLAG.SELECTED | FLAG.CLICKABLE, rect: [20, 30, 100, 24] },
    { id: 12, role: ROLE.TAB, label: 'Two', flags: FLAG.SELECTABLE | FLAG.CLICKABLE, rect: [120, 30, 100, 24] },
    { id: 20, role: ROLE.LABEL, label: 'Hello', rect: [20, 80, 60, 16] },
  ], 11);
  syncA11yDom(root, first, (x, y) => clicks.push([x, y]), [canvas], doc);
  const win = root.children[0];
  const list = win.children[0];
  const [one, two] = list.children;
  assert.equal(root.children.length, 1);
  assert.equal(list.getAttribute('role'), 'tablist');
  assert.equal(one.getAttribute('aria-selected'), 'true');
  assert.equal(two.style.left, '100px'); // relative to the tab list
  assert.equal(win.children[1].textContent, 'Hello');
  assert.equal(win.children[1].getAttribute('role'), null);
  assert.equal(canvas.getAttribute('aria-owns'), root.id);
  assert.equal(canvas.getAttribute('aria-activedescendant'), one.id);

  // A press from assistive technology is a click at the node's centre.
  two.listeners.click({ preventDefault() {}, stopPropagation() {} });
  assert.deepEqual(clicks, [[170, 42]]);

  // Selection moves, a tab goes away, the label is no longer clickable: same elements, updated.
  const second = wire([
    { id: 1, role: ROLE.WINDOW, kids: 2, rect: [0, 0, 400, 300] },
    { id: 10, role: ROLE.TAB_LIST, label: 'Pages', kids: 1, rect: [20, 30, 200, 24] },
    { id: 12, role: ROLE.TAB, label: 'Two', flags: FLAG.SELECTABLE | FLAG.SELECTED, rect: [20, 30, 100, 24] },
    { id: 20, role: ROLE.LABEL, label: 'Bye', rect: [20, 80, 60, 16] },
  ]);
  syncA11yDom(root, second, (x, y) => clicks.push([x, y]), [canvas], doc);
  assert.equal(root.children[0], win);
  assert.deepEqual(win.children[0].children, [two]);
  assert.equal(two.getAttribute('aria-selected'), 'true');
  assert.equal(win.children[1].textContent, 'Bye');
  assert.equal(canvas.getAttribute('aria-activedescendant'), null);
  two.listeners.click({ preventDefault() {}, stopPropagation() {} });
  assert.equal(clicks.length, 1);

  // A clean frame changes nothing.
  syncA11yDom(root, { a11y_dirty: false }, () => {}, [canvas], doc);
  assert.equal(root.children[0], win);
});
