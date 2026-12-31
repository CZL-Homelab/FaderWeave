// SPDX-License-Identifier: AGPL-3.0-only
import assert from 'node:assert/strict';

// In-memory host only. Start with a dry second send and a processed first
// send, just as after assigning a second microphone destination in the mixer.
export async function sendChecks(page,dev) {
  const get=s=>page.locator(s),action=k=>get('[data-action="'+k+'"]').first().click();
  const view=get('.viewport'), first=get('.fx-card[data-kind=gain]').first();
  const sink=get('.node.sink[data-node="bus.A2"]');
  const out=el=>el.locator('.fx-port[data-port=out]');
  const add=async kind=>{
    await get('.graph-route [data-action=workflow]').click();
    await get('.patch-menu [data-patch="'+kind+'"]').click();
  };
  const geometry=()=>page.evaluate(()=>Object.fromEntries([...document.querySelectorAll('.node,.fx-card,.fx-frame')].map(el=>{
    const pos=new DOMMatrix(el.style.transform);
    return [el.dataset.fxKey || el.dataset.node || 'frame',[el.offsetLeft+pos.e,el.offsetTop+pos.f,el.offsetWidth,el.offsetHeight]];
  })));
  const unchanged=async before=>{
    const after=await geometry();
    for (const [key,rect] of Object.entries(before)) assert.deepEqual(after[key],rect,key);
  };
  const camera=()=>view.evaluate(el=>{
    const board=el.querySelector('.board'),r=board.getBoundingClientRect(),v=el.getBoundingClientRect();
    return [r.x-v.x,r.y-v.y,document.querySelector('#zoom').textContent];
  });
  const settle=()=>page.evaluate(()=>new Promise(resolve=>requestAnimationFrame(()=>requestAnimationFrame(()=>resolve()))));
  await action('devices');
  for (const [id,value] of [['in1',dev('i',1)],['bus.A1',dev('o',4)],['bus.A2',dev('o',5)]])
    await get('[data-slot="'+id+'"] select').selectOption(value);
  assert.equal(await get('.capture-reference li').count(),2);
  assert.match(await get('.capture-reference').textContent(),/Studio mic/);
  assert.equal(await get('[data-slot="bus.A2"] option[value^="i:"]').count(),0);
  await action('apply-devices');
  for (const id of ['A1','A2']) await get('.desk .send-pad[data-id="in1:'+id+'"]').click();
  await action('graph');
  await get('#graph-bus').selectOption('bus.A1');
  await add('gain');
  await action('fit');
  const handle=first.locator('.fx-title strong'),r=await handle.boundingBox();
  await page.mouse.move(r.x+8,r.y+6);
  await page.mouse.down();
  await page.mouse.move(r.x+26,r.y+44,{steps:5});
  await page.mouse.up();
  const before=await geometry();
  await add('reverb');
  await unchanged(before);
  await action('fit');
  const last=get('.fx-card[data-kind=reverb]'), branch=get('.fx-arc[data-scope="in1:A2"][data-feed="in1:A1/n2"]');
  const dry=get('.wire[data-path="in1:A2"]');
  assert.equal(await dry.count(),1);
  const prior=await geometry();
  await out(last).dragTo(sink);
  assert.equal(await branch.count(),1);
  assert.equal(await dry.count(),0);
  assert.equal(await get('.fx-card').count(),2);
  assert.equal(await get('.fx-arc[data-scope="in1:A1"][data-to=out]').count(),1);
  await unchanged(prior);
  // The second send taps n2. Cutting n1 → n2 would affect both buses,
  // while cutting n2 → out leaves that tap alone.
  const review=get('.patch-menu [data-patch-review]');
  for (const [source,both] of [[first,true],[last,false]]) {
    await out(source).click({modifiers:['Control','Alt']});
    await review.waitFor();
    const summary=await review.textContent();
    assert.match(summary,/\bA1\b/);
    assert.equal(/\bA2\b/.test(summary),both);
    assert.equal(await get('[data-patch=confirm-fan]').getAttribute('aria-describedby'),await review.getAttribute('id'));
    if (both) {
      await page.keyboard.press('ArrowDown');
      assert.equal(await page.evaluate(()=>document.activeElement.dataset.patch),'cancel');
      await page.keyboard.press('Enter');
    } else await page.keyboard.press('Escape');
    assert.equal(await review.count(),0);
    assert.equal(await branch.count(),1);
    await unchanged(prior);
  }
  const d=()=>branch.locator('.hit').getAttribute('d');
  const path=await d(), title=await last.locator('.fx-title strong').boundingBox();
  await page.mouse.move(title.x+6,title.y+6);
  await page.mouse.down();
  await page.mouse.move(title.x+21,title.y+20,{steps:4});
  await page.mouse.up();
  assert.notEqual(await d(),path);
  await view.focus();
  await page.keyboard.press('Control+z');
  assert.equal(await d(),path);
  await page.keyboard.press('Control+z');
  assert.equal(await dry.count(),1);
  await out(last).click();
  await sink.locator('.node-id').click();
  assert.equal(await branch.count(),1);
  await settle();
  const layout=await geometry(),projection=await camera(),cable=await d();
  await action('mixer');
  await action('devices');
  await get('[data-size=inputs]').selectOption('8');
  await get('[data-size=buses]').selectOption('4');
  await action('apply-devices');
  await action('graph');
  await settle();
  await unchanged(layout);
  assert.deepEqual(await camera(),projection);
  assert.equal(await d(),cable);
  assert.equal(await get('.node').count(),12);
  assert.equal(await page.evaluate(()=>window.traffic.filter(r=>r.action==='start').length),0);
  await page.close();
}
