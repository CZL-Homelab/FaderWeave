// SPDX-License-Identifier: AGPL-3.0-only
#pragma once

namespace fw {
// This is injected only into the hidden, device-disabled self-test. It uses the
// shipping UI and the real audio thread with isolated sources and null outputs.
inline constexpr wchar_t smoke[] = LR"JS(
(async () => {
  const host = window.faderweave ?? window.chrome.webview;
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
    // On a fresh profile, operate directly on a send in the main canvas.
    click('graph');
    find('.graph-route [data-action="workflow"]').click();
    await wait(() => find('[data-patch="voiceColor"]'));
    find('[data-patch="voiceColor"]').click();
    await wait(() => find('.fx-card[data-kind="voiceColor"] [data-fx-xy]') &&
      document.querySelectorAll('.fx-arc').length===2);
    if (find('#workflow[open]')) throw Error();
    find('.fx-card [data-fx-action="delete"]').click();
    await wait(() => !find('.fx-card'));
    click('mixer');
    // Opt into the compatibility editor for the preset, recorder and
    // two-window focus tests. Only the disposable muted probe may run.
    click('strip-layout');
    click('strip-classic');
    find('#studio-panel [data-action="cancel-panel"]').click();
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
    await wait(() => find('[data-action="programme-toggle"]'));
    click('programme-toggle');
    const reading = name => parseFloat(find('[data-reading="'+name+'"]')?.textContent);
    await wait(() => Number.isFinite(reading('integrated')) && reading('truePeak') >= reading('sample'));
    click('programme-reset');
    if (Number.isFinite(reading('integrated'))) throw Error();
    await wait(() => Number.isFinite(reading('momentary')));
    click('programme-toggle');
)JS"
// Split the long WebView script at a statement boundary for MSVC's literal limit.
LR"JS(
    click('audition-open');
    click('audition-prepare');
    await wait(() => find('.audition [data-side="2"][aria-pressed="true"]'));
    const levels = [...document.querySelectorAll('.audition [data-matched]')].map(n=>parseFloat(n.textContent));
    if (levels.length!==3 || !(Math.max(...levels)-Math.min(...levels)<=0.5)) throw Error();
    for (const side of [3,1]) {
      const choice = () => find('.audition [data-side="'+side+'"]');
      choice().click();
      await wait(() => choice()?.getAttribute('aria-pressed') === 'true');
    }
    const preset = find('.audition [data-candidate]');
    preset.value = 'submix';
    preset.dispatchEvent(new Event('change',{bubbles:true}));
    const duck = find('.audition [data-duck]');
    const range = find('.audition [data-duck-range]');
    const room = find('.audition [data-room]');
    const echo = find('.audition [data-echo]');
    const echoTap = find('.audition [data-echo-tap]');
    const early = find('.audition [data-early]');
    const earlyTap = find('.audition [data-early-tap]');
    if (early.checked || !earlyTap.disabled || !find('.early-levels').hidden) throw Error();
    if (echo.checked || !echoTap.disabled || !find('.echo-levels').hidden) throw Error();
    const tap = find('.audition [data-room-tap]');
    if (room.checked || !tap.disabled || !find('.room-levels').hidden) throw Error();
    if (duck.checked || !range.disabled || range.value!=='full') throw Error();
    const useEQ = () => {
      range.value='mid500';
      range.dispatchEvent(new Event('input',{bubbles:true}));
      if (find('[data-duck-shape]').hidden || find('[data-duck-result]')) throw Error();
    };
    duck.click();
    find('.audition [data-protect]').click();
    const level = find('.audition [data-fader="0"] select');
    level.value = 'independent';
    level.dispatchEvent(new Event('input',{bubbles:true}));
    const slider = find('.audition [data-fader="0"] input');
    slider.value = '8';
    slider.dispatchEvent(new Event('input',{bubbles:true}));
)JS"
// Split the script at compile time to stay within MSVC's limit per wide literal.
LR"JS(
    click('audition-prepare');
    await wait(() => find('.submix-results') && find('.audition [data-side="3"]').textContent.includes('240'));
    if (!(parseFloat(find('[data-duck-result] b').textContent)>0)) throw Error();
    useEQ();
    room.click();
    echo.click();
    early.click();
    click('audition-prepare');
    await wait(() => find('.submix-results') && find('.audition [data-side="3"]').textContent.includes('240'));
    if (!(parseFloat(find('[data-duck-result] b').textContent)>0)) throw Error();
    if (!find('[data-duck-result]').textContent.includes('500 Hz')) throw Error();
    if (!find('[data-room-result] b').textContent.includes('dBFS')) throw Error();
    if (!find('[data-echo-result] b').textContent.includes('dBFS')) throw Error();
    if (!find('[data-early-result] b').textContent.includes('dBFS')) throw Error();
    find('.audition [data-side="3"]').click();
)JS"
LR"JS(
    await wait(() => find('.audition [data-side="3"][aria-pressed="true"]'));
    const listener = find('.audition [data-listener]');
    const chooseListener = value => {
      listener.value = String(value);
      listener.dispatchEvent(new Event('input',{bubbles:true}));
      if (find('.submix-results')) throw Error();
    };
    for (const id of [3,4]) {
      chooseListener(id);
      if (duck.checked || !range.disabled || range.value!=='full') throw Error();
      duck.click();
      useEQ();
      if (room.checked || !tap.disabled) throw Error();
      room.click();
      if (echo.checked || !echoTap.disabled) throw Error();
      echo.click();
      if (early.checked || !earlyTap.disabled) throw Error();
      early.click();
      if (!find('[data-early-level="'+(id-2)+'"]').disabled) throw Error();
      if (!find('[data-echo-level="'+(id-2)+'"]').disabled) throw Error();
      if (id===4) {
        echoTap.value='pre';
        echoTap.dispatchEvent(new Event('input',{bubbles:true}));
      }
      if (!find('[data-room-level="'+(id-2)+'"]').disabled) throw Error();
      tap.value='pre';
      tap.dispatchEvent(new Event('input',{bubbles:true}));
      const blocked = [...document.querySelectorAll('.audition [data-excluded] select:disabled')];
      if (blocked.length!==2 || blocked[0].parentElement.dataset.fader!==String(id-2) ||
          blocked[1].parentElement.dataset.fader!=='3' || !find('.audition [data-protect]').disabled) throw Error();
      click('audition-prepare');
      await wait(() => find('.submix-results'));
      if (!find('[data-duck-result]').textContent.includes('500 Hz')) throw Error();
      if (!find('[data-room-result] b').textContent.includes('dBFS')) throw Error();
      if (!find('[data-echo-result] b').textContent.includes('dBFS')) throw Error();
      if (!find('[data-early-result] b').textContent.includes('dBFS')) throw Error();
    }
    // Keep the A4 guest result open while the first pad mutes the phone.
    // That mix revision must retire the old result before another comparison.
    click('deck');
    await wait(() => find('[data-node="in2"] .node-flag') && find('.audition[data-state="changed"]'));
    if (find('.submix-results') || find('.audition [data-side]')) throw Error();
    chooseListener(2);
    if (!room.checked || tap.value!=='post') throw Error();
    if (!echo.checked || echoTap.value!=='post') throw Error();
    if (!early.checked || earlyTap.value!=='post') throw Error();
    if (!duck.checked || range.value!=='mid500' || !find('.audition [data-protect]').checked || slider.value!=='8') throw Error();
    find('.audition [data-reset-submix]').click();
    if (find('.audition [data-room]').checked || !find('.room-levels').hidden) throw Error();
    if (find('.audition [data-echo]').checked || !find('.echo-levels').hidden) throw Error();
    if (find('.audition [data-early]').checked || !find('.early-levels').hidden) throw Error();
    if (find('.submix-results') || find('.audition [data-protect]').checked || find('.audition [data-duck]').checked) throw Error();
    click('audition-close');
    if (find('.audition')) throw Error();
    if (!window.faderweave) {
      // Both hidden pads and Studio use the real WebView2 transport.
      // Require a fresh navigation after the original editor has closed.
      if (find('[data-node="in3"] .node-flag')) throw Error();
      click('workflow');
      find('#wf-scope').value='bus.A1';
      find('#wf-scope').dispatchEvent(new Event('change',{bubbles:true}));
      find('#wf-preset').value='sixband';
      find('[data-wf="preset"]').click();
      find('[data-wf-band="n3"]').click();
      find('[data-wf="panel"]').click();
      find('[data-wf="close"]').click();
      await wait(() => find('#workflow[open] .wf-selected[data-wf-node="n3"]') &&
        find('#wf-scope').value==='bus.A1' && find('.wf-param[tabindex="-1"] [data-wf-number="1"]'));
      find('[data-wf="close"]').click();
      await wait(() => find('[data-node="in3"] .node-flag'));
    }
    click('stop-engine');
    await wait(() => find('[data-action="probe"]'));
)JS"
LR"JS(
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
    find('[data-global-key]').click();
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
    await wait(() => find('#alerts .warning[data-action="macros"]'));
    host.postMessage('test-tray-toggle');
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

// Exercise the real local layout protocol in the disposable profile. On
// Windows first wait for two independent peaks and a timed worker interval.
inline constexpr wchar_t padSmoke[] = LR"JS(
(() => {
  const find = selector => document.querySelector(selector);
  function add(id,field) {
    const source=find('#source');
    source.value=id;
    source.dispatchEvent(new Event('change',{bubbles:true}));
    find('#kind').value=field;
    find('[data-edit="add"]').click();
  }
  let step=0, ticks=0;
  const timer=setInterval(()=>{
    if (++ticks > 100) return clearInterval(timer);
    if (document.body.dataset.mode !== 'probe') return;
    if (step === 0 && find('[data-bank="panel"]')) {
      ++step;
      find('[data-bank="panel"]').click();
    } else if (step === 1 && find('[data-panel="edit"]')) {
      ++step;
      find('[data-panel="edit"]').click();
    } else if (step === 2 && find('#source')) {
      ++step;
      add('in2','mute');
      if (!window.faderweave) {
        add('in2','stereo');
        add('studio','load');
      }
      find('[data-panel="save"]').click();
    } else if (step === 3 && find('.quick [data-cmd="mute"]')) {
      if (!window.faderweave && (!find('[data-field="load"] .peak span')?.textContent.includes('%') ||
          [...document.querySelectorAll('.stereo span')].filter(el=>el.textContent.includes('dBFS')).length!==2)) return;
      ++step;
      if (!find('#compact').hidden) find('#compact').click();
    } else if (step === 4 && (find('#compact').hidden || document.body.classList.contains('compact'))) {
      ++step;
      if (window.faderweave) clearInterval(timer);
      find('.quick[data-id="in2"] [data-cmd="mute"]').click();
    } else if (step === 5 && find('#source')?.value.startsWith('x')) {
      ++step;
      add(find('#source').value,'param1');
      find('[data-panel="save"]').click();
    } else if (step === 6 && find('[data-field="param1"] [data-locate]')) {
      ++step;
      find('[data-field="param1"] [data-locate]').click();
    } else if (step === 7) {
      if (find('main[inert]')) ++step;
      else find('#lock').click();
    } else if (step === 8 && find('#peer:not([hidden])')) {
      clearInterval(timer);
      find('#peer').click();
    }
  },50);
})();
)JS";

// Only the Windows hidden synthetic test creates a third controller.
inline constexpr wchar_t secondPadSmoke[] = LR"JS(
(() => {
  const find = selector => document.querySelector(selector);
  let step=0, ticks=0;
  const timer=setInterval(()=>{
    if (++ticks>100) return clearInterval(timer);
    if (document.body.dataset.mode!=='probe') return;
    if (!step && find('[data-panel=edit]') && !find('article') && !find('main[inert]')) {
      ++step;
      find('[data-panel=edit]').click();
    } else if (step===1 && find('#source')) {
      ++step;
      // Exercise the bounded, longer layout envelope over the real bridge.
      for (const id of ['in3','in1','in2','in4','in5','bus.A1','bus.A2','bus.A3']) {
        find('#source').value=id;
        find('#source').dispatchEvent(new Event('change',{bubbles:true}));
        find('#kind').value=id==='in3' ? 'mute' : 'peak';
        find('[data-edit=add]').click();
        const name=find('li:last-child [data-edit=short]');
        name.value='Pad 2 '+id;
        name.dispatchEvent(new Event('input',{bubbles:true}));
      }
      find('[data-edit=size]').value='l';
      find('[data-edit=size]').dispatchEvent(new Event('change',{bubbles:true}));
      find('[data-panel=save]').click();
    } else if (step===2 && document.querySelectorAll('.quick').length===8 &&
        find('.quick[data-id="in3"][data-size=l] .caption strong')?.textContent==='Pad 2 in3') {
      clearInterval(timer);
      find('.quick[data-id="in3"] [data-cmd="mute"]').click();
    }
  },50);
})();
)JS";
} // namespace fw
