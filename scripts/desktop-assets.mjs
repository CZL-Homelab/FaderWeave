// SPDX-License-Identifier: AGPL-3.0-only
// A closed set of resources inside the executable. No file server, development
// paths or editable scripts in the directory from which the user runs the app.
import { mkdirSync, readFileSync, writeFileSync } from 'node:fs';
import { createHash } from 'node:crypto';
import { fileURLToPath } from 'node:url';
import { buildInfo } from './build-info.mjs';
import { resolve, extname } from 'node:path';
import { buildAppleIcon, buildIcon, trayIcons } from './desktop-icon.mjs';

// The build system selects an isolated working directory. No path parameters.
if (process.argv.length !== 2) throw Error('The asset builder does not accept arguments');
const folder = resolve('resources');
const root = new URL('../', import.meta.url);
const { version, channel, source, commit } = buildInfo(fileURLToPath(root), process.env.FW_BUILD_CHANNEL);
const numeric = version.split('-')[0].replaceAll('.',',') + ',0';
const metadata = `<meta name="fw-build" content="${version}" data-channel="${channel}" data-source="${source}" data-commit="${commit}">`;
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
  'apps/console/app.mjs', 'apps/console/ui.mjs', 'apps/console/graph.mjs', 'apps/console/numeric-entry.mjs',
  'apps/console/i18n.mjs', 'apps/console/live.mjs', 'apps/studio/studio.mjs',
  'apps/studio/studio.css', 'apps/studio/view.mjs', 'apps/studio/messages.mjs',
  'apps/studio/alignment.mjs', 'apps/studio/snapshots.mjs', 'packages/routes/snapshots.mjs',
  'apps/studio/holds.mjs', 'apps/studio/follow.mjs', 'apps/studio/signals.mjs', 'apps/studio/signals.css',
  'apps/studio/send-preview.mjs', 'apps/studio/send-preview-panel.mjs',
  'apps/studio/macros.mjs', 'apps/studio/macros.css', 'apps/studio/import.mjs',
  'apps/studio/devices.mjs', 'apps/studio/devices.css', 'apps/studio/media.mjs',
  'packages/routes/media-source.mjs',
  'apps/studio/shortcuts.mjs', 'apps/studio/host.mjs',
  'apps/studio/strip-view.mjs', 'apps/studio/strip-view.css',
  'apps/studio/interview.mjs', 'apps/studio/listener-routes.mjs', 'apps/studio/control.mjs', 'apps/console/graph-workspace.css',
  'third_party/comfyui/selectionIntent.js', 'third_party/comfyui/layoutMath.js', 'third_party/litegraph/marquee.js', 'third_party/litegraph/slots.js',
  'apps/studio/canvas-journal.mjs', 'apps/studio/canvas-labels.mjs', 'apps/studio/canvas-marquee.mjs', 'apps/studio/channel-sizing.css',
  'apps/studio/canvas-board.mjs', 'apps/studio/canvas-render-budget.mjs', 'apps/studio/canvas-cables.mjs', 'apps/studio/canvas-edit.mjs',
  'apps/studio/canvas-frames.mjs', 'apps/studio/canvas-frames.css', 'apps/studio/canvas-history.mjs',
  'third_party/comfyui/arrange.js', 'third_party/comfyui/cornerResize.js', 'third_party/comfyui/selectionResize.js', 'third_party/comfyui/snapSolver.js',
  'third_party/comfyui/edgePan.js', 'third_party/comfyui/minimap.js',
  'apps/studio/canvas-camera.mjs', 'third_party/litegraph/navigation.js',
  'apps/studio/canvas-sizing.mjs', 'apps/studio/canvas-sizing.css', 'apps/studio/canvas-toolbox.mjs', 'apps/studio/canvas-toolbox.css',
  'apps/studio/canvas-widget.mjs', 'apps/studio/canvas-widget.css', 'apps/studio/canvas-model.mjs',
  'apps/studio/canvas-knots.mjs', 'apps/studio/canvas-wires.mjs', 'apps/studio/canvas-link-visibility.mjs', 'apps/studio/canvas-cables.css',
  'apps/studio/canvas-map.mjs', 'apps/studio/canvas-map.css',
  'apps/studio/canvas-guides.mjs', 'apps/studio/canvas-navigation.mjs', 'apps/studio/canvas-navigation.css',
  'apps/studio/canvas-templates.mjs', 'apps/studio/template-library.mjs', 'apps/studio/template-dialog.mjs',
  'apps/studio/template-revisions.mjs', 'apps/studio/canvas-style.mjs', 'apps/studio/canvas-style.css',
  'apps/studio/patch-menu.mjs', 'apps/studio/patch-menu.css', 'apps/studio/canvas-library.mjs', 'apps/studio/canvas-library.css', 'apps/studio/canvas-find-nodes.mjs', 'apps/studio/canvas-find-dialog.mjs', 'apps/studio/canvas-find-dialog.css', 'apps/studio/canvas-reroute-draft.mjs', 'apps/studio/canvas-anchored-draft.mjs', 'apps/studio/graph-tools.mjs',
  'apps/studio/workflow.mjs', 'apps/studio/workflow.css', 'apps/studio/workflow-host.mjs', 'apps/studio/curves.mjs', 'apps/studio/recorder.mjs',
  'apps/studio/plan-receipt.mjs', 'apps/studio/stem-selection-review.mjs',
  'apps/studio/mic-sharing.mjs', 'apps/studio/programme.mjs', 'apps/studio/programme.css',
  'apps/studio/audition.mjs', 'apps/studio/submix.mjs', 'apps/studio/ambience.mjs',
  'packages/routes/workflow.mjs', 'third_party/litegraph/order.js', 'third_party/litegraph/groups.js',
  'apps/studio/remote.mjs', 'apps/studio/remote.css', 'third_party/nayuki/qrcodegen.js',
  'apps/studio/deck.html', 'apps/studio/deck.css', 'apps/studio/deck.mjs',
  'apps/studio/panel-layout.mjs', 'apps/studio/panel-owner.mjs', 'apps/studio/panel-view.mjs',
  'apps/studio/panel-fields.mjs',
  'apps/studio/voicemeeter.mjs', 'apps/studio/voicemeeter-fx.mjs', 'apps/studio/import.css',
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
const tray = ['plain = 1'];
if (process.platform === 'win32') {
  for (const [name, bytes] of trayIcons()) {
    const id = tray.length + 1;
    tray.push(`${name} = ${id}`);
    put(`tray-${name}.ico`, bytes);
    resources.push(`${id} ICON "tray-${name}.ico"`);
    digest.update(bytes);
  }
}
for (const [i, path] of files.entries()) {
  const id = i + 101;
  let body = readFileSync(new URL(path, root), 'utf8').replaceAll('\r\n','\n');
  if (i === 0) {
    body = body.replace('data-mode="demo"', 'data-mode="studio"')
      .replace('</head>', '  ' + metadata + '\n  <link rel="stylesheet" href="/apps/studio/studio.css">\n</head>');
    if (!body.includes('data-mode="studio"') || !body.includes(metadata)) throw Error('Desktop entry point changed');
  }
  put(id + '.bin', body);
  digest.update(body);
  resources.push(`${id} RCDATA "${id}.bin"`);
  table.push(`    {L"/${i ? path : ''}", L"${types[extname(path)] ?? 'text/plain'}", ${id}}`);
}
put('assets.hpp', `#pragma once
namespace TrayIcons { inline constexpr unsigned ${tray.join(', ')}; }
struct Asset { const wchar_t* path; const wchar_t* mime; unsigned id; };
inline constexpr Asset bundle[] = {
${table.join(',\n')}
};
`);
const hash = digest.digest('hex');
resources.push('// ' + hash, `
1 VERSIONINFO
  FILEVERSION ${numeric}
  PRODUCTVERSION ${numeric}
  FILEFLAGSMASK 0x3fL
  FILEFLAGS ${version.endsWith('-dev') || channel==='preview' ? 'VS_FF_PRERELEASE' : '0'}
  FILEOS VOS_NT_WINDOWS32
  FILETYPE VFT_APP
BEGIN
  BLOCK "StringFileInfo"
  BEGIN
    BLOCK "040904b0"
    BEGIN
      VALUE "Comments", "${channel} ${source} ${commit || 'unknown'}"
      VALUE "FileDescription", "FaderWeave - Windows audio mixer"
      VALUE "FileVersion", "${version}"
      VALUE "InternalName", "FaderWeave"
      VALUE "LegalCopyright", "FaderWeave contributors"
      VALUE "OriginalFilename", "FaderWeave.exe"
      VALUE "ProductName", "FaderWeave"
      VALUE "ProductVersion", "${version}"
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
put('bundle.qrc', `<RCC><!-- ${hash} --><qresource prefix="/studio">
${['app.ico', ...files.map((_, i) => i + 101 + '.bin')].map(file => `  <file>${file}</file>`).join('\n')}
</qresource></RCC>
`);
// The macOS linker takes them from an assembly file.
if (process.platform === 'darwin') {
  put('app.icns', buildAppleIcon());
  const ids = files.map((_, i) => i + 101);
  put('bundle.S', `// ${hash}\n.section __TEXT,__const
${ids.map(id => `L${id}:\n  .incbin "${id}.bin"\nE${id}:`).join('\n')}
.section __DATA,__const
.globl _fw_bundle
.p2align 3
_fw_bundle:
${ids.map(id => `  .quad L${id}, E${id}`).join('\n')}
`);
}
