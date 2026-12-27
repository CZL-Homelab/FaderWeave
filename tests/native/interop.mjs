// SPDX-License-Identifier: AGPL-3.0-only
// Optional full path: Hydra's Windows transport -> local service -> Chrome + official MCP client.
import { spawn } from 'node:child_process';
import { once } from 'node:events';
import { createRequire } from 'node:module';
import { createServer } from 'node:net';
import { createInterface } from 'node:readline';
import { setTimeout as delay } from 'node:timers/promises';
import assert from 'node:assert/strict';
import { fileURLToPath } from 'node:url';
import { startLocal } from '../../services/local.mjs';

const sdk = createRequire(new URL('../../.private/sdk-check/package.json',import.meta.url));
const { Client } = sdk('@modelcontextprotocol/sdk/client/index.js');
const { StdioClientTransport } = sdk('@modelcontextprotocol/sdk/client/stdio.js');
const { chromium } = createRequire(import.meta.url)('playwright-core');
const base = new URL('../../.private/build/', import.meta.url);
const probe = fileURLToPath(new URL('HydraTests_artefacts/Release/HydraTests.exe', base));
const client = new Client({ name: 'faderweave-test', version: '1.0.0' });
const transport = new StdioClientTransport({
  command: process.execPath,
  args: [fileURLToPath(new URL('../../services/mcp.mjs', import.meta.url)), '--live']
});
const call = async name => client.callTool({ name, arguments:{} });
const data = async name => {
  const reply = await call(name);
  assert.equal(reply.isError, false);
  return JSON.parse(reply.content[0].text);
};
// Remote drains the meter at its own cadence. A newly announced slot order
// can be visible before the first nonempty sample for the moved source.
async function movedPeak() {
  for (let n = 0; n < 20; n++) {
    const reply = await call('get_levels');
    if (!reply.isError) {
      const packet = JSON.parse(reply.content[0].text);
      const { l, r } = packet.levels.in1;
      if (Math.abs(l + 6) < 0.3 && Math.abs(r + 12) < 0.3) return packet;
    }
    await delay(20);
  }
  assert.fail('Missing moved stereo source on MCP');
}

let browser, site, child;
try {
  browser = await chromium.launch({ channel: process.env.FW_BROWSER || 'chrome', headless: true });
  const page = await browser.newPage({ viewport: { width: 1440, height: 900 } });
  page.setDefaultTimeout(6000);
  const exceptions = [];
  page.on('pageerror', e => exceptions.push(e.message));
  await client.connect(transport);
  const tools = await client.listTools();
  assert.equal(tools.tools.length, 3);
  assert.ok(tools.tools.every(tool => tool.annotations.readOnlyHint));
  const server = createServer().listen(0,'127.0.0.1');
  await once(server,'listening');
  const { port } = server.address();
  await new Promise(resolve => server.close(resolve));
  child = spawn(probe, [String(port), '--steps'], {
    cwd: fileURLToPath(base), windowsHide:true, stdio:['pipe','pipe','inherit'], timeout:45000
  });
  // Pace the synthetic fixture on its private stdin. The actual Hydra socket
  // still receives only authentication and a meter subscription.
  const advance = () => child.stdin.write('+');
  const exit = once(child, 'exit');
  for await (const line of createInterface({ input: child.stdout })) {
    if (!line.startsWith('READY ')) continue;
    site = await startLocal({ hydra: { port, code: line.slice(6) }, allowMcp:true });
    await page.goto(site.url);
    await page.locator('.strip[data-id="in2"] .strip-head').click();
    advance();
    await page.waitForSelector('.warning:has-text("独听")');
    const summary = await data('get_mix');
    assert.equal(summary.mode, 'hydra');
    assert.equal(summary.channels.length, 16);
    assert.ok(summary.warnings.some(w => w.kind === 'soloConflict'));
    assert.doesNotMatch(JSON.stringify(summary), /Voice|Playback|Virtual 2|Lab/);
    await page.locator('[data-action="graph"]').click();
    advance();
    await page.waitForSelector('[data-node="in1"][aria-pressed="true"]:has-text("Renamed")');
    const routes = await data('trace_routes');
    assert.ok(routes.routes.some(edge => edge.from === 'in1' && edge.to === 'bus.B1'));
    const packet = await movedPeak();
    assert.equal(packet.audio, false);
    advance();
    await page.waitForSelector('.review-feeds:has-text("V1")');
    const recalled = await data('trace_routes');
    assert.ok(recalled.warnings.some(w => w.kind === 'feedsChanged' && w.id === 'bus.B1'));
    assert.deepEqual(recalled.routes.filter(edge => edge.to === 'bus.B1').map(edge => edge.from), ['in2']);
    assert.doesNotMatch(JSON.stringify(recalled), /Playback|Renamed|Hydra Virtual/);
    advance();
    await page.waitForSelector('#workspace.empty');
    assert.equal((await call('get_mix')).isError,true);
  }
  assert.equal((await exit)[0],0);
  assert.ok(site);
  assert.deepEqual(exceptions,[]);
  console.log('Native Windows peer, browser inspector and MCP client agreed on the channel move and scene recall. Disconnect cleared both views.');
} finally {
  if (child?.exitCode === null) child.kill();
  await client.close();
  await site?.close();
  await browser?.close();
}
