// SPDX-License-Identifier: AGPL-3.0-only
import { createCipheriv, createDecipheriv, createHash, randomBytes } from 'node:crypto';
import { mkdir, readFile, writeFile, unlink } from 'node:fs/promises';
import { createConnection, createServer } from 'node:net';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import { channels, trace, warnings } from '../packages/routes/mix.mjs';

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

// The live reader has no HTTP endpoint. Resolve a fresh local IPC address
// from a session key. The key stays in the checkout and never crosses the pipe.
function endpoint(key) {
  const id = createHash('sha256').update(key).digest('hex').slice(0, 32);
  return process.platform === 'win32'
    ? '\\\\.\\pipe\\faderweave-' + id
    : join(tmpdir(), 'fw-' + id + '.sock');
}

const limit = 128 * 1024;
const lifetime = 1800;

export async function registerReader(inspect, file = descriptor) {
  const key = randomBytes(32);
  const data = JSON.stringify({ key: key.toString('base64url') });
  const sockets = new Set();
  const server = createServer(socket => {
    sockets.add(socket);
    const timeout = setTimeout(() => socket.destroy(), lifetime);
    socket.on('error', () => socket.destroy());
    socket.once('close', () => {
      clearTimeout(timeout);
      sockets.delete(socket);
    });
    function readChallenge() {
      const challenge = socket.read(16);
      if (!challenge) return;
      socket.off('readable', readChallenge);
      const snapshot = inspect();
      if (!snapshot) return socket.end();
      // Bind a single authenticated snapshot to this request. An old response
      // cannot stand in for fresh data after the console has gone away.
      const iv = randomBytes(12);
      const cipher = createCipheriv('aes-256-gcm', key, iv);
      cipher.setAAD(challenge);
      const bytes = Buffer.concat([cipher.update(JSON.stringify(snapshot)), cipher.final()]);
      socket.end(Buffer.concat([iv, cipher.getAuthTag(), bytes]));
    }
    socket.on('readable', readChallenge);
  });
  server.maxConnections = 8;
  const close = () => new Promise(resolve => {
    server.close(resolve);
    for (const socket of sockets) socket.destroy();
  });
  await mkdir(new URL('.', file), { recursive: true, mode: 0o700 });
  await new Promise((resolve, reject) => {
    server.once('error', reject);
    server.listen(endpoint(key), resolve);
  });
  try {
    await writeFile(file, data, { flag: 'wx', mode: 0o600 });
  } catch (error) {
    await close();
    throw error;
  }
  return {
    async release() {
      await close();
      try {
        if (await readFile(file, 'utf8') === data) await unlink(file);
      } catch (error) {
        if (error.code !== 'ENOENT') throw error;
      }
    }
  };
}

export async function inspectLive(file = descriptor) {
  const session = JSON.parse(await readFile(file, 'utf8'));
  if (typeof session?.key !== 'string' || !/^[\w-]{43}$/.test(session.key) ||
      Object.keys(session).length !== 1) throw Error('Invalid reader');
  const key = Buffer.from(session.key, 'base64url');
  if (key.toString('base64url') !== session.key) throw Error('Invalid reader');
  const challenge = randomBytes(16);
  const socket = createConnection(endpoint(key));
  const timeout = setTimeout(() => socket.destroy(Error('Reader timeout')), lifetime);
  try {
    socket.write(challenge);
    const chunks = [];
    let size = 0;
    for await (const chunk of socket) {
      size += chunk.length;
      if (size > limit) throw Error('Invalid response');
      chunks.push(chunk);
    }
    if (size <= 28) throw Error('No active snapshot');
    const packet = Buffer.concat(chunks);
    const decipher = createDecipheriv('aes-256-gcm', key, packet.subarray(0, 12), { authTagLength: 16 });
    decipher.setAAD(challenge);
    decipher.setAuthTag(packet.subarray(12, 28));
    const body = Buffer.concat([decipher.update(packet.subarray(28)), decipher.final()]);
    return JSON.parse(body.toString('utf8'));
  } finally {
    clearTimeout(timeout);
    socket.destroy();
  }
}
