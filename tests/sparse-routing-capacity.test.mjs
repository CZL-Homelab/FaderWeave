// SPDX-License-Identifier: AGPL-3.0-only
// Synthetic P2 capacity regressions for the sparse routing prototype.
// 稀疏路由原型的纯合成容量回归：无设备、无音频、无计时压力、无网络。
import assert from 'node:assert/strict';
import test from 'node:test';
import { addChannel, connect, createRollback, createRouter, disconnect, edgeKey, levels,
         removeChannel, reorderChannels, renameChannel, reassignChannel, restore, RouteError,
         setEdge, setMuted, snapshot, start, stop, summarize, tiers }
  from '../packages/routes/sparse-prototype.mjs';

const reject = (code, run) => assert.throws(run, error => error instanceof RouteError && error.code === code);

// One router holding the full tier roster: `tier` inputs then `tier` outputs.
function fullRoster(tier) {
  let state = createRouter(tier);
  const inputs = [], outputs = [];
  for (let i = 0; i < tier; i++) {
    state = addChannel(state, 'input', 'in' + (i + 1));
    inputs.push(state.channels.at(-1).id);
  }
  for (let j = 0; j < tier; j++) {
    state = addChannel(state, 'output', 'out' + (j + 1));
    outputs.push(state.channels.at(-1).id);
  }
  return { state, inputs, outputs };
}

// Connect the first `fanIn` inputs to every output: exactly the tier budget.
function fillEdges(state, inputs, outputs, budget) {
  let next = state;
  for (const output of outputs) for (let k = 0; k < budget.fanIn; k++) next = connect(next, inputs[k], output);
  return next;
}

test('budgets are explicit at 16/32/64/128 and stay below the dense square / 显式预算低于稠密方阵', () => {
  assert.equal(createRouter().tier, 16, 'the default tier is the smallest budget');
  for (const tier of [16, 32, 64, 128]) {
    const budget = tiers[tier];
    assert.equal(budget.inputs, tier);
    assert.equal(budget.outputs, tier);
    assert.equal(budget.fanIn, 8);
    assert.equal(budget.edges, tier * budget.fanIn);
    assert.ok(budget.edges < tier * tier, 'tier ' + tier + ' stays below the dense cell count');
    assert.ok(budget.history >= 4, 'tier ' + tier + ' keeps a bounded rollback depth');
  }
  reject('tier', () => createRouter(8));
  reject('tier', () => createRouter(256));
});

test('stable ids survive display order, relabel and reassignment / 稳定身份不受顺序、改名与重新指派影响', () => {
  let state = createRouter(16);
  state = addChannel(state, 'input', 'Mic 1');
  state = addChannel(state, 'input', 'Music');
  state = addChannel(state, 'output', 'Headphones');
  const ids = state.channels.map(channel => channel.id);
  assert.deepEqual(ids, ['c1', 'c2', 'c3']);
  state = connect(state, ids[0], ids[2]);
  const before = snapshot(state);

  state = reorderChannels(state, [ids[2], ids[0], ids[1]]);
  state = renameChannel(state, ids[0], 'Guest mic');
  state = reassignChannel(state, ids[1], { label: 'Player', binding: 'synthetic:player-2' });
  const after = snapshot(state);

  assert.deepEqual(after.channels.map(channel => channel.id), ids, 'ids never follow order or labels');
  assert.deepEqual(after.display, [ids[2], ids[0], ids[1]]);
  assert.equal(after.channels.find(channel => channel.id === ids[0]).label, 'Guest mic');
  assert.equal(after.channels.find(channel => channel.id === ids[1]).binding, 'synthetic:player-2');
  assert.deepEqual(after.edges, before.edges, 'reassignment keeps every configured edge');
  assert.equal(after.rev, before.rev + 3);

  // Removing a channel retires its id; the next channel never reuses it.
  state = removeChannel(state, ids[2]);
  assert.deepEqual(state.retired, [ids[2]]);
  assert.equal(state.edgeCount, 0, 'removal clears every incident edge');
  state = addChannel(state, 'output', 'Chat');
  const fresh = state.channels.at(-1).id;
  assert.notEqual(fresh, ids[2]);
  assert.ok(Number(fresh.slice(1)) > Number(ids[2].slice(1)), 'the serial only grows');
  assert.ok(!state.channels.some(channel => channel.id === ids[2]));
  reject('patch', () => reassignChannel(state, ids[1], { target: 'o:' + '0'.repeat(64) }));
  reject('binding', () => reassignChannel(state, ids[1], { binding: 'x'.repeat(261) }));
});

test('duplicate and dangling edges are rejected atomically / 重复与悬空边被原子拒绝', () => {
  let state = createRouter(16);
  state = addChannel(state, 'input');
  state = addChannel(state, 'input');
  state = addChannel(state, 'output');
  state = addChannel(state, 'output');
  const [a, b, out1, out2] = state.channels.map(channel => channel.id);
  state = connect(state, a, out1, -3);
  const intact = snapshot(state);

  reject('duplicateEdge', () => connect(state, a, out1));
  reject('unknownChannel', () => connect(state, 'c99', out1));
  reject('unknownChannel', () => connect(state, a, 'c99'));
  reject('direction', () => connect(state, out1, a));
  reject('direction', () => connect(state, a, a));
  reject('gain', () => connect(state, b, out1, 13));
  reject('gain', () => connect(state, b, out1, -61));
  reject('gain', () => connect(state, b, out1, Number.NaN));
  reject('unknownEdge', () => disconnect(state, 'c1>c9'));
  reject('patch', () => setEdge(state, 'c1>c3', { nope: 1 }));
  reject('muted', () => setMuted(state, a, 'yes'));
  reject('order', () => reorderChannels(state, [a, b, out1]));
  reject('order', () => reorderChannels(state, [a, a, out1]));
  reject('order', () => reorderChannels(state, [a, b, out1, out2, 'c9']));
  assert.deepEqual(snapshot(state), intact, 'every rejection leaves the state byte-for-byte intact');

  // After a disconnect the same pair may be configured again.
  const reopened = disconnect(state, edgeKey(a, out1));
  const again = connect(reopened, a, out1, -3);
  assert.equal(again.edgeCount, 1);
  assert.equal(again.rev, state.rev + 2);
  assert.deepEqual(again.edges[edgeKey(a, out1)], state.edges[edgeKey(a, out1)]);
});

test('fan-in and tier budgets refuse the next edge at every scale / 扇入与层级预算逐级原子拒绝', () => {
  for (const tier of [16, 32, 64, 128]) {
    const { state, inputs, outputs } = fullRoster(tier);
    const budget = tiers[tier];
    const filled = fillEdges(state, inputs, outputs, budget);
    assert.equal(filled.edgeCount, budget.edges);
    const intact = snapshot(filled);

    // Every output already carries the maximum fan-in.
    reject('budgetEdges', () => connect(filled, inputs[budget.fanIn], outputs[0]));
    reject('budgetInputs', () => addChannel(filled, 'input'));
    reject('budgetOutputs', () => addChannel(filled, 'output'));
    assert.deepEqual(snapshot(filled), intact, 'tier ' + tier + ' rejects without any change');

    // Removing one input frees its edges; a fresh id refills every output.
    const lighter = removeChannel(filled, inputs[0]);
    assert.equal(lighter.edgeCount, budget.edges - tier);
    assert.deepEqual(lighter.retired, [inputs[0]]);
    let refilled = lighter;
    for (const output of outputs) refilled = connect(refilled, inputs[budget.fanIn], output);
    assert.equal(refilled.edgeCount, budget.edges);
    assert.ok(!refilled.channels.some(channel => channel.id === inputs[0]));

    // The rollback stack is bounded by the same tier budget.
    const history = createRollback(filled);
    assert.equal(history.limit, budget.history);
    for (let i = 0; i < budget.history; i++) history.push(filled);
    reject('budgetHistory', () => history.push(filled));
    assert.equal(history.depth, budget.history);
    assert.deepEqual(snapshot(history.rollback()), intact);
    assert.equal(history.depth, budget.history - 1);
  }
});

test('snapshots are deterministic and rollback restores the exact state / 确定性快照与精确回退', () => {
  const build = () => {
    let state = createRouter(32);
    state = addChannel(state, 'input', 'A');
    state = addChannel(state, 'input', 'B');
    state = addChannel(state, 'output', 'X');
    state = connect(state, 'c1', 'c3', -6);
    state = start(state);
    return setMuted(state, 'c1', true);
  };
  const first = snapshot(build());
  const second = snapshot(build());
  assert.equal(JSON.stringify(first), JSON.stringify(second), 'the same sequence serializes identically');
  assert.deepEqual(restore(first), restore(second));
  assert.deepEqual(restore(JSON.parse(JSON.stringify(first))), restore(first), 'a JSON round trip preserves the record');

  let state = build();
  const baseline = snapshot(state);
  const history = createRollback(state);
  history.push(state);
  state = connect(state, 'c2', 'c3');
  state = setEdge(state, edgeKey('c2', 'c3'), { gain: -60 });
  state = reorderChannels(state, ['c3', 'c1', 'c2']);
  state = stop(state);
  const edited = snapshot(state);
  assert.notDeepEqual(edited, baseline);
  assert.equal(edited.stopped, true);
  history.push(state);
  assert.deepEqual(snapshot(history.rollback()), edited, 'the first step back lands on the edited state');
  assert.deepEqual(snapshot(history.rollback()), baseline, 'the second step back lands on the baseline');
  assert.equal(history.depth, 0);
  reject('emptyHistory', () => history.rollback());

  // A tampered record is rejected whole; nothing partial is ever applied.
  const tamper = change => {
    const record = structuredClone(first);
    change(record);
    reject('snapshot', () => restore(record));
  };
  tamper(record => record.edges.push({ key: 'c99>c3', from: 'c99', to: 'c3', gain: 0, enabled: true }));
  tamper(record => record.edges.push({ ...record.edges[0] }));
  tamper(record => { record.edges[0].gain = 13; });
  tamper(record => { record.tier = 16; });
  tamper(record => { record.display = ['c1', 'c2']; });
  tamper(record => { record.retired = ['c1']; });
  tamper(record => { record.fanIn.c3 = 5; });
  tamper(record => { record.channels.push({ id: 'c999', kind: 'input', label: '', binding: '', muted: false }); });
  tamper(record => { record.edgeCount = 0; });
  assert.deepEqual(snapshot(state), edited, 'tamper checks never touch the live state');
});

test('stopped and muted gates stay synthetic and keep configured routes / 合成门控保留配置路由', () => {
  let state = createRouter(16);
  state = addChannel(state, 'input', 'Mic');
  state = addChannel(state, 'input', 'Music');
  state = addChannel(state, 'output', 'Phones');
  state = addChannel(state, 'output', 'Stream');
  const [mic, music, phones, stream] = state.channels.map(channel => channel.id);
  state = connect(state, mic, phones, 0);
  state = connect(state, mic, stream, -6);
  state = connect(state, music, phones);

  // A router starts stopped: configured routes exist but nothing is open.
  assert.equal(summarize(state).open, 0);
  assert.equal(summarize(state).edges, 3);
  state = start(state);
  const running = levels(state);
  assert.deepEqual(running.map(row => row.key), ['c1>c3', 'c1>c4', 'c2>c3']);
  assert.deepEqual(running.map(row => row.reason), ['open', 'open', 'open']);
  assert.ok(Math.abs(running[0].level - 1) < 1e-9);
  assert.ok(Math.abs(running[1].level - 10 ** (-0.3)) < 1e-9);
  assert.ok(running[2].level === 1);

  state = setMuted(state, mic, true);
  assert.deepEqual(levels(state).map(row => row.reason), ['muted', 'muted', 'open']);
  assert.equal(summarize(state).edges, 3, 'a mute never removes a configured edge');
  state = setEdge(state, edgeKey(music, phones), { gain: -60 });
  assert.deepEqual(levels(state).map(row => row.reason), ['muted', 'muted', 'sendOff']);
  state = setEdge(state, edgeKey(music, phones), { enabled: false });
  assert.deepEqual(levels(state).map(row => row.reason), ['muted', 'muted', 'disconnected']);
  state = setEdge(state, edgeKey(music, phones), { enabled: true, gain: 0 });
  state = setMuted(state, phones, true);
  // Both mic edges stay muted and the music edge now meets a muted bus.
  assert.deepEqual(levels(state).map(row => row.reason), ['muted', 'muted', 'busMuted']);

  const before = levels(state);
  state = stop(state);
  assert.equal(stop(state), state, 'stop is idempotent');
  assert.deepEqual(levels(state).map(row => row.reason), ['stopped', 'stopped', 'stopped']);
  assert.equal(summarize(state).open, 0);
  assert.equal(state.edgeCount, 3, 'a stop never removes configuration');
  state = start(state);
  assert.equal(start(state), state, 'start is idempotent');
  assert.deepEqual(levels(state), before, 'a start restores exactly the previous gates');
  state = setMuted(state, mic, false);
  state = setMuted(state, phones, false);
  assert.deepEqual(levels(state).map(row => row.reason), ['open', 'open', 'open']);
});

test('operation counts grow with configured edges, never with the dense square / 操作数随配置边线性增长', () => {
  const scanned = [], dense = [];
  let largest = null, largestInputs = null, largestOutputs = null;
  for (const tier of [16, 32, 64, 128]) {
    const { state, inputs, outputs } = fullRoster(tier);
    const budget = tiers[tier];
    const filled = fillEdges(state, inputs, outputs, budget);
    // Build cost touches each configured edge exactly once: the duplicate
    // check inspects its own key slot, never the whole edge list.
    assert.equal(filled.metrics.edgeScans, budget.edges);
    assert.equal(filled.rev, tier * 2 + budget.edges);
    if (tier === 128) { largest = filled; largestInputs = inputs; largestOutputs = outputs; }

    const report = summarize(start(filled));
    assert.equal(report.scans.edgeScans, budget.edges, 'one sweep touches each configured edge once');
    assert.equal(report.scans.channelScans, tier * 2);
    assert.equal(report.open, budget.edges);
    scanned.push(report.scans.edgeScans);
    dense.push(tier * tier);
  }
  assert.deepEqual(scanned, [128, 256, 512, 1024], 'sweep cost doubles with the budget');
  assert.deepEqual(dense, [256, 1024, 4096, 16384], 'the dense square quadruples instead');
  scanned.forEach((count, index) => assert.ok(count < dense[index], 'tier ' + (16 << index) + ' stays sparse'));
  assert.ok(JSON.stringify(snapshot(largest)).length < 200000, 'the filled 128 state stays bounded');

  // A deterministic edit cycle at the largest tier rolls back exactly.
  let cycle = start(largest);
  const anchor = snapshot(cycle);
  const history = createRollback(cycle);
  history.push(cycle);
  for (const output of largestOutputs.slice(0, 8)) cycle = disconnect(cycle, edgeKey(largestInputs[0], output));
  for (const output of largestOutputs.slice(0, 8)) cycle = connect(cycle, largestInputs[8], output);
  assert.equal(cycle.edgeCount, tiers[128].edges);
  assert.equal(cycle.rev, anchor.rev + 16);
  assert.equal(cycle.metrics.edgeScans - anchor.metrics.edgeScans, 16,
    'one key-slot inspection per disconnect and per connect');
  assert.deepEqual(snapshot(history.rollback()), anchor);
});
