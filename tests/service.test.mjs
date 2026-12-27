// SPDX-License-Identifier: AGPL-3.0-only
import { test } from 'node:test';
import assert from 'node:assert/strict';
import { request } from 'node:http';
import { startLocal } from '../services/local.mjs';
import { demoMix } from '../packages/routes/demo.mjs';

const http = (url, options = {}) => new Promise((resolve, reject) => {
  const req = request(url, options, res => {
    let body = '';
    res.setEncoding('utf8');
    res.on('data', chunk => { body += chunk; });
    res.on('end', () => resolve({ status: res.statusCode, headers: res.headers, body }));
  });
  req.once('error', reject);
  req.end();
});

test('Demo has no upstream or write endpoints. Only listed UI modules and notices are served', async t => {
  const site = await startLocal({ observe: () => assert.fail('demo must not connect') });
  t.after(() => site.close());
  assert.match(site.url, /^http:\/\/127\.0\.0\.1:\d+\/$/);
  const home = await http(site.url);
  assert.equal(home.status, 200);
  assert.match(home.body, /data-mode="demo"/);
  assert.equal(home.headers['cache-control'], 'no-store');
  assert.equal(home.headers['access-control-allow-origin'], undefined);
  assert.match(home.headers['content-security-policy'], /frame-ancestors 'none'/);
  assert.match(home.headers['permissions-policy'], /microphone=\(\)/);
  for (const path of ['events', '.git/config', '.private/test', 'apps/console/%2e%2e/start.mjs',
    'services/local.mjs', 'apps/console/app.mjs?debug', 'adapters/hydra/client.mjs', 'api/set']) {
    assert.equal((await http(site.url + path)).status, 404, path);
  }
  for (const path of ['apps/console/app.mjs', 'LICENSE', 'LICENSES/GPL-3.0-only.txt', 'THIRD_PARTY_NOTICES.md']) {
    assert.equal((await http(site.url + path)).status, 200, path);
  }
  assert.equal((await http(site.url, { method: 'POST' })).status, 405);
  assert.equal((await http(site.url, { headers: { Origin: 'https://example.org' } })).status, 403);
  assert.equal((await http(site.url, { headers: { Host: 'example.org' } })).status, 403);
});

test('Live capability is distinct from the code and bound to one launch. Late readers resync', async t => {
  let push, stopped = false;
  const site = await startLocal({
    hydra: { code: 'TEST-2345' },
    observe: ({ emit }) => {
      push = emit;
      emit({ type: 'link', phase: 'connecting' });
      return () => { stopped = true; };
    }
  });
  t.after(async () => { await site.close(); assert.ok(stopped); });
  const url = new URL(site.url), token = url.hash.slice(1);
  assert.match(token, /^[\w-]{43}$/);
  const root = await http(url);
  assert.match(root.body, /data-mode="hydra"/);
  assert.ok(!root.body.includes(token) && !root.body.includes('TEST-2345'));
  const events = new URL('/events', url);
  for (const Authorization of ['', 'Bearer TEST-2345', 'Bearer wrong']) {
    assert.equal((await http(events, { headers: { Authorization } })).status, 403);
  }
  const headers = { Authorization: 'Bearer ' + token };
  assert.equal((await http(events, { method: 'POST', headers })).status, 405);
  assert.equal((await http(events, { headers: { ...headers, Origin: 'null' } })).status, 403);

  const mix = demoMix();
  push({ type: 'snapshot', mix, generation: 1 });
  mix.inputs[0].mute = true;
  push({ type: 'mix', mix, generation: 1 });
  push({ type: 'meters', levels: { in2: { l: -3, r: -6, muted: true } } });
  async function firstPacket() {
    const response = await fetch(events, { headers, signal: AbortSignal.timeout(3000) });
    const reader = response.body.getReader();
    const chunk = await reader.read();
    await reader.cancel();
    return JSON.parse(new TextDecoder().decode(chunk.value).split('\n')[0]);
  }
  const first = await firstPacket();
  assert.equal(first.type, 'snapshot');
  assert.ok(first.mix.inputs[0].mute);
  push({ type: 'link', phase: 'retrying', why: 'closed' });
  assert.deepEqual(await firstPacket(), { type: 'link', phase: 'retrying', why: 'closed' });
});

test('A failed observer releases the HTTP listener', async () => {
  const reserve = await startLocal();
  const port = Number(new URL(reserve.url).port);
  await reserve.close();
  await assert.rejects(startLocal({ port, hydra: { code: 'bad' } }), /access code/);
  const next = await startLocal({ port });
  await next.close();
});
