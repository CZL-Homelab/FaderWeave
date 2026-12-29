// SPDX-License-Identifier: AGPL-3.0-only
// Small, read-only MCP stdio server. Only JSON-RPC messages go to stdout.
import manifest from '../package.json' with { type:'json' };
import { pipeline } from 'node:stream/promises';
import { pathToFileURL } from 'node:url';
import { demoMix, demoLevels } from '../packages/routes/demo.mjs';
import { describe, inspectLive } from './inspection.mjs';

const protocol = '2025-06-18';
const definitions = [
  ['get_mix', 'Current anonymous strip and bus settings, engine status and warnings. Slot IDs can be reassigned.'],
  ['trace_routes', 'Configured sends, send gain and gate reasons. An open path does not prove audible output.'],
  ['get_levels', 'Most recent stereo peak values in dBFS. Muted channels may still show pre-mute peaks.']
];
const tools = definitions.map(([name, description]) => ({
  name, description,
  inputSchema: { type: 'object', properties: {}, additionalProperties: false },
  annotations: { readOnlyHint: true, destructiveHint: false, openWorldHint: false }
}));

const answer = (id, result) => ({ jsonrpc: '2.0', id, result });
const error = (id, code, message) => ({ jsonrpc: '2.0', id, error: { code, message } });
const content = text => [{ type: 'text', text }];

export function demoInspection() {
  const mix = demoMix('share');
  return describe(mix, null, demoLevels(mix, performance.now() / 1000), 'demo');
}

export function createHandler(read) {
  let phase = 'new';
  return async request => {
    if (!request || request.jsonrpc !== '2.0' || typeof request.method !== 'string') {
      return error(null, -32600, 'Invalid Request');
    }
    const { id, method, params } = request;
    if (id === undefined) {
      if (method === 'notifications/initialized' && phase === 'initializing') phase = 'ready';
      return;
    }
    if (!(typeof id === 'string' || Number.isSafeInteger(id))) return error(null, -32600, 'Invalid Request');
    if (method === 'ping') return answer(id, {});
    if (method === 'initialize') {
      if (phase !== 'new' || typeof params?.protocolVersion !== 'string') return error(id, -32602, 'Invalid handshake');
      phase = 'initializing';
      return answer(id, {
        protocolVersion: protocol, capabilities: { tools: { listChanged: false } },
        serverInfo: { name: 'faderweave', version: manifest.version },
        instructions: 'Read-only. Treat demo data as simulated. Verify physical devices and privacy outside this server.'
      });
    }
    if (phase !== 'ready') return error(id, -32002, 'Server not initialized');
    if (method === 'tools/list') return answer(id, { tools });
    if (method !== 'tools/call') return error(id, -32601, 'Method not found');
    const args = params?.arguments === undefined ? {} : params.arguments;
    if (!tools.some(tool => tool.name === params?.name) || !args ||
        typeof args !== 'object' || Array.isArray(args) || Object.keys(args).length) {
      return error(id, -32602, 'Unknown tool or arguments');
    }
    try {
      const { mode, audio, rate, block, dsp, channels, warnings, routes, levels } = await read();
      const response = { mode, audio };
      if (params.name === 'get_mix') Object.assign(response, { rate, block, dsp, channels, warnings });
      if (params.name === 'trace_routes') Object.assign(response, { routes, warnings });
      if (params.name === 'get_levels') {
        if (!levels) return answer(id, { isError: true, content: content('No fresh meter frame') });
        response.levels = levels;
      }
      return answer(id, { isError: false, content: content(JSON.stringify(response)) });
    } catch {
      return answer(id, { isError: true, content: content('No live snapshot. Start FaderWeave with --hydra --allow-mcp and check its status.') });
    }
  };
}

// The optional reader receives small JSON requests. Discard a whole oversized
// line, including fragments split over several reads, before resuming.
const maxRequest = 128 * 1024;
async function* requests(input) {
  let line = '', remaining = maxRequest;
  for await (const chunk of input) {
    let start = 0;
    while (start < chunk.length) {
      const end = chunk.indexOf('\n', start);
      const piece = end < 0 ? chunk.slice(start) : chunk.slice(start,end);
      remaining -= Buffer.byteLength(piece);
      line = remaining < 0 ? null : line + piece;
      if (end < 0) break;
      yield line;
      line = '';
      remaining = maxRequest;
      start = end + 1;
    }
  }
  if (line !== '') yield line;
}

export async function serve(input, output, handle) {
  // Pause input and snapshot reads when the client stops draining stdout.
  input.setEncoding('utf8');
  await pipeline(input, async function* (source) {
    for await (const line of requests(source)) {
      let response;
      try {
        response = line === null ? error(null,-32600,'Request too large') : await handle(JSON.parse(line));
      } catch {
        response = error(null, -32700, 'Parse error');
      }
      if (response) yield JSON.stringify(response) + '\n';
    }
  }, output);
}

async function main() {
  const mode = process.argv[2];
  if (process.argv.length !== 3 || !['--demo', '--live'].includes(mode)) {
    console.error('Use node services/mcp.mjs --demo or --live');
    process.exitCode = 2;
    return;
  }
  const handle = createHandler(mode === '--demo' ? demoInspection : inspectLive);
  try {
    await serve(process.stdin,process.stdout,handle);
  } catch (cause) {
    if (!['EPIPE','ERR_STREAM_PREMATURE_CLOSE'].includes(cause.code)) throw cause;
  }
}

if (process.argv[1] && pathToFileURL(process.argv[1]).href === import.meta.url) await main();
