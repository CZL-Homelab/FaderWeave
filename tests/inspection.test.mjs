// SPDX-License-Identifier: AGPL-3.0-only
import { test } from 'node:test';
import assert from 'node:assert/strict';
import { readFile, mkdtemp, rmdir, access } from 'node:fs/promises';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import { spawnSync } from 'node:child_process';
import { fileURLToPath, pathToFileURL } from 'node:url';
import { snapshot, status, meters } from '../adapters/hydra/protocol.mjs';
import { createHandler, demoInspection } from '../services/mcp.mjs';
import { inspectLive, registerReader } from '../services/inspection.mjs';
import { startLocal } from '../services/local.mjs';
import { wire, engineInfo, meterFrame } from './fixtures.mjs';

const hello = { jsonrpc:'2.0', method:'initialize', id:1, params:{
  protocolVersion:'2025-06-18', clientInfo:{ name:'test', version:'1' }, capabilities:{}
} };
const ready = { jsonrpc:'2.0', method:'notifications/initialized' };
const list = { jsonrpc:'2.0', method:'tools/list', id:2 };
const call = (name, args = {}) => ({ jsonrpc:'2.0', id:3, method:'tools/call', params:{ name, arguments:args } });
const value = response => JSON.parse(response.result.content[0].text);

test('MCP initialization and tool list. Unknown methods, writes and extra arguments are refused', async () => {
  const handle = createHandler(demoInspection);
  assert.equal((await handle(list)).error.code, -32002);
  assert.equal((await handle(hello)).result.protocolVersion, '2025-06-18');
  assert.equal(await handle(ready), undefined);
  const { tools } = (await handle(list)).result;
  assert.deepEqual(tools.map(t => t.name), ['get_mix','trace_routes','get_levels']);
  assert.ok(tools.every(t => t.annotations.readOnlyHint && !t.annotations.destructiveHint));
  assert.equal((await handle(call('set_mute'))).error.code, -32602);
  assert.equal((await handle(call('get_mix', { code: 'not accepted' }))).error.code, -32602);
  assert.equal((await handle({ ...list, method: 'resources/read' })).error.code, -32601);
  assert.equal(value(await handle(call('get_mix'))).mode, 'demo');
});

test('The real stdio entrypoint emits only valid JSON-RPC responses', () => {
  const messages = [hello,ready,list,call('trace_routes'),call('get_levels')];
  const output = spawnSync(process.execPath, [fileURLToPath(new URL('../services/mcp.mjs',import.meta.url)), '--demo'], {
    windowsHide: true, encoding:'utf8', timeout:4000,
    input: messages.map(m => JSON.stringify(m)).join('\n') + '\ninvalid\n'
  });
  assert.equal(output.status, 0, output.stderr);
  const replies = output.stdout.trim().split('\n').map(line => JSON.parse(line));
  assert.equal(replies.length, 5);
  assert.equal(value(replies[2]).routes.length, 5);
  assert.ok(value(replies[3]).levels.in2);
  assert.equal(replies[4].error.code, -32700);
});

test('The live reader is opt-in and has a distinct, single-purpose key', async t => {
  let emit;
  const hydra = { code:'TEST-2345' };
  const observe = options => { emit = options.emit; return () => {}; };
  const plain = await startLocal({ hydra, observe });
  try {
    assert.equal((await fetch(new URL('/inspect',plain.url))).status,404);
  } finally { await plain.close(); }

  const dir = await mkdtemp(join(tmpdir(),'faderweave-'));
  const readerFile = pathToFileURL(join(dir,'mcp-session.json'));
  const live = await startLocal({ hydra, observe, readerFile, allowMcp:true });
  t.after(async () => {
    await live.close();
    await assert.rejects(access(readerFile), { code:'ENOENT' });
    await rmdir(dir);
  });
  const descriptor = await readFile(readerFile, 'utf8');
  const { key } = JSON.parse(descriptor);
  assert.ok(!descriptor.includes(hydra.code) && !live.url.includes(key));
  await assert.rejects(registerReader(45001,readerFile), { code:'EEXIST' });
  const viewer = new URL(live.url).hash.slice(1);
  const auth = token => ({ headers:{ Authorization:'Bearer ' + token } });
  assert.equal((await fetch(new URL('/inspect',live.url),auth(viewer))).status,403);
  assert.equal((await fetch(new URL('/events',live.url),auth(key))).status,403);
  const handle = createHandler(() => inspectLive(readerFile));
  await handle(hello);
  await handle(ready);
  assert.ok((await handle(call('get_mix'))).result.isError);
  const data = snapshot(wire());
  emit({ type:'snapshot', mix:data.mix, generation:1 });
  emit({ type:'status', info:status(engineInfo) });
  assert.ok((await handle(call('get_levels'))).result.isError);
  emit({ type:'meters', levels:meters(data,meterFrame) });
  const result = value(await handle(call('get_mix')));
  assert.equal(result.mode,'hydra');
  assert.equal(result.rate,48000);
  assert.equal(value(await handle(call('trace_routes'))).routes.length,2);
  assert.deepEqual(value(await handle(call('get_levels'))).levels.in2, { l:-5.9,r:-11.9,muted:true });
  const body = JSON.stringify(await inspectLive(readerFile));
  assert.doesNotMatch(body,/Voice|Lab|src|name|Hydra Virtual|TEST-2345/);
  assert.ok(!body.includes(key) && !body.includes(viewer));
  emit({ type:'link',phase:'retrying',why:'closed' });
  assert.ok((await handle(call('get_mix'))).result.isError);
});
