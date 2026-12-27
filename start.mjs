// SPDX-License-Identifier: AGPL-3.0-only
import { parseArgs } from 'node:util';
import { spawn } from 'node:child_process';
import { stdin, stdout } from 'node:process';
import { validatePort } from './adapters/hydra/client.mjs';
import { startLocal } from './services/local.mjs';

function restoreConsole() {
  if (!stdin.isRaw || stdin.destroyed) return;
  stdin.pause();
  // A detached Windows pseudo-terminal can close its handle before the
  // process receives EOF. There is then no terminal left to restore.
  const onError = error => {
    if (!['EPERM','EBADF','ENOTTY'].includes(error.code)) throw error;
  };
  stdin.once('error', onError);
  stdin.setRawMode(false);
  stdin.off('error', onError);
}

function askCode() {
  if (!stdin.isTTY || !stdin.setRawMode) throw Error('Open a local terminal for the Hydra access code.');
  stdout.write('Hydra access code / 访问码 (hidden) > ');
  stdin.setRawMode(true);
  // On Windows returning to line input inside the data callback can keep
  // the console blocked until a second Enter. Restore it only when we exit.
  process.once('exit', restoreConsole);
  stdin.setEncoding('utf8');
  return new Promise((resolve, reject) => {
    let code = '';
    function read(chars) {
      for (const char of chars) {
        if ('\x03\x04\r\n'.includes(char)) {
          stdin.pause();
          stdin.off('data', read);
          stdout.write('\n');
          if (char === '\x03' || char === '\x04') reject(Error('Cancelled.'));
          else if (code.length !== 8) reject(Error('Expected an 8-character access code.'));
          else resolve(code);
          return;
        }
        if (char === '\x7f' || char === '\b') code = code.slice(0, -1);
        else if (/[a-z0-9]/i.test(char) && code.length < 9) code += char;
      }
    }
    stdin.on('data', read);
    stdin.resume();
  });
}

function openBrowser(url) {
  const [bin, args] = process.platform === 'win32'
    ? ['rundll32.exe', ['url.dll,FileProtocolHandler', url]]
    : [process.platform === 'darwin' ? 'open' : 'xdg-open', [url]];
  const proc = spawn(bin, args, { detached: true, windowsHide: true, stdio: 'ignore' });
  proc.on('error', () => console.error('Open the local URL above in your browser.'));
  proc.unref();
}

async function main() {
  const [major, minor] = process.versions.node.split('.').map(Number);
  if (typeof WebSocket !== 'function' || major < 22 || (major === 22 && minor < 14)) {
    throw Error('FaderWeave requires Node.js 22.14+ (24 LTS recommended).');
  }
  let values;
  try {
    ({ values } = parseArgs({ options: {
      hydra: { type: 'boolean' }, open: { type: 'boolean' }, help: { type: 'boolean' },
      'allow-mcp': { type: 'boolean' },
      port: { type: 'string' }, 'hydra-port': { type: 'string' }
    } }));
  } catch { throw Error('Unknown argument. Use node start.mjs --help.'); }
  if (values.help) {
    console.log('node start.mjs [--open] [--port <ui-port>] [--hydra [--hydra-port <port>] [--allow-mcp]]');
    console.log('Default: offline demo. Hydra mode is read-only and prompts locally for its access code.');
    return;
  }
  if (values['hydra-port'] && !values.hydra) throw Error('--hydra-port requires --hydra.');
  const port = values.port === undefined ? 0 : validatePort(Number(values.port));
  let hydra;
  if (values.hydra) {
    const upstream = validatePort(Number(values['hydra-port'] ?? 6981));
    if (upstream === port) throw Error('Use separate UI and Hydra ports.');
    hydra = { port: upstream, code: await askCode() };
  }
  const site = await startLocal({ port, hydra, allowMcp: values['allow-mcp'] });
  if (values['allow-mcp']) console.log('MCP · 允许读取匿名混音信息 / Anonymous local inspection enabled.');
  console.log(hydra ? 'Hydra · 只读 / Read only · Keep this local link private.' : 'FaderWeave · 离线演示 / Offline demo');
  console.log(site.url);
  console.log('Ctrl+C 退出 / Stop the local console');
  if (values.open) openBrowser(site.url);
  let stopping = false;
  const stop = async () => {
    if (stopping) return;
    stopping = true;
    if (hydra) stdin.pause();
    await site.close();
    process.exit(0);
  };
  if (hydra) {
    stdin.on('data', chars => {
      if (chars.includes('\x03') || chars.includes('\x04')) stop();
    });
    stdin.once('end', stop);
    stdin.resume();
  }
  process.once('SIGINT', stop);
  process.once('SIGTERM', stop);
  process.once('SIGHUP', stop);
}

main().catch(error => {
  if (error.code === 'EADDRINUSE') console.error('That UI port is in use. Omit --port to pick a free one.');
  else if (error.code === 'EEXIST') console.error('An MCP session file already exists. See docs/mcp.md before removing it.');
  else console.error(error.message);
  process.exitCode = 1;
});
