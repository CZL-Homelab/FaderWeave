// SPDX-License-Identifier: AGPL-3.0-only
// The only module that knows which desktop host shows the interface. A host
// provides postMessage() and "message" events. Hosts other than WebView2 set
// window.faderweave with their name before any module runs.
import { describePlayer } from '../../packages/routes/media-source.mjs';

const custom = globalThis.window?.faderweave;

export const host = custom ?? globalThis.window?.chrome?.webview;

// What the host can do. A missing feature is hidden, never shown as an error.
// System shortcuts on Linux depend on the desktop, so that host reports them.
const hosts = {
  windows:{engine:'WASAPI',hydra:true,remote:true,shortcuts:true},
  linux:{engine:'PipeWire',hydra:false,remote:false,shortcuts:custom?.shortcuts === true},
  macos:{engine:'Core Audio',hydra:false,remote:false,shortcuts:true}
};
const name = custom ? custom.platform : 'windows';
if (!Object.hasOwn(hosts,name)) throw Error('Unknown desktop host');
// Static desktop features only. This never probes a codec or selects a file.
const player=name==='windows'?describePlayer({kind:'player',id:'m:player',file:true,https:true}):null;
export const platform = Object.freeze({name,...hosts[name],player});
