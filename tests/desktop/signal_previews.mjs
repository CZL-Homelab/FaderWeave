// SPDX-License-Identifier: AGPL-3.0-only
// Optional previews of the embedded bundle. All names, processes, endpoints
// and measurements here are synthetic. Never connect to the Windows host.
import assert from 'node:assert/strict';
import { fileURLToPath } from 'node:url';

export async function signalPreviews(page,folder,dev) {
  const click=key=>page.locator('[data-action="'+key+'"]').first().click();
  const tab=id=>page.click('[data-action="signal-tab"][data-id="'+id+'"]');
  const app=(state,enabled=false,waiting=false,choices=[])=>page.evaluate(info=>
    window.respond({type:'application',slot:2,run:1,review:1,...info}),{state,enabled,waiting,choices});
  const capture=async label=>{
    await page.mouse.move(1,1);
    await page.evaluate(()=>window.respond({type:'levels',run:1,resyncs:0,
      values:[[-19,-21,false],[-22,-23,false],[-14,-16,false],[-60,-60,false],[-11,-13,false],[-17,-18,false]]}));
    for (const [width,height] of [[1440,900],[800,560]]) {
      await page.setViewportSize({width,height});
      await page.waitForTimeout(70);
      const bounds=await page.evaluate(()=>{
        const root=document.querySelector('#studio-panel[open]') ?? document.querySelector('#bar');
        const clipped=[...root.querySelectorAll('button,select')].filter(el=>el.clientWidth &&
          (el.scrollWidth>el.clientWidth+2 || el.scrollHeight>el.clientHeight+2)).map(el=>el.dataset.action || el.id);
        return {clipped,width:root.scrollWidth-root.clientWidth,height:root.scrollHeight-root.clientHeight};
      });
      console.log(label,width,bounds);
      assert.ok(bounds.width<=2 && bounds.height<=2 && !bounds.clipped.length);
      await page.screenshot({path:fileURLToPath(new URL('stage3-'+label+'-zh-'+width+'.png',folder)),animations:'disabled'});
    }
    await page.setViewportSize({width:1440,height:900});
  };
  await click('devices');
  for (const [id,key,title] of [
    ['in1',dev('i',1),'主持麦克风'],['in2','a:932:123456','游戏'],['in3',dev('i',2),'伴奏'],
    ['bus.A1',dev('o',4),'耳机监听'],['bus.A2',dev('o',5),'会议通话']
  ]) {
    const row=page.locator('[data-slot="'+id+'"]');
    await row.locator('input').fill(title);
    await row.locator('select').selectOption(key);
  }
  await click('apply-devices');
  for (const id of ['in1:A1','in1:A2','in2:A1','in3:A1','in3:A2'])
    await page.click('.strip [data-id="'+id+'"]');
  await click('run-audio');
  await click('confirm-start');
  await app('original');
  await page.click('.strip[data-id="in1"] .strip-head');
  await capture('entry');
  await click('signals');
  await click('signal-read');
  await page.evaluate(()=>window.respond({...window.traffic.at(-1),type:'playback',state:'muted'}));
  await capture('002');
  await tab('appTitle');
  await app('review',true,true,['Demo.exe · PID 201','Demo.exe · PID 202']);
  await capture('003');
  await app('original');
  await tab('holdTitle');
  await page.selectOption('#hold-cough','Ctrl+F7');
  await capture('004');
  await tab('snapshots');
  for (const key of ['in1','in3:A1','in3:A2','bus.A2']) await page.check('[data-snapshot="'+key+'"]');
  await page.fill('#snap-name','开会 · 轻声伴奏');
  await click('snap-save');
  await page.keyboard.press('Escape');
  await page.click('.strip[data-id="in3"] .strip-head');
  await page.evaluate(()=>{
    for (const [id,value] of [['in3:A1',-12],['in3:A2',-18]]) {
      const slider=document.querySelector('input[data-field="send"][data-id="'+id+'"]');
      slider.value=value;
      for (const type of ['input','change']) slider.dispatchEvent(new Event(type,{bubbles:true}));
    }
  });
  await click('signals');
  await tab('snapshots');
  await page.uncheck('[data-snapshot="in3:A2"]');
  await capture('005');
  await tab('alignTitle');
  await page.fill('[data-offset="0"]','17');
  await click('align-set');
  await capture('006');
  await page.close();
}
