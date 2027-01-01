// SPDX-License-Identifier: AGPL-3.0-only
import assert from 'node:assert/strict';
import { listenerCompareChecks } from './listener_compare_checks.mjs';

export async function signalChecks(page) {
  const click = key=>page.locator('[data-action="'+key+'"]').first().click();
  const tab = async id=>{
    await click('signals');
    await page.click('[data-action="signal-tab"][data-id="'+id+'"]');
    assert.ok(await page.locator('#studio-panel').evaluate(el=>el.scrollWidth<=el.clientWidth+1));
  };
  const last = ()=>page.evaluate(()=>window.traffic.at(-1));
  await page.setViewportSize({width:800,height:560});
  const picker=page.locator('[data-listener-bus]');
  const row=id=>page.locator('[data-listener-input="'+id+'"]');
  const sent=()=>page.evaluate(()=>window.traffic.length);
  await page.locator('.strip[data-id="bus.A2"] .strip-head').click();
  await click('details');
  const stopped=await sent();
  await click('listener-routes');
  assert.equal(await picker.inputValue(),'bus.A2');
  assert.equal(await page.locator('[data-listener-input]').count(),4);
  assert.match(await row('in1').innerText(),/未连接[\s\S]*不可判/);
  await page.keyboard.press('Escape');
  assert.equal(await sent(),stopped);
  await click('probe');
  await tab('alignTitle');
  await page.fill('[data-offset="0"]','251');
  await click('align-set');
  assert.equal(await page.isVisible('#form-error'),true);
  await page.fill('[data-offset="0"]','17');
  await click('align-set');
  assert.deepEqual((await last()).plan.syncMs,[17,0]);
  assert.match(await page.locator('[data-delay="0"]').innerText(),/17 ms/);
  await page.keyboard.press('Escape');
  await click('lang');
  await tab('alignTitle');
  assert.equal(await page.locator('[data-offset="0"]').inputValue(),'17');
  await click('align-zero');
  assert.equal((await last()).plan.syncMs,undefined);
  await page.keyboard.press('Escape');
  await click('lang');
  await tab('snapshots');
  await page.check('[data-snapshot="in3:A1"]');
  await page.check('[data-snapshot="bus.A2"]');
  await page.fill('#snap-name','会议');
  await click('snap-save');
  assert.match(await page.locator('#snap-list').innerText(),/仅本轮/);
  assert.equal(await page.evaluate(()=>localStorage.getItem('fw.studio.levels.v1')),null);
  await page.keyboard.press('Escape');
  await page.click('.strip[data-id="in3"] .strip-head');
  await page.evaluate(()=>{
    const slider=document.querySelector('input[data-field="send"][data-id="in3:A1"]');
    slider.value=-12;
    for (const type of ['input','change']) slider.dispatchEvent(new Event(type,{bubbles:true}));
  });
  const changed=await last();
  await tab('snapshots');
  assert.equal(await page.isChecked('[data-snapshot="in3:A1"]'),true);
  await click('snap-apply');
  assert.ok((await last()).plan.sends[4][0]>changed.plan.sends[4][0]);
  await page.evaluate(()=>document.querySelector('.strip[data-id="in1"] .mute').click());
  await click('snap-undo');
  const undo=await last();
  assert.deepEqual(undo.plan.sends[4],changed.plan.sends[4]);
  assert.deepEqual(undo.plan.sends[1],[0,0]);
  await page.keyboard.press('Escape');
  await page.click('.strip[data-id="in1"] .strip-head');
  await tab('holdTitle');
  assert.equal(await page.isChecked('#hold-global'),false);
  await page.selectOption('#hold-cough','Ctrl+F6');
  await click('hold-arm');
  assert.ok(await page.isVisible('#form-error'));
  await page.selectOption('#hold-cough','Ctrl+F7');
  await click('hold-arm');
  assert.deepEqual(await last(),{action:'hold',op:'arm',slot:1,run:1,epoch:1,talk:'Ctrl+F6',cough:'Ctrl+F7',global:false});
  const ack = (slot,conflict=false,epoch=1)=>page.evaluate(info=>window.respond({
    type:'hold',run:1,closed:true,...info
  }),{slot,conflict,epoch});
  await ack(1);
  await page.keyboard.press('Escape');
  await page.keyboard.down('Control');
  await page.keyboard.down('F6');
  await page.keyboard.down('F6');
  assert.equal(await page.evaluate(()=>window.traffic.filter(m=>m.op==='key').length),1);
  await page.keyboard.up('F6');
  assert.equal((await last()).down,false);
  for (const code of ['F6','F7']) {
    await page.keyboard.down(code);
    await page.evaluate(()=>{
      window.dispatchEvent(new Event('blur'));
      window.dispatchEvent(new Event('focus'));
    });
    const lost=await last();
    assert.equal(lost.op,'lost');
    // No physical key-up while outside. The browser repeats the same
    // physical key after focus returns, including with an empty held map.
    await page.keyboard.down(code);
    await page.keyboard.down(code);
    await page.keyboard.up(code);
    assert.deepEqual(await last(),lost);
    await page.keyboard.down(code);
    assert.equal((await last()).down,true);
    await page.keyboard.up(code);
    assert.equal((await last()).down,false);
  }
  await page.keyboard.up('Control');
  await click('hold-status');
  await click('hold-clear');
  assert.equal((await last()).op,'clear');
  await ack(0);
  await page.check('#hold-global');
  await click('hold-arm');
  assert.equal((await last()).global,true);
  await ack(1,true,2);
  assert.match(await page.locator('.signal-page').innerText(),/冲突/);
  await page.keyboard.press('F8');
  await page.waitForSelector('[data-action="probe"]');
  assert.equal((await last()).action,'stop');
  assert.equal(await page.locator('[data-action="hold-status"]').count(),0);
  await click('lang');
  await click('rehearse');
  await tab('byListener');
  const before=await sent();
  await picker.focus();
  await picker.selectOption('bus.A3');
  assert.match(await row('in2').innerText(),/Off[\s\S]*Exclude self/);
  assert.match(await row('in4').innerText(),/Exclude entire OBS return/);
  await picker.selectOption('bus.A4');
  assert.match(await row('in2').innerText(),/Original routing/);
  assert.match(await row('in3').innerText(),/Exclude self/);
  assert.ok(await picker.evaluate(el=>el===document.activeElement));
  await listenerCompareChecks(page);
  assert.equal(await sent(),before);
  await page.keyboard.press('Escape');
  await page.keyboard.press('F8');
  await page.waitForSelector('[data-action="probe"]');
  await page.close();
}
