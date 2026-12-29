// SPDX-License-Identifier: AGPL-3.0-only
// A closed set of resources inside the executable. No file server, development
// paths or editable scripts in the directory from which the user runs the app.
import { mkdirSync, readFileSync, writeFileSync } from 'node:fs';
import { createHash } from 'node:crypto';
import { resolve, extname } from 'node:path';
import { buildAppleIcon, buildIcon } from './desktop-icon.mjs';

// The build system selects an isolated working directory. No path parameters.
if (process.argv.length !== 2) throw Error('The asset builder does not accept arguments');
const folder = resolve('resources');
const root = new URL('../', import.meta.url);
mkdirSync(folder, { recursive:true });
const put = (path, content) => {
  const file = resolve(folder, path);
  const bytes = Buffer.from(content);
  try { if (readFileSync(file).equals(bytes)) return; } catch {}
  writeFileSync(file, bytes);
};
const files = [
  'apps/console/index.html', 'apps/console/style.css', 'apps/console/mark.svg',
  'apps/console/theme.js', 'apps/console/themes.css',
  'apps/console/app.mjs', 'apps/console/ui.mjs', 'apps/console/graph.mjs',
  'apps/console/i18n.mjs', 'apps/console/live.mjs', 'apps/studio/studio.mjs',
  'apps/studio/studio.css', 'apps/studio/view.mjs', 'apps/studio/messages.mjs',
  'apps/studio/alignment.mjs', 'apps/studio/snapshots.mjs', 'packages/routes/snapshots.mjs',
  'apps/studio/holds.mjs', 'apps/studio/follow.mjs', 'apps/studio/signals.mjs', 'apps/studio/signals.css',
  'apps/studio/macros.mjs', 'apps/studio/macros.css', 'apps/studio/import.mjs',
  'apps/studio/devices.mjs', 'apps/studio/devices.css',
  'apps/studio/shortcuts.mjs', 'apps/studio/host.mjs',
  'apps/studio/interview.mjs', 'apps/studio/control.mjs', 'apps/console/graph-workspace.css',
  'apps/studio/workflow.mjs', 'apps/studio/workflow.css', 'apps/studio/workflow-host.mjs', 'apps/studio/curves.mjs', 'apps/studio/recorder.mjs',
  'apps/studio/programme.mjs', 'apps/studio/programme.css',
  'apps/studio/audition.mjs', 'apps/studio/submix.mjs', 'apps/studio/ambience.mjs',
  'packages/routes/workflow.mjs', 'third_party/litegraph/order.js',
  'apps/studio/remote.mjs', 'apps/studio/remote.css', 'third_party/nayuki/qrcodegen.js',
  'apps/studio/deck.html', 'apps/studio/deck.css', 'apps/studio/deck.mjs',
  'apps/studio/panel-layout.mjs', 'apps/studio/panel-owner.mjs', 'apps/studio/panel-view.mjs',
  'apps/studio/panel-fields.mjs',
  'apps/studio/voicemeeter.mjs', 'apps/studio/import.css',
  'packages/routes/preset-xml.mjs',
  'apps/studio/observer.mjs', 'packages/routes/mix.mjs', 'packages/routes/demo.mjs',
  'packages/routes/studio.mjs', 'adapters/hydra/client.mjs', 'adapters/hydra/protocol.mjs',
  'third_party/audiorouter/layout.mjs', 'third_party/audiorouter/related.mjs',
  'third_party/audiorouter/motion.mjs', 'LICENSE', 'LICENSES/GPL-3.0-only.txt',
  'LICENSES/WebView2.txt', 'THIRD_PARTY_NOTICES.md'
];
const types = { '.css':'text/css', '.html':'text/html', '.svg':'image/svg+xml', '.mjs':'text/javascript', '.js':'text/javascript' };
const digest = createHash('sha256');
const table = [];
const resources = ['#include <windows.h>', '1 ICON "app.ico"'];
const ico = buildIcon();
put('app.ico', ico);
digest.update(ico);
for (const [i, path] of files.entries()) {
  const id = i + 101;
  let body = readFileSync(new URL(path, root), 'utf8').replaceAll('\r\n','\n');
  if (i === 0) {
    body = body.replace('data-mode="demo"', 'data-mode="studio"')
      .replace('</head>', '  <link rel="stylesheet" href="/apps/studio/studio.css">\n</head>');
    if (!body.includes('data-mode="studio"')) throw Error('Desktop entry point changed');
  }
  put(id + '.bin', body);
  digest.update(body);
  resources.push(`${id} RCDATA "${id}.bin"`);
  table.push(`    {L"/${i ? path : ''}", L"${types[extname(path)] ?? 'text/plain'}", ${id}}`);
}
put('assets.hpp', `#pragma once
struct Asset { const wchar_t* path; const wchar_t* mime; unsigned id; };
inline constexpr Asset bundle[] = {
${table.join(',\n')}
};
`);
resources.push('// ' + digest.digest('hex'), `
1 VERSIONINFO
  FILEVERSION 0,9,0,0
  PRODUCTVERSION 0,9,0,0
  FILEFLAGSMASK 0x3fL
  FILEFLAGS VS_FF_PRERELEASE
  FILEOS VOS_NT_WINDOWS32
  FILETYPE VFT_APP
BEGIN
  BLOCK "StringFileInfo"
  BEGIN
    BLOCK "040904b0"
    BEGIN
      VALUE "FileDescription", "FaderWeave - Windows audio mixer"
      VALUE "FileVersion", "0.9.0-dev"
      VALUE "InternalName", "FaderWeave"
      VALUE "LegalCopyright", "FaderWeave contributors"
      VALUE "OriginalFilename", "FaderWeave.exe"
      VALUE "ProductName", "FaderWeave"
      VALUE "ProductVersion", "0.9.0-dev"
    END
  END
  BLOCK "VarFileInfo"
  BEGIN
    VALUE "Translation", 0x409, 1200
  END
END
`);
put('bundle.rc', resources.join('\n'));
// The Qt host embeds the same files under the same numbers.
put('bundle.qrc', `<RCC><qresource prefix="/studio">
${['app.ico', ...files.map((_, i) => i + 101 + '.bin')].map(file => `  <file>${file}</file>`).join('\n')}
</qresource></RCC>
`);
// The macOS linker takes them from an assembly file.
if (process.platform === 'darwin') {
  put('app.icns', buildAppleIcon());
  const ids = files.map((_, i) => i + 101);
  put('bundle.S', `.section __TEXT,__const
${ids.map(id => `L${id}:\n  .incbin "${id}.bin"\nE${id}:`).join('\n')}
.section __DATA,__const
.globl _fw_bundle
.p2align 3
_fw_bundle:
${ids.map(id => `  .quad L${id}, E${id}`).join('\n')}
`);
}
