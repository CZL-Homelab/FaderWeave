// SPDX-License-Identifier: AGPL-3.0-only
// Minimal, loopback-only test peer for the two short masked client messages.
// The application never runs a WebSocket server.
import { createServer } from 'node:http';
import { once } from 'node:events';
import { createHash, randomBytes } from 'node:crypto';
import { spawn } from 'node:child_process';
import { fileURLToPath } from 'node:url';
import assert from 'node:assert/strict';

if (process.argv.length !== 2) throw Error('The observer fixture does not accept arguments');
const executable = fileURLToPath(new URL('./fw_observer_tests.exe', import.meta.url));
const key = randomBytes(4).toString('hex');
const server = createServer();
const messages = [];
const clients = new Set();
server.on('upgrade', (request, socket) => {
  clients.add(socket);
  socket.on('error', () => socket.destroy());
  assert.equal(request.url, '/ws');
  const accept = createHash('sha1').update(request.headers['sec-websocket-key'] + '258EAFA5-E914-47DA-95CA-C5AB0DC85B11').digest('base64');
  socket.write('HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Accept: ' + accept + '\r\n\r\n');
  let pending = Buffer.alloc(0);
  socket.on('data', chunk => {
    pending = Buffer.concat([pending,chunk]);
    while (pending.length >= 6) {
      if (pending[0] === 0x88) return socket.end();
      assert.equal(pending[0], 0x81);
      const size = pending[1] & 127;
      assert.ok(size < 126 && (pending[1] & 128));
      if (pending.length < size + 6) break;
      const bytes = pending.subarray(6, 6 + size);
      for (let i = 0; i < bytes.length; ++i) bytes[i] ^= pending[2 + i % 4];
      pending = pending.subarray(6 + size);
      const message = JSON.parse(bytes.toString());
      messages.push(message.t);
      if (message.t === 'hello') {
        assert.ok(message.code === key && Object.keys(message).length === 2);
        const text = Buffer.from(JSON.stringify({ t:'auth', ok:true }));
        socket.write(Buffer.concat([Buffer.from([0x81, text.length]), text]));
      } else {
        assert.deepEqual(message, { t:'meters', on:true });
        const text = Buffer.from(JSON.stringify({ t:'state', label:'测试'.repeat(4200) }));
        socket.write(Buffer.concat([Buffer.from([0x81,126,text.length >> 8, text.length & 255]), text, Buffer.from([0x82,4,1,217,196,0])]));
      }
    }
  });
});
server.listen(0,'127.0.0.1');
await once(server, 'listening');
try {
  const child = spawn(executable, [], { windowsHide:true, timeout:13000, stdio:['pipe','inherit','inherit'] });
  const exit = once(child, 'exit');
  child.stdin.end(server.address().port + ' ' + key + '\n');
  const [code] = await exit;
  assert.equal(code, 0);
  assert.deepEqual(messages, ['hello','meters']);
} finally {
  for (const socket of clients) socket.destroy();
  server.close();
}
