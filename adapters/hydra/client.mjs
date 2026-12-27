// SPDX-License-Identifier: AGPL-3.0-only
import { snapshot, update, meters, status } from './protocol.mjs';
import { compareFeeds } from '../../packages/routes/mix.mjs';

export function validatePort(port) {
  if (!Number.isInteger(port) || port < 1 || port > 65535) throw Error('Expected a TCP port from 1 to 65535');
  return port;
}

// One observer, no command channel. A transport is usable only after auth + a new snapshot.
// No server-controlled text or access code is echoed in diagnostics.
export function observeHydra({ code, port = 6981, emit, Socket = WebSocket, timeout = 5000, delay = 500 }) {
  const url = 'ws://127.0.0.1:' + validatePort(port) + '/ws';
  if (typeof code !== 'string' || !/^[a-z0-9]{4}[- ]?[a-z0-9]{4}$/i.test(code)) {
    throw Error('Expected the 8-character Hydra access code');
  }
  let active, timer, attempts = 0, stopped = false, generation = 0;

  function cancel() {
    clearTimeout(timer);
    const old = active;
    active = undefined;
    if (old && old.readyState < 2) old.close();
  }

  function fail(why, retry) {
    cancel();
    if (!retry) stopped = true;
    emit({ type: 'link', phase: retry ? 'retrying' : 'failed', why });
    if (retry && !stopped) timer = setTimeout(connect, Math.min(10000, delay * 2 ** Math.min(attempts++, 5)));
  }

  function connect() {
    if (stopped) return;
    emit({ type: 'link', phase: 'connecting' });
    let authenticated = false, state, lastFeeds;
    let socket;
    try {
      socket = active = new Socket(url);
    } catch {
      fail('unavailable', true);
      return;
    }
    socket.binaryType = 'arraybuffer';
    const on = (name, cb) => socket.addEventListener(name, event => {
      if (active === socket && !stopped) cb(event);
    });
    const arm = () => {
      clearTimeout(timer);
      timer = setTimeout(() => fail('timeout', true), timeout);
    };
    arm();
    on('open', () => socket.send(JSON.stringify({ t: 'hello', code })));
    on('error', () => fail('unavailable', true));
    on('close', e => e.code === 4000 ? fail('changed', false) : fail('closed', true));
    on('message', ({ data }) => {
      try {
        if (typeof data !== 'string') {
          if (!state) throw Error();
          const levels = meters(state, new Uint8Array(data));
          if (levels) emit({ type: 'meters', levels });
          return;
        }
        if (data.length > 4 * 1024 * 1024) throw Error();
        const msg = JSON.parse(data);
        if (!authenticated) {
          if (msg.t !== 'auth') throw Error();
          if (msg.ok !== true) {
            const why = ['blocked', 'full'].includes(msg.why) ? msg.why : 'code';
            fail(why, false);
            return;
          }
          authenticated = true;
          socket.send(JSON.stringify({ t: 'meters', on: true }));
          return;
        }
        if (msg.t === 'state') {
          const fresh = !state;
          state = snapshot(msg);
          const feeds = compareFeeds(state.mix, lastFeeds);
          lastFeeds = feeds.current;
          state.mix.changedFeeds = feeds.changed;
          if (fresh) {
            generation++;
            attempts = 0;
            arm();
          }
          emit({ type: 'snapshot', mix: state.mix, generation });
        } else if (msg.t === 'p') {
          if (!state) throw Error();
          if (update(state, msg.d)) emit({ type: 'mix', mix: state.mix, generation });
        } else if (msg.t === 's' && state) {
          const info = status(msg);
          arm(); // Require regular status, even if the meter stream keeps flowing.
          emit({ type: 'status', info });
        }
        // Ignore dashboards, media, plugin metadata, credentials and future extensions.
      } catch {
        fail('protocol', false);
      }
    });
  }
  connect();
  return () => { stopped = true; cancel(); };
}
