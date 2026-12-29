// SPDX-License-Identifier: AGPL-3.0-only
// One disposable Studio page. Synthetic time keeps all sessions on identical
// 40 ms meter packets, independent of the host browser's refresh rate.
import assert from 'node:assert/strict';

export async function meterChecks(page, reportOnly = false) {
  await page.emulateMedia({reducedMotion:'no-preference'});
  await page.locator('[data-action="rehearse"]').first().click();
  await page.waitForFunction(()=>!!document.querySelector('.lights i'));
  const animations = await page.evaluateHandle(()=>document.querySelector('.lights').getAnimations({subtree:true}));
  await page.locator('[data-action="mixer"]').first().click();
  const motion = await animations.evaluate(items=>({
    started:items.length, remaining:items.filter(a=>a.playState!=='idle').length
  }));
  await animations.dispose();

  if (reportOnly && process.argv.includes('--path-open'))
    await page.locator('[data-action="signals"]').first().click();
  const results = await page.evaluate(async()=>{
    // Let the initial render finish before taking ownership of future frames.
    await new Promise(done=>requestAnimationFrame(()=>requestAnimationFrame(()=>done())));
    let now = performance.now()+5000;
    performance.now = ()=>now;
    let frames=[];
    window.requestAnimationFrame = fn=>frames.push(fn);
    const packets=Array.from({length:16},(_,k)=>({
      type:'levels',run:window.activeRun,resyncs:0,
      values:Array.from({length:9},(_,i)=>[-13-i-k,-15-i-k,false])
    }));
    const tick = packet=>{
      now+=40;
      window.respond(packet);
      const queue=frames;
      frames=[];
      for (const frame of queue) frame(now);
    };
    const visible = show=>{
      Object.defineProperty(document,'hidden',{configurable:true,value:!show});
      document.dispatchEvent(new Event('visibilitychange'));
    };
    const run = varying=>{
      const next=i=>tick(packets[varying?i%16:0]);
      for (let i=0;i<125;i++) next(i);
      const observer=new MutationObserver(()=>{});
      observer.observe(document.body,{attributes:true,childList:true,subtree:true,characterData:true});
      const css=CSSStyleDeclaration.prototype, write=css.setProperty;
      let writes=0;
      css.setProperty=function(name,...args) {
        if (name==='--extent') ++writes;
        return write.call(this,name,...args);
      };
      try {
        for (let i=0;i<250;i++) next(i);
        return {writes,mutations:observer.takeRecords().length};
      } finally {
        css.setProperty=write;
        observer.disconnect();
      }
    };
    const steady=run(false), moving=run(true);
    visible(false);
    const hidden=run(true);
    tick({...packets[0],resyncs:3});
    visible(true);
    const peak=()=>document.querySelector('[data-peak]').textContent;
    for (const frame of frames.splice(0)) frame(now);
    const empty=peak();
    tick(packets[0]);
    return {steady,moving,hidden,empty,fresh:peak(),sync:document.querySelector('#sync-count').textContent};
  });
  await page.close();
  if (reportOnly) {
    console.log(JSON.stringify({motion,...results}));
    return;
  }
  assert.ok(motion.started>0);
  assert.equal(motion.remaining,0,'Unmount cancels even infinite animations');
  assert.deepEqual(results.steady,{writes:0,mutations:0});
  assert.equal(results.moving.writes,250*9*2,'Keep both sides of every changing meter');
  assert.deepEqual(results.hidden,{writes:0,mutations:0});
  assert.equal(results.empty,'—','Wait for a new reading after returning');
  assert.notEqual(results.fresh,'—');
  assert.match(results.sync,/3$/,'Keep diagnostic counters while hidden');
}
