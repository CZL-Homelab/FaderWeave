// SPDX-License-Identifier: AGPL-3.0-only
#pragma once

namespace fw {
// This is injected only into the hidden, device-disabled self-test. It uses the
// shipping UI and the real audio thread with isolated sources and null outputs.
inline constexpr wchar_t smoke[] = LR"JS(
(async () => {
  const host = window.faderweave ?? window.chrome.webview;
  // Only WebView2 offers system shortcuts and the tray mute that depends on them.
  const shortcuts = !window.faderweave;
  const find = selector => document.querySelector(selector);
  const click = action => find('[data-action="' + action + '"]').click();
  const wait = async test => {
    for (let n=0; n<120; ++n) {
      if (test()) return;
      await new Promise(resolve => setTimeout(resolve,50));
    }
    throw Error();
  };
  let step=1;
  try {
    await wait(() => find('[data-action="probe"]'));
    step=2;
    click('probe');
    await wait(() => find('[data-action="stop-engine"]') && find('[data-peak]')?.textContent.includes('dB'));
    // Load a real parallel program through the desktop bridge. Operate only
    // the disposable, muted probe and wait for the bus to re-prime.
    click('workflow');
    await wait(() => find('#wf-preset'));
    for (const id of ['podcast','sixband','stage','echo','room']) {
      find('#wf-preset').value=id;
      find('[data-wf="preset"]').click();
      await new Promise(resolve => setTimeout(resolve,60));
      if (!find('#workflow[open]') || !find('[data-wf-node="n2"]')) throw Error();
    }
    find('#wf-preset').value='parallel';
    find('[data-wf="preset"]').click();
    await wait(() => find('[data-wf-node="n3"]'));
    // An isolated host denies the recorder before showing a save dialog.
    find('#wf-scope').value='bus.A1';
    find('#wf-scope').dispatchEvent(new Event('change',{bubbles:true}));
    find('[data-wf=recorder]').click();
    find('[data-wf=rec-start]').click();
    await wait(() => find('.take-status[data-phase=failed]'));
    find('.wf-foot .take-status button').click();
    find('[data-wf="close"]').click();
    await new Promise(resolve => setTimeout(resolve,300));
    await wait(() => find('[data-action="stop-engine"]') &&
      parseFloat(find('[data-meter="bus.A2"] i')?.style.getPropertyValue('--extent'))>0);
    step=3;
    find('.strip[data-id="in1"] .mute').click();
    click('graph');
    await wait(() => find('[data-node="in1"] .node-flag') && find('.wire.gated'));
    step=4;
    click('stop-engine');
    await wait(() => find('[data-action="probe"]'));
    // Drive a second hidden WebView through its real, restricted transport.
    click('rehearse');
    await wait(() => document.querySelectorAll('.node').length === 9 && find('#graph-link'));
    click('deck');
    await wait(() => find('[data-node="in2"] .node-flag'));
    click('stop-engine');
    await wait(() => find('[data-action="probe"]'));
    step=5;
    click('import-vm');
    // Feed the file control entirely in memory. Route only input 8 to B3.
    const rows = Array.from({length:8}, (_, i) => {
      const attrs = 'index="' + (i+1) + '" dblevel="-6" mute="0"';
      return '<Strip ' + attrs + ' busb3="' + Number(i===7) + '"/><Bus ' + attrs + '/>';
    }).join('');
    const xml = '<VBAudioVoicemeeterSettings><VoiceMeeterParameters>' + rows +
      '</VoiceMeeterParameters></VBAudioVoicemeeterSettings>';
    const files = new DataTransfer();
    files.items.add(new File([xml], 'probe.xml', {type:'application/xml'}));
    const input = find('#vm-mix');
    input.files = files.files;
    input.dispatchEvent(new Event('change', {bubbles:true}));
    await wait(() => document.querySelectorAll('.vm-lane').length === 16);
    const buttons = new DataTransfer();
    const defs = '<VBAudioVoicemeeterMacroButtonMap><MacroButtonConfiguration>' +
      '<MacroButton type="1" key="59" ctrl="1"><MB_OnRequest>Strip[7].Mute=1;</MB_OnRequest>' +
      '<MB_OffRequest>Strip[7].Mute=0;</MB_OffRequest></MacroButton></MacroButtonConfiguration></VBAudioVoicemeeterMacroButtonMap>';
    buttons.items.add(new File([defs], 'test.xml', {type:'application/xml'}));
    const picker = find('#vm-buttons');
    picker.files = buttons.files;
    picker.dispatchEvent(new Event('change',{bubbles:true}));
    await wait(() => find('.vm-binding'));
    if (shortcuts) find('[data-global-key]').click();
    step=6;
    click('apply-import');
    await wait(() => document.querySelectorAll('.strip').length === 16);
    step=7;
    click('probe');
    const extent = id => parseFloat(find('[data-meter="' + id + '"] i')?.style.getPropertyValue('--extent'));
    await wait(() => find('[data-action="stop-engine"]') && document.querySelectorAll('.strip').length === 16 &&
      extent('in8') > 0 && extent('bus.B3') > 0 && extent('bus.A1') === 0);
    step=8;
    // Simulate the tray command while the WebView is hidden. No system
    // shortcut, notification icon or real audio endpoint exists in this test.
    if (shortcuts) {
      await wait(() => find('#alerts .warning[data-action="macros"]'));
      host.postMessage('test-tray-toggle');
    } else find('.strip[data-id="in8"] .mute').click();
    await wait(() => find('.strip[data-id="in8"] .mute[aria-pressed="true"]') &&
      extent('in8') > 0 && extent('bus.B3') === 0);
    step=9;
    click('stop-engine');
    await wait(() => find('[data-action="probe"]') && document.querySelectorAll('.strip').length === 16);
    host.postMessage('self-test-0');
  } catch {
    host.postMessage('self-test-' + step);
  }
})();
)JS";

// The control pad mutes the synthetic guest once it shows the rehearsal.
inline constexpr wchar_t padSmoke[] = LR"JS(
const timer=setInterval(()=>{
  const target=document.querySelector('[data-id="in2"] [data-cmd="mute"]');
  if (target && document.body.dataset.mode==='probe') {
    clearInterval(timer);
    target.click();
  }
},50);
)JS";
} // namespace fw
