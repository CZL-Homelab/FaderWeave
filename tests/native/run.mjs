// SPDX-License-Identifier: AGPL-3.0-only
// Launch just the offline test peer built with prepare.mjs. Never launch Hydra Mixer here.
import { spawn } from 'node:child_process';
import { once } from 'node:events';
import { createServer } from 'node:net';
import { createInterface } from 'node:readline';
import assert from 'node:assert/strict';
import { fileURLToPath } from 'node:url';
import { observeHydra } from '../../adapters/hydra/client.mjs';
import { followSource, trace, warnings } from '../../packages/routes/mix.mjs';

const base = new URL('../../.private/build/', import.meta.url);
const probe = fileURLToPath(new URL('HydraTests_artefacts/Release/HydraTests.exe', base));
const reservation = createServer();
reservation.listen(0, '127.0.0.1');
await once(reservation, 'listening');
const { port } = reservation.address();
await new Promise(resolve => reservation.close(resolve));
const child = spawn(probe, [String(port)], {
  cwd: fileURLToPath(base), windowsHide: true, stdio: ['ignore', 'pipe', 'inherit']
});
const exit = once(child, 'exit');
const lines = createInterface({ input: child.stdout });
let stop, mix, selected, lastPhase, generation;
let dspCases = 0;
let sawMute = false, sawConflict = false, renamed = false, reordered = false, metersAfterMove = false;
let sceneRecalled = false;
let meterCount = 0, snapshotCount = 0, deltaCount = 0, statusCount = 0;
const handle = event => {
  if (event.type === 'link') lastPhase = event.why || event.phase;
  if (event.type === 'snapshot') {
    snapshotCount++;
    selected = mix ? followSource(mix, event.mix, selected) : 'in2';
    generation = event.generation;
    mix = event.mix;
    const current = mix.inputs.find(input => input.id === selected);
    const chat = trace(mix).filter(path => path.bus.code === 'B1' && path.enabled);
    renamed ||= current?.name === 'Renamed' && selected === 'in2';
    reordered ||= current?.name === 'Renamed' && selected === 'in1'
      && chat.length === 1 && chat[0].input === current && !mix.changedFeeds.length;
    // Scenes restore the old slot's send. The original source stays in its new slot.
    sceneRecalled ||= reordered && current?.name === 'Renamed' && selected === 'in1'
      && !current.mute && !current.solo && mix.scene === 'Lab'
      && chat.length === 1 && chat[0].open && chat[0].input.id === 'in2' && chat[0].input.name === 'Playback'
      && warnings(mix).some(item => item.kind === 'feedsChanged' && item.id === 'bus.B1');
  }
  if (event.type === 'mix') {
    deltaCount++;
    mix = event.mix;
    const input = mix.inputs.find(item => item.id === selected);
    sawMute ||= Boolean(input?.mute && !input.solo);
    sawConflict ||= Boolean(input?.mute && input.solo);
  }
  if (event.type === 'meters') {
    meterCount++;
    const pair = event.levels[selected];
    if (selected === 'in1' && Math.abs(pair.l + 6) < 0.3 && Math.abs(pair.r + 12) < 0.3) metersAfterMove = true;
  }
  if (event.type === 'status' && !event.info.audio) statusCount++;
};
const timeout = setTimeout(() => child.kill(), 45000);
try {
  for await (const line of lines) {
    if (line === 'DSP 16') dspCases = 16;
    if (line.startsWith('READY ') && !stop) {
      stop = observeHydra({ port, code: line.slice(6), emit: handle });
    }
  }
  const [result] = await exit;
  console.log({ result, dspCases, generation, snapshotCount, deltaCount, meterCount, statusCount,
    sawMute, sawConflict, renamed, reordered, metersAfterMove, sceneRecalled, lastPhase });
  assert.equal(result, 0);
  assert.equal(dspCases, 16);
  assert.equal(generation, 1);
  assert.ok(snapshotCount >= 4 && deltaCount >= 2 && meterCount >= 20 && statusCount >= 1);
  assert.ok(sawMute && sawConflict && renamed && reordered && metersAfterMove && sceneRecalled);
} finally {
  clearTimeout(timeout);
  stop?.();
  if (child.exitCode === null) child.kill();
}
