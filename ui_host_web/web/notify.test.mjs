// Run: node --test ui_host_web/web/notify.test.mjs
import test from 'node:test';
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import { fileURLToPath } from 'node:url';

// The module is plain browser ESM in a .js file; load it as a module whatever Node's default.
const src = readFileSync(fileURLToPath(new URL('./notify.js', import.meta.url)), 'utf8');
const { PERMISSION, permissionCode, createNotifier } =
  await import(`data:text/javascript;base64,${Buffer.from(src).toString('base64')}`);

// A stand-in for the browser's Notification: `permission` and what `requestPermission`
// resolves to are set by the test.
function fakeApi(permission, afterAsk = permission) {
  class Fake {
    static permission = permission;
    static shown = [];
    static asked = 0;
    static requestPermission() {
      Fake.asked += 1;
      // The answer lands later, as the user's does.
      return Promise.resolve().then(() => { Fake.permission = afterAsk; return afterAsk; });
    }
    constructor(title, options) {
      this.title = title;
      this.options = options;
      this.closed = false;
      Fake.shown.push(this);
    }
    close() { this.closed = true; if (this.onclose) this.onclose(); }
  }
  return Fake;
}

function harness(api) {
  const events = [];
  let focused = 0;
  const notifier = createNotifier({ api, pushEvent: (ev) => events.push(ev), focus: () => { focused += 1; } });
  return { notifier, events, focused: () => focused };
}

const frame = (over) => ({ notify_posts: [], notify_removes: [], notify_permission: 0, window_activate: false, ...over });
const note = (id, sound = false) => ({ id, title: `Title ${id}`, body: 'Body', sound, info: [{ key: 'session', value: 'ses_1' }] });
const settle = () => new Promise((resolve) => setTimeout(resolve, 0));

test('a granted page shows a post, reports its click and closes it on remove', () => {
  const api = fakeApi('granted');
  const h = harness(api);
  h.notifier.apply(frame({ notify_posts: [note('a'), note('b', true)] }));
  assert.equal(api.shown.length, 2);
  assert.equal(api.shown[0].title, 'Title a');
  assert.deepEqual(api.shown[0].options, { body: 'Body', tag: 'a', silent: true, data: [{ key: 'session', value: 'ses_1' }] });
  assert.equal(api.shown[1].options.silent, false);

  api.shown[0].onclick();
  assert.deepEqual(h.events, [{ tag: 'EvNotifyClick', values: ['a', '', [{ key: 'session', value: 'ses_1' }]] }]);
  assert.equal(h.focused(), 1);

  h.notifier.apply(frame({ notify_removes: ['b', 'never-posted'] }));
  assert.equal(api.shown[1].closed, true);
  assert.equal(api.shown[0].closed, false);
});

test('the first post asks once and shows what was posted when the user allows it', async () => {
  const api = fakeApi('default', 'granted');
  const h = harness(api);
  h.notifier.apply(frame({ notify_posts: [note('a'), note('b')] }));
  assert.equal(api.shown.length, 0);
  await settle();
  assert.equal(api.asked, 1);
  assert.deepEqual(api.shown.map((n) => n.options.tag), ['a', 'b']);
});

test('a denied page and a browser without the API drop posts', async () => {
  const denied = fakeApi('denied');
  harness(denied).notifier.apply(frame({ notify_posts: [note('a')] }));
  const refused = fakeApi('default', 'denied');
  harness(refused).notifier.apply(frame({ notify_posts: [note('a')] }));
  const none = harness(undefined);
  none.notifier.apply(frame({ notify_posts: [note('a')], notify_removes: ['a'], notify_permission: 2 }));
  await settle();
  assert.equal(denied.shown.length, 0);
  assert.equal(denied.asked, 0);
  assert.equal(refused.shown.length, 0);
  assert.deepEqual(none.events, [{ tag: 'EvNotifyPermission', value: PERMISSION.UNAVAILABLE }]);
});

test('the permission question reports, and with ask puts it to the user first', async () => {
  assert.equal(permissionCode(fakeApi('granted')), PERMISSION.ALLOWED);
  assert.equal(permissionCode(fakeApi('denied')), PERMISSION.DENIED);
  assert.equal(permissionCode(fakeApi('default')), PERMISSION.NOT_DETERMINED);

  const api = fakeApi('default', 'granted');
  const h = harness(api);
  h.notifier.apply(frame({ notify_permission: 1 }));
  assert.equal(api.asked, 0);
  assert.deepEqual(h.events, [{ tag: 'EvNotifyPermission', value: PERMISSION.NOT_DETERMINED }]);

  h.notifier.apply(frame({ notify_permission: 2 }));
  await settle();
  assert.equal(api.asked, 1);
  assert.deepEqual(h.events[1], { tag: 'EvNotifyPermission', value: PERMISSION.ALLOWED });

  // Already decided: no second question.
  h.notifier.apply(frame({ notify_permission: 2 }));
  assert.equal(api.asked, 1);
  assert.equal(h.events.length, 3);
});

test('activate focuses the window', () => {
  const h = harness(fakeApi('granted'));
  h.notifier.apply(frame({ window_activate: true }));
  assert.equal(h.focused(), 1);
});
