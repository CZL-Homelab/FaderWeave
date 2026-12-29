// SPDX-License-Identifier: AGPL-3.0-only
import assert from 'node:assert/strict';

export async function programmeChecks(page,screenshot) {
  const button = action=>page.locator('[data-action="'+action+'"]').first();
  const click = action=>button(action).click();
  const reading = key=>page.locator('[data-reading="'+key+'"]').textContent();
  const root = page.locator('.programme-meter');
  const commands = ()=>page.evaluate(()=>window.traffic.filter(item=>item.action==='programme'));
  assert.equal(await root.count(),0);
  await click('probe');
  await button('stop-engine').waitFor();
  assert.equal(await root.count(),0);
  await click('stop-engine');
  await click('rehearse');
  await root.waitFor();
  const {run,rehearsal,probe} = await page.evaluate(()=>window.traffic.filter(item=>item.action==='start').at(-1));
  assert.ok(rehearsal && probe);
  assert.deepEqual(await commands(),[]);
  await button('programme-toggle').press('Enter');
  const request = {action:'programme',run,epoch:1,enabled:true};
  assert.deepEqual(await commands(),[request]);
  const frame = {type:'programme',run,epoch:1,incomplete:false,ticks:30,
    sample:-2.2,truePeak:0.8,momentary:-19.4,shortTerm:-21.1,integrated:-21.2};
  const send = fields=>page.evaluate(data=>window.respond(data),{...frame,...fields});
  await send({ticks:3});
  assert.equal(await reading('sample'),'-2.2');
  assert.equal(await reading('momentary'),'—');
  await send({ticks:4});
  assert.equal(await reading('momentary'),'-19.4');
  assert.equal(await reading('shortTerm'),'—');
  await send({});
  assert.equal(await reading('shortTerm'),'-21.1');
  assert.equal(await reading('truePeak'),'+0.8');
  assert.equal(await root.evaluate(el=>el.classList.contains('over')),true);
  await send({ticks:29,integrated:0});
  await send({ticks:31,run:run-1,integrated:0});
  await send({ticks:31,integrated:'unknown'});
  assert.equal(await reading('integrated'),'-21.2');
  for (const lang of ['zh','en']) {
    if (lang==='en') await click('lang');
    for (const width of [1440,900,560]) {
      await page.setViewportSize({width,height:900});
      assert.ok(await root.evaluate(el=>el.scrollWidth <= el.clientWidth &&
        el.getBoundingClientRect().right <= innerWidth && [...el.querySelectorAll('dd,dt,button')]
          .every(cell=>cell.scrollWidth <= cell.clientWidth+1)));
    }
    await page.setViewportSize({width:1440,height:900});
    assert.equal(await reading('integrated'),'-21.2');
    await screenshot(page,'programme-'+lang);
  }
  await click('programme-reset');
  assert.deepEqual((await commands()).at(-1),{...request,epoch:2});
  await send({ticks:121});
  assert.equal(await reading('sample'),'—');
  await send({epoch:2,integrated:null,sample:null,truePeak:null,momentary:null,shortTerm:null});
  assert.equal(await reading('sample'),'−∞');
  assert.equal(await reading('integrated'),'Gated');
  const hidden = value=>page.evaluate(value=>{
    Object.defineProperty(document,'hidden',{value,configurable:true});
    document.dispatchEvent(new Event('visibilitychange'));
  },value);
  await hidden(true);
  await send({ticks:31,epoch:2});
  await hidden(false);
  assert.equal(await reading('integrated'),'—');
  await send({ticks:32,epoch:2});
  assert.equal(await reading('integrated'),'-21.2');
  await page.evaluate(()=>{
    const real = performance.now.bind(performance);
    performance.now = ()=>real()+1300;
    window.respond({type:'levels',run:window.activeRun,resyncs:0,
      values:Array.from({length:9},()=>[-30,-20,false])});
    performance.now = real;
  });
  assert.match(await root.innerText(),/interrupted/);
  assert.equal(await reading('sample'),'—');
  await send({ticks:33,epoch:2});
  assert.equal(await reading('integrated'),'-21.2');
  await send({incomplete:true,ticks:0,epoch:2});
  await send({ticks:34,epoch:2});
  assert.match(await root.innerText(),/Incomplete/);
  assert.equal(await reading('integrated'),'—');
  await click('programme-toggle');
  assert.deepEqual((await commands()).at(-1),{...request,epoch:3,enabled:false});
  assert.equal(await root.locator('dl').count(),0);
  await click('programme-toggle');
  await send({epoch:4,ticks:4});
  assert.equal(await reading('integrated'),'-21.2');
  assert.deepEqual(await page.evaluate(()=>window.traffic.map(m=>m.action)
    .filter(key=>!['start','stop','programme','hotkeys'].includes(key))),[]);
  await click('stop-engine');
  await button('rehearse').waitFor();
  assert.equal(await root.count(),0);
  await click('rehearse');
  await root.waitFor();
  assert.equal(await root.locator('dl').count(),0);
  await click('stop-engine');
  await page.close();
}
