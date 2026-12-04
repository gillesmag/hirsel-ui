// System notifications for a Hirsel UI page through the browser's Notification API: what a
// frame asks for (`notify_posts`, `notify_removes`, `notify_permission`, `window_activate`)
// is carried out here, and clicks and the permission go back as events.
//
// Left out: buttons and reply boxes. `new Notification` cannot show actions; those need a
// service worker's `showNotification`, which this host does not register.

// ui_core.notify.permission_of codes.
export const PERMISSION = { ALLOWED: 0, PROVISIONAL: 1, NOT_DETERMINED: 2, DENIED: 3, UNAVAILABLE: 4 };
// ui_host_web.protocol PERMISSION_* values of `frame.notify_permission`.
const QUESTION_NONE = 0;
const QUESTION_ASK = 2;

export function permissionCode(api) {
  if (!api) return PERMISSION.UNAVAILABLE;
  if (api.permission === 'granted') return PERMISSION.ALLOWED;
  if (api.permission === 'denied') return PERMISSION.DENIED;
  return PERMISSION.NOT_DETERMINED;
}

// `api` is the Notification constructor (absent where the browser has none), `pushEvent`
// queues an event for the next step, `focus` brings the page's window forward.
export function createNotifier({ api, pushEvent, focus }) {
  const live = new Map();
  let asking = null;

  // One question to the user at a time; whoever else needs the answer waits on the same one.
  // Some browsers only ask during a user gesture and resolve to 'default' otherwise.
  function ask() {
    if (!asking) {
      asking = new Promise((resolve) => {
        let settled = false;
        const done = () => { if (!settled) { settled = true; resolve(); } };
        try {
          // Older Safari takes a callback and returns nothing.
          const p = api.requestPermission(done);
          if (p && typeof p.then === 'function') p.then(done, done);
        } catch {
          done();
        }
      }).then(() => { asking = null; });
    }
    return asking;
  }

  function show(n) {
    let shown;
    try {
      shown = new api(n.title, { body: n.body, tag: n.id, silent: !n.sound, data: n.info });
    } catch {
      // Chrome on Android only allows notifications from a service worker.
      return;
    }
    live.set(n.id, shown);
    shown.onclick = () => {
      pushEvent({ tag: 'EvNotifyClick', values: [n.id, '', n.info] });
      focus();
    };
    shown.onclose = () => {
      if (live.get(n.id) === shown) live.delete(n.id);
    };
  }

  function post(n) {
    if (!api || api.permission === 'denied') return;
    if (api.permission === 'granted') {
      show(n);
      return;
    }
    // The first post asks, as it does on macOS.
    ask().then(() => { if (api.permission === 'granted') show(n); });
  }

  function remove(id) {
    const shown = live.get(id);
    if (!shown) return;
    live.delete(id);
    shown.close();
  }

  function answer(question) {
    const report = () => pushEvent({ tag: 'EvNotifyPermission', value: permissionCode(api) });
    if (question === QUESTION_ASK && api && api.permission === 'default') {
      ask().then(report);
    } else {
      report();
    }
  }

  return {
    apply(frame) {
      for (const n of frame.notify_posts) post(n);
      for (const id of frame.notify_removes) remove(id);
      if (frame.notify_permission !== QUESTION_NONE) answer(frame.notify_permission);
      if (frame.window_activate) focus();
    },
  };
}
