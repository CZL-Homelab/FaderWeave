// SPDX-License-Identifier: AGPL-3.0-only
import { cleanMacros } from './macros.mjs';
import { platform } from './host.mjs';

// Only canonical chords and a single unambiguous mute slot cross the bridge.
// Macro text, endpoint identities and button titles stay in the renderer.
export function globalShortcuts({model, state, post, fire, refresh}) {
  let epoch = 0, serial = 0, lastBank = '', lastMute = false;
  let recording = false, dispatching = false;
  let keys = [], active = null, toggle = '', slot = 0;
  const running = () => !model.live && model.inUse && state.phase === 'running';
  // Scenes keep the choice, so they still work on a host with system shortcuts.
  const optedIn = () => platform.shortcuts ? cleanMacros(model.mix).filter(b=>b.global) : [];
  const assigned = button => button.bindings.every(([,target])=>target);
  // Endpoint credentials are checked by cleanMacros before dispatch.
  // The registered key and mute slot stay valid across a reviewed swap.
  const registration = buttons => JSON.stringify(buttons.map(({key,request})=>[key,request]));
  function reset() {
    lastBank = '';
    keys = [];
    active = null;
    state.busy = [];
    state.globalCount = 0;
    state.unassignedKeys = false;
    state.checkingKeys = false;
  }
  function report(ack) {
    const muted = slot ? model.mix.inputs[slot-1].mute : false;
    if (!ack && lastMute === muted) return;
    lastMute = muted;
    post({action:'keyState',run:state.run,epoch,muted,...(ack ? {serial:ack} : {})});
  }
  function sync(force = false) {
    if (!running()) { reset(); return; }
    if (dispatching) return;
    const requested = recording ? [] : optedIn();
    const selected = requested.filter(assigned);
    state.unassignedKeys = requested.length > selected.length;
    if (!selected.length && !keys.length) return;
    const bank = registration(selected);
    if (!force && lastBank === bank) { report(); return; }
    lastBank = bank;
    keys = selected.map(b=>b.key);
    state.checkingKeys = keys.length > 0;
    active = null;
    state.globalCount = 0;
    state.busy = [];
    const toggles = selected.filter(b=>/^Strip\[\d\]\.MUTE\+=1;$/.test(b.request));
    const mic = toggles.length === 1 ? toggles[0] : null;
    slot = mic ? Number(mic.bindings[0][0].slice(2)) : 0;
    toggle = mic?.key ?? '';
    lastMute = slot ? model.mix.inputs[slot-1].mute : false;
    post({action:'hotkeys',run:state.run,epoch:++epoch,keys,toggle,slot,muted:lastMute});
  }

  function receive(data) {
    if (!running() || data.run !== state.run || data.epoch !== epoch || recording) return;
    if (data.type === 'hotkeys') {
      // The desktop can add or remove a key later in the same registration.
      if (!Array.isArray(data.active) || !keys.length) return;
      active = new Set(keys.filter(key=>data.active.includes(key)));
      state.checkingKeys = false;
      state.busy = keys.filter(key=>!active.has(key));
      state.globalCount = active.size;
      refresh();
      return;
    }
    if (data.type !== 'hotkey' || !Number.isSafeInteger(data.serial) || data.serial <= serial ||
        !Number.isSafeInteger(data.time) || Math.abs(Date.now()-data.time) > 1500) return;
    const selected = optedIn().filter(assigned);
    if (!keys.length || registration(selected) !== lastBank) return;
    // The tray works while the desktop still asks the user about the keys.
    if (data.tray ? !toggle || data.key !== toggle : !active?.has(data.key)) return;
    const button = selected.find(b=>b.key === data.key);
    if (!button) return;
    serial = data.serial;
    dispatching = true;
    // apply() posts the new audio matrix synchronously, even with frames paused.
    try { fire(button); } finally { dispatching = false; }
    report(serial);
  }

  return {
    sync, receive, reset,
    state(key) {
      if (!running() || !keys.includes(key)) return 'idle';
      return !active ? 'waiting' : active.has(key) ? 'active' : 'busy';
    },
    edit(value) { recording = value; sync(); },
    retry() { sync(true); }
  };
}
