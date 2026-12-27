// SPDX-License-Identifier: AGPL-3.0-only
import { test } from 'node:test';
import assert from 'node:assert/strict';
import { snapshot, status, update, meters } from '../adapters/hydra/protocol.mjs';
import { observeHydra } from '../adapters/hydra/client.mjs';
import { warnings } from '../packages/routes/mix.mjs';
import { engineInfo, meterFrame, wire } from './fixtures.mjs';

test('A snapshot maps sparse slot identities, current scene, labels and dB only', () => {
  const data = wire();
  data.params['in2.fx.private'] = { k: 'c', v: 'ignored' };
  const { mix, order } = snapshot(data);
  assert.deepEqual(order, ['in5', 'in2', 'bus.B1', 'bus.A1']);
  assert.equal(mix.inputs[0].gain, 0);
  assert.equal(mix.buses[0].label, 'V1');
  assert.equal(mix.buses[1].label, 'H1');
  assert.equal(mix.scene, 'Lab');
  assert.doesNotMatch(JSON.stringify(mix), /Not for display|Unused private name|ignored|apk|fx.private/);
});

test('An invalid snapshot cannot silently identify a different channel', () => {
  for (const modify of [
    d => { d.inputs[0].id = 'in2'; },
    d => { d.buses[0].code = 'A1'; },
    d => { d.buses[0].label = 'H1'; },
    d => { d.inputs.push(d.inputs[0]); },
    d => { d.buses.push(d.buses[0]); },
    d => { d.inputs[0].src = {}; },
    d => { delete d.params['in2.solo']; },
    d => { d.params['in2.mute'].n = 0.8; },
    d => { d.params['in5.send.A1'].n = Infinity; },
    d => { d.scene = 80; }
  ]) {
    const frame = wire();
    modify(frame);
    assert.throws(() => snapshot(frame), /Incompatible/);
  }
});

test('A bad delta leaves the entire previous mix intact', () => {
  const state = snapshot(wire());
  const initial = structuredClone(state.mix);
  assert.throws(() => update(state, { 'in2.mute': [1, 'On'], 'in2.pan': [1.01, 'oops'] }));
  assert.deepEqual(state.mix, initial);
  assert.equal(update(state, { 'in15.mute': [1, 'On'], 'constructor': ['ignored'] }), false);
  assert.ok(update(state, {
    'in2.route.A1': [1, 'On'], 'in2.send.A1': [0.5, '-15.0 dB'], 'in2.pan': [0.25, '-0.5'],
    'in2.mute': [1, 'On'], 'in2.solo': [1, 'On'], 'bus.B1.mute': [1, 'On']
  }));
  const edge = state.mix.edges.find(e => e.id === 'in2:A1');
  assert.equal(edge.gain, -15);
  assert.ok(edge.enabled && state.mix.buses[0].mute);
  assert.equal(state.mix.inputs[1].pan, -50);
  assert.equal(warnings(state.mix)[0].kind, 'soloConflict');
});

test('Reported SEL + monitoring flags override confidence about the configured paths', () => {
  const state = snapshot(wire());
  update(state, { 'mon.on': [1, 'On'], 'bus.B1.sel': [1, 'On'] });
  assert.deepEqual(warnings(state.mix), [{ kind: 'monitorOverride', id: 'bus.B1' }]);
});

test('Stereo values and mute flags use the current wire order, not the slot index', () => {
  const data = wire();
  const state = snapshot(data);
  const levels = meters(state, meterFrame);
  assert.deepEqual(levels['bus.B1'], { l: 6, r: -60, muted: false });
  assert.deepEqual(levels.in2, { l: -5.9, r: -11.9, muted: true });
  data.inputs.reverse();
  assert.deepEqual(meters(snapshot(data), meterFrame).in5, levels.in2);
  assert.equal(meters(state, Uint8Array.of(2, 0, 1)), null);
  assert.throws(() => meters(state, meterFrame.slice(1, -1).fill(1)));
  assert.throws(() => status({ ...engineInfo, rate: -1 }));
  assert.throws(() => status({ ...engineInfo, audio: 'yes' }));
  assert.equal(status({ ...engineInfo, audio: false }).audio, false);
});

// Deterministic transport fault injection. The separate native test uses real Windows sockets.
function fixture(t) {
  t.mock.timers.enable({ apis: ['setTimeout'] });
  const code = 'TEST-2345';
  const sockets = [], events = [];
  class Fake extends EventTarget {
    constructor(url) {
      super();
      this.url = url;
      this.sent = [];
      this.readyState = 1;
      sockets.push(this);
    }
    send(msg) { this.sent.push(JSON.parse(msg)); }
    close() { this.readyState = 3; }
    open() { this.dispatchEvent(new Event('open')); }
    receive(data) {
      this.dispatchEvent(new MessageEvent('message', {
        data: data instanceof ArrayBuffer ? data : JSON.stringify(data)
      }));
    }
    join() {
      this.open();
      this.receive({ t: 'auth', ok: true });
      this.receive(wire());
    }
    drop(code = 1006) {
      this.dispatchEvent(Object.assign(new Event('close'), { code }));
    }
  }
  const stop = observeHydra({
    Socket: Fake, delay: 10, timeout: 1000, code,
    emit: event => events.push(structuredClone(event))
  });
  t.after(stop);
  return { sockets, events, code, first: sockets[0], stop };
}

test('Only hello and meters are sent. Private dashboard/media data never reaches the UI', t => {
  const { first, code, events } = fixture(t);
  assert.equal(first.url, 'ws://127.0.0.1:6981/ws');
  first.join();
  first.receive({ t: 'dash', items: [{ data: 'sensitive string' }] });
  first.receive({ t: 'media', title: 'sensitive string' });
  first.receive({ t: 'p', d: { 'in2.mute': [1, 'On'] } });
  first.receive(engineInfo);
  first.receive(meterFrame.buffer);
  assert.deepEqual(first.sent, [{ t: 'hello', code }, { t: 'meters', on: true }]);
  assert.deepEqual(events.map(e => e.type), ['link','snapshot','mix','status','meters']);
  assert.ok(!JSON.stringify(events).includes(code));
  assert.doesNotMatch(JSON.stringify(events), /sensitive string/);
});

test('Snapshot review follows sources across moves and flags slot-based send recalls', t => {
  const { first, events, sockets } = fixture(t);
  first.join();
  const next = wire();
  const changes = () => warnings(events.at(-1).mix).filter(w => w.kind === 'feedsChanged');
  assert.deepEqual(changes(), []);
  next.inputs[1].name = 'Renamed';
  first.receive(next);
  assert.deepEqual(changes(), []);
  [next.inputs[0].src, next.inputs[1].src] = [next.inputs[1].src, next.inputs[0].src];
  for (const code of ['A1', 'B1']) {
    const a = 'in2.route.' + code, b = 'in5.route.' + code;
    [next.params[a], next.params[b]] = [next.params[b], next.params[a]];
  }
  // Remote sends diffs at 25 Hz, but checks for new layout keys every fifth tick.
  first.receive({ t: 'p', d: { 'in2.route.B1': [0, 'Off'], 'in5.route.B1': [1, 'On'] } });
  first.receive(next);
  assert.deepEqual(changes(), []);
  next.params = wire().params;
  first.receive({ t: 'p', d: { 'in2.route.A1': [0, 'Off'], 'in5.route.A1': [1, 'On'],
    'in2.route.B1': [1, 'On'], 'in5.route.B1': [0, 'Off'] } });
  first.receive(next);
  assert.deepEqual(changes(), [
    { kind: 'feedsChanged', id: 'bus.B1' }, { kind: 'feedsChanged', id: 'bus.A1' }
  ]);
  first.drop();
  t.mock.timers.tick(10);
  sockets[1].join();
  assert.deepEqual(changes(), []);
});

test('Disconnect starts a new generation, discards late events and never replays a prior change', t => {
  const { first, sockets, events, stop } = fixture(t);
  first.join();
  first.receive({ t: 'p', d: { 'in2.mute': [1, 'On'] } });
  first.drop();
  assert.equal(events.at(-1).phase, 'retrying');
  t.mock.timers.tick(10);
  const second = sockets[1];
  second.join();
  first.receive({ t: 'p', d: { 'in2.solo': [1, 'On'] } });
  assert.equal(events.at(-1).generation, 2);
  assert.equal(events.at(-1).type, 'snapshot');
  assert.ok(!events.at(-1).mix.inputs[1].mute);
  assert.deepEqual(second.sent, first.sent);
  stop();
  second.drop();
  t.mock.timers.tick(30000);
  assert.equal(sockets.length, 2);
});

for (const why of ['code', 'blocked', 'full', 'changed']) {
  test('Stop automatic retries on ' + why, t => {
    const { first, sockets, events } = fixture(t);
    if (why === 'changed') { first.join(); first.drop(4000); }
    else { first.open(); first.receive({ t: 'auth', ok: false, why }); }
    assert.deepEqual(events.at(-1), { type: 'link', phase: 'failed', why });
    t.mock.timers.tick(60000);
    assert.equal(sockets.length, 1);
  });
}

test('Meters alone cannot keep a stale transport alive', t => {
  const { first, events, sockets } = fixture(t);
  first.join();
  t.mock.timers.tick(950);
  first.receive(meterFrame.buffer);
  t.mock.timers.tick(51);
  assert.equal(events.at(-1).why, 'timeout');
  t.mock.timers.tick(10);
  assert.equal(sockets.length, 2);
});

test('Unsolicited data or a truncated meter frame stops the view', t => {
  const { first, events } = fixture(t);
  first.join();
  first.receive(meterFrame.buffer.slice(0, 4));
  assert.deepEqual(events.at(-1), { type: 'link', phase: 'failed', why: 'protocol' });
  assert.equal(first.readyState, 3);
});

test('No configurable remote address, URI or arbitrary command-line access code', () => {
  for (const port of ['6981/path', '1000@localhost', 0, 65536, 0.25]) {
    assert.throws(() => observeHydra({ port, code: 'TEST2345', emit: () => {} }), /TCP port/);
  }
  assert.throws(() => observeHydra({ code: 'bad', emit: () => {} }), /access code/);
});
