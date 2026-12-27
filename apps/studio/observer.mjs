// SPDX-License-Identifier: AGPL-3.0-only
import { observeHydra } from '../../adapters/hydra/client.mjs';

// The same decoder and timeout policy serve both UIs. In the embedded browser,
// WebSocket traffic is forbidden by CSP. A typed, loopback-only native observer
// subscribes after authentication. No raw data can be written over this bridge.
export function desktopObserver(post) {
  let nextId = 0, current, stop;
  class Reader extends EventTarget {
    constructor(url) {
      super();
      const target = new URL(url);
      if (target.hostname !== '127.0.0.1' || target.pathname !== '/ws') throw Error('Invalid destination');
      this.port = Number(target.port || 80);
      this.id = ++nextId;
      this.readyState = 0;
      current = this;
      queueMicrotask(() => {
        if (this === current) {
          this.readyState = 1;
          this.dispatchEvent(new Event('open'));
        }
      });
    }
    send(line) {
      const item = JSON.parse(line);
      if (item.t === 'hello') post({ action: 'observe', id: this.id, port: this.port, code: item.code });
      else if (item.t !== 'meters' || item.on !== true) throw Error('Unsupported observer request');
    }
    close() {
      if (this === current) current = null;
      this.readyState = 3;
      post({ action: 'disconnect', id: this.id });
    }
  }
  function accept({ id, kind, data }) {
    if (!current || current.id !== id) return;
    if (kind === 'text' || kind === 'binary' || kind === 'invalid') {
      const value = kind === 'binary' ? Uint8Array.from(data).buffer : kind === 'invalid' ? '' : data;
      current.dispatchEvent(new MessageEvent('message', { data:value }));
    } else {
      current.dispatchEvent(new CloseEvent('close', { code:kind === 'changed' ? 4000 : 1006 }));
    }
  }
  let expire;
  function disconnect() {
    stop?.();
    stop = undefined;
    clearTimeout(expire);
  }
  function connect({ code, port, emit }) {
    disconnect();
    stop = observeHydra({ code, port, Socket:Reader, emit: event => {
      if (['link','snapshot','meters'].includes(event.type)) clearTimeout(expire);
      if (event.type === 'meters') expire = setTimeout(() => emit({ type:'meters', levels:null }), 1500);
      // The decoder mutates its bindings in place. Deliver stable snapshots to
      // the UI so updates to mute/solo can be compared against the old layout.
      emit(event.mix ? structuredClone(event) : event);
    } });
  }
  return { accept, disconnect, connect };
}
