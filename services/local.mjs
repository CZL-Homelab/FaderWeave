// SPDX-License-Identifier: AGPL-3.0-only
import { createServer } from 'node:http';
import { randomBytes } from 'node:crypto';
import { readFile } from 'node:fs/promises';
import { observeHydra } from '../adapters/hydra/client.mjs';
import { describe, registerReader } from './inspection.mjs';

const files = [
  'apps/console/index.html', 'apps/console/style.css', 'apps/console/mark.svg',
  'apps/console/app.mjs', 'apps/console/ui.mjs', 'apps/console/graph.mjs',
  'apps/console/i18n.mjs', 'apps/console/live.mjs',
  'packages/routes/mix.mjs', 'packages/routes/demo.mjs',
  'third_party/audiorouter/layout.mjs', 'third_party/audiorouter/related.mjs',
  'third_party/audiorouter/motion.mjs', 'LICENSE', 'LICENSES/GPL-3.0-only.txt',
  'THIRD_PARTY_NOTICES.md'
];
const types = { html: 'text/html', mjs: 'text/javascript', css: 'text/css', svg: 'image/svg+xml' };
const headers = {
  'Cache-Control': 'no-store',
  'Content-Security-Policy': "default-src 'none'; script-src 'self'; style-src 'self'; img-src 'self'; connect-src 'self'; object-src 'none'; base-uri 'none'; form-action 'none'; frame-ancestors 'none'",
  'X-Content-Type-Options': 'nosniff',
  'Cross-Origin-Resource-Policy': 'same-origin',
  'Referrer-Policy': 'no-referrer',
  'Permissions-Policy': 'camera=(), microphone=(), geolocation=(), display-capture=()'
};

function streamHub() {
  const listeners = new Set();
  let state = { type: 'link', phase: 'connecting' };
  let status, levels, expiry;

  function publish(event) {
    if (event.type === 'link' || event.type === 'snapshot') {
      state = event;
      levels = undefined;
      clearTimeout(expiry);
      if (event.type === 'link') status = undefined;
    } else if (event.type === 'mix') {
      state = { ...event, type: 'snapshot' };
    } else if (event.type === 'status') {
      status = event;
    } else if (event.type === 'meters') {
      levels = event;
      clearTimeout(expiry);
      if (event.levels) expiry = setTimeout(() => publish({ type: 'meters', levels: null }), 1500);
    }
    if (!listeners.size) return;
    const line = JSON.stringify(event) + '\n';
    for (const client of listeners) {
      // A slow tab must not queue an unbounded history of old meters.
      if (client.writableLength > 256 * 1024) client.destroy();
      else client.write(line);
    }
  }

  function subscribe(res) {
    if (listeners.size >= 8) return res.writeHead(503, headers).end();
    res.writeHead(200, { ...headers, 'Content-Type': 'application/x-ndjson; charset=utf-8' });
    listeners.add(res);
    res.on('close', () => listeners.delete(res));
    for (const event of [state, status, levels]) {
      if (event) res.write(JSON.stringify(event) + '\n');
    }
  }

  function close() {
    clearTimeout(expiry);
    for (const client of listeners) client.end();
    listeners.clear();
  }
  function inspect() {
    if (state.type !== 'snapshot') return null;
    return describe(state.mix, status?.info, levels?.levels, 'hydra');
  }
  return { publish, subscribe, close, inspect };
}

// Bind only to IPv4 loopback. Serve the exact asset list above, never a directory.
// Live views use a per-launch capability, distinct from the upstream access code.
export async function startLocal({ port = 0, hydra, observe = observeHydra, allowMcp = false, readerFile } = {}) {
  if (allowMcp && !hydra) throw Error('--allow-mcp requires --hydra.');
  const session = hydra ? randomBytes(32).toString('base64url') : '';
  const hub = streamHub();
  const assets = new Map(await Promise.all(files.map(async file => {
    const body = await readFile(new URL('../' + file, import.meta.url), 'utf8');
    const type = types[file.split('.').at(-1)] || 'text/plain';
    return [file.endsWith('index.html') ? '/' : '/' + file, { body, type }];
  })));
  const index = assets.get('/');
  index.body = index.body.replace('data-mode="demo"', hydra ? 'data-mode="hydra"' : 'data-mode="demo"');

  let host, reader;
  const server = createServer((req, res) => {
    const reject = code => res.writeHead(code, headers).end();
    const origin = req.headers.origin;
    if (req.headers.host !== host || (origin && origin !== 'http://' + host)) return reject(403);
    if (req.method !== 'GET') return reject(405);
    if (req.url === '/inspect' && reader) {
      if (origin || req.headers.authorization !== 'Bearer ' + reader.key) return reject(403);
      const snapshot = hub.inspect();
      if (!snapshot) return reject(503);
      res.writeHead(200, { ...headers, 'Content-Type': 'application/json' });
      return res.end(JSON.stringify(snapshot));
    }
    if (req.url === '/events' && session) {
      if (req.headers.authorization !== 'Bearer ' + session) return reject(403);
      return hub.subscribe(res);
    }
    const file = assets.get(req.url);
    if (!file) return reject(404);
    res.writeHead(200, { ...headers, 'Content-Type': file.type + '; charset=utf-8' }).end(file.body);
  });
  await new Promise((resolve, reject) => {
    server.once('error', reject);
    server.listen({ host: '127.0.0.1', port, exclusive: true }, resolve);
  });
  host = '127.0.0.1:' + server.address().port;
  let stop;
  try {
    if (allowMcp) reader = await registerReader(server.address().port, readerFile);
    if (hydra) stop = observe({ ...hydra, emit: hub.publish });
  } catch (error) {
    server.close();
    await reader?.release();
    throw error;
  }
  return {
    url: 'http://' + host + '/' + (session ? '#' + session : ''),
    async close() {
      stop?.();
      hub.close();
      await new Promise(resolve => {
        server.close(resolve);
        server.closeAllConnections();
      });
      await reader?.release();
    }
  };
}
