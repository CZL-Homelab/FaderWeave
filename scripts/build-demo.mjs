// SPDX-License-Identifier: AGPL-3.0-only
// A file:// demo for reviewers. No server, external assets or Hydra transport.
// The import map preserves module scopes. Only static named imports are used here.
import { mkdir, readFile, writeFile } from 'node:fs/promises';
import { posix } from 'node:path';
import { fileURLToPath, pathToFileURL } from 'node:url';

const root = new URL('../', import.meta.url);
const text = file => readFile(new URL(file, root), 'utf8');
const data = (type, content) => 'data:' + type + ';charset=utf-8;base64,' + Buffer.from(content).toString('base64');
const key = path => 'fw/' + path;
const modules = [
  'packages/routes/mix.mjs', 'packages/routes/demo.mjs', 'apps/console/app.mjs',
  'apps/console/graph.mjs', 'apps/console/ui.mjs', 'apps/console/i18n.mjs', 'apps/console/numeric-entry.mjs',
  'third_party/audiorouter/layout.mjs', 'third_party/audiorouter/related.mjs', 'third_party/audiorouter/motion.mjs'
];

export async function buildDemo() {
  const imports = {};
  for (const path of modules) {
    let code = await text(path);
    if (path === 'apps/console/app.mjs') {
      code = code.replace("import { listen } from './live.mjs';", "const listen = () => { throw Error('Offline demo'); };");
    }
    if (path === 'apps/console/ui.mjs') {
      for (const file of ['LICENSE', 'LICENSES/GPL-3.0-only.txt', 'THIRD_PARTY_NOTICES.md']) {
        const uri = data('text/plain', await text(file));
        code = code.replace(`href="/${file}"`, `download="${posix.basename(file)}" href="${uri}"`);
      }
    }
    code = code.replace(/^(import .*? from )'([^']+)';/gm, (_, prefix, from) => {
      const target = posix.join(posix.dirname(path), from);
      if (!modules.includes(target)) throw Error('Unknown offline import ' + target);
      return prefix + "'" + key(target) + "';";
    });
    imports[key(path)] = data('text/javascript', code);
  }

  const logo = data('image/svg+xml', await text('apps/console/mark.svg'));
  const themes = await text('apps/console/themes.css');
  const themeScript = await text('apps/console/theme.js');
  const css = await text('apps/console/style.css');
  const html = (await text('apps/console/index.html'))
    .replace('<head>', `<head>
  <!-- FaderWeave contributors, AGPL-3.0-only. Includes AudioRouter adaptations
       Copyright (C) 2026 Patrick Desjardins, GPL-3.0-only. See Help for license files. -->
  <meta http-equiv="Content-Security-Policy" content="default-src 'none'; img-src data:; script-src 'unsafe-inline' data:; style-src 'unsafe-inline'; connect-src 'none'; base-uri 'none'; form-action 'none'">`)
    .replaceAll('/apps/console/mark.svg', logo)
    .replace('<script src="/apps/console/theme.js"></script>', () => `<script>${themeScript}</script>`)
    .replace('<link rel="stylesheet" href="/apps/console/themes.css">', () => `<style>${themes}</style>`)
    .replace('<link rel="stylesheet" href="/apps/console/style.css">', () => `<style>${css}</style>`)
    .replace('<script type="module" src="/apps/console/app.mjs"></script>', () =>
      `<script type="importmap">${JSON.stringify({ imports })}</script>
  <script type="module">import 'fw/apps/console/app.mjs';</script>`);
  if (html.includes('src="/') || html.includes('href="/')) throw Error('Unbundled local assets');
  const target = new URL('dist/FaderWeave-Demo.html', root);
  await mkdir(new URL('dist/', root), { recursive: true });
  await writeFile(target, html, 'utf8');
  return target;
}

if (process.argv[1] && pathToFileURL(process.argv[1]).href === import.meta.url) {
  console.log(fileURLToPath(await buildDemo()));
}
