// SPDX-License-Identifier: AGPL-3.0-only
import { randomBytes } from 'node:crypto';
import { mkdir, readFile, writeFile, unlink } from 'node:fs/promises';
import { get } from 'node:http';
import { channels, trace, warnings } from '../packages/routes/mix.mjs';
import { validatePort } from '../adapters/hydra/client.mjs';

export const descriptor = new URL('../.private/mcp-session.json', import.meta.url);

// Deliberately omit names, sources, session labels, UI capabilities and raw Hydra fields.
export function describe(mix, info, levels, mode) {
  return {
    mode,
    audio: info?.audio ?? null,
    rate: info?.rate ?? null,
    block: info?.block ?? null,
    dsp: info?.dsp ?? null,
    channels: channels(mix).map(({ id, kind, gain, mute, solo, pan }) =>
      ({ id, kind, gain, mute, solo, pan })),
    warnings: warnings(mix),
    routes: trace(mix).filter(p => p.enabled).map(p => ({
      from: p.input.id, to: p.bus.id, sendDb: p.gain, gate: p.reason
    })),
    levels: levels ? Object.fromEntries(channels(mix).map(({ id }) => {
      const { l, r, muted } = levels[id];
      return [id, { l, r, muted }];
    })) : null
  };
}

// Opt-in only. A fresh key permits redacted GETs, never access to the UI stream.
// Exclusive creation makes it impossible to overwrite another running receiver.
export async function registerReader(port, file = descriptor) {
  const key = randomBytes(32).toString('base64url');
  const data = JSON.stringify({ port: validatePort(port), key });
  await mkdir(new URL('.', file), { recursive: true, mode: 0o700 });
  await writeFile(file, data, { flag: 'wx', mode: 0o600 });
  return {
    key,
    async release() {
      try {
        if (await readFile(file, 'utf8') === data) await unlink(file);
      } catch (error) {
        if (error.code !== 'ENOENT') throw error;
      }
    }
  };
}

export async function inspectLive(file = descriptor) {
  const { port, key } = JSON.parse(await readFile(file, 'utf8'));
  validatePort(port);
  if (typeof key !== 'string' || !/^[\w-]{43}$/.test(key)) throw Error('Invalid reader');
  return new Promise((resolve, reject) => {
    const req = get({
      hostname: '127.0.0.1', port, path: '/inspect', agent: false,
      headers: { Authorization: 'Bearer ' + key }, signal: AbortSignal.timeout(1800)
    }, res => {
      if (res.statusCode !== 200 || res.headers['content-type'] !== 'application/json') {
        res.resume();
        reject(Error('No active snapshot'));
        return;
      }
      let body = '';
      res.setEncoding('utf8');
      res.on('data', part => {
        body += part;
        if (body.length > 131072) req.destroy(Error('Invalid response'));
      });
      res.on('error', reject);
      res.on('end', () => {
        try { resolve(JSON.parse(body)); } catch { reject(Error('Invalid response')); }
      });
    });
    req.on('error', reject);
  });
}
