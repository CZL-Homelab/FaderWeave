// SPDX-License-Identifier: AGPL-3.0-only
import manifest from '../package.json' with { type:'json' };
import { test } from 'node:test';
import assert from 'node:assert/strict';
import { readFile, mkdtemp, rmdir, access, writeFile, unlink } from 'node:fs/promises';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import { spawnSync } from 'node:child_process';
import { PassThrough, Writable } from 'node:stream';
import { fileURLToPath, pathToFileURL } from 'node:url';
import { snapshot, status, meters } from '../adapters/hydra/protocol.mjs';
import { createHandler, demoInspection, serve } from '../services/mcp.mjs';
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

test('MCP respects a slow reader and recovers at the next complete UTF-8 request', async()=>{
  const input = new PassThrough();
  const replies = [];
  let resume, handled = 0;
  const output = new Writable({
    highWaterMark:1,
    write(chunk, encoding, done) {
      replies.push(JSON.parse(chunk.toString()));
      if (replies.length === 1) resume = done;
      else done();
    }
  });
  const handle = createHandler(demoInspection);
  const serving = serve(input,output,request=>{ ++handled; return handle(request); });
  const ping = id=>JSON.stringify({jsonrpc:'2.0',id,method:'ping'});
  input.write((ping(1)+'\r\n').repeat(64));
  await new Promise(resolve=>setImmediate(resolve));
  assert.equal(handled,1);
  resume();
  input.write(' '.repeat(100000));
  input.write(' '.repeat(40000)+ping('skipped')+'\n');
  const final = Buffer.from(ping('音乐'));
  const split = final.indexOf('音')+1;
  input.write(final.subarray(0,split));
  input.end(final.subarray(split));
  await serving;
  assert.equal(replies.length,66);
  assert.equal(replies[64].error.code,-32600);
  assert.equal(replies[65].id,'音乐');
});

test('MCP initialization and tool list. Unknown methods, writes and extra arguments are refused', async () => {
  const handle = createHandler(demoInspection);
  assert.equal((await handle(list)).error.code, -32002);
  const info = (await handle(hello)).result;
  assert.equal(info.protocolVersion, '2025-06-18');
  assert.equal(info.serverInfo.version, manifest.version);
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
  assert.deepEqual(Object.keys(JSON.parse(descriptor)), ['key']);
  await assert.rejects(registerReader(() => null, readerFile), { code:'EEXIST' });
  const viewer = new URL(live.url).hash.slice(1);
  const auth = token => ({ headers:{ Authorization:'Bearer ' + token } });
  assert.equal((await fetch(new URL('/inspect',live.url),auth(viewer))).status,404);
  assert.equal((await fetch(new URL('/inspect',live.url),auth(key))).status,404);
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
  const other = pathToFileURL(join(dir,'other-session.json'));
  try {
    for (const bad of [{ key, port: 1234 }, { key: 'bad' }, { key: 'A'.repeat(43) }]) {
      await writeFile(other, JSON.stringify(bad));
      await assert.rejects(inspectLive(other));
    }
  } finally {
    await unlink(other);
  }
  emit({ type:'link',phase:'retrying',why:'closed' });
  assert.ok((await handle(call('get_mix'))).result.isError);
});

test('Closing an IPC reader invalidates its file without removing a replacement session', async () => {
  const dir = await mkdtemp(join(tmpdir(),'faderweave-'));
  const file = pathToFileURL(join(dir,'reader.json'));
  const reader = await registerReader(demoInspection, file);
  const session = await readFile(file, 'utf8');
  try {
    const results = await Promise.all(Array.from({length: 4}, () => inspectLive(file)));
    assert.ok(results.every(result => result.mode === 'demo'));
    await writeFile(file, '{}');
  } finally {
    await reader.release();
  }
  try {
    assert.equal(await readFile(file, 'utf8'), '{}');
    await writeFile(file, session);
    await assert.rejects(inspectLive(file));
  } finally {
    await unlink(file);
    await rmdir(dir);
  }
});
