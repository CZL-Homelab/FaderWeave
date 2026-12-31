// SPDX-License-Identifier: AGPL-3.0-only
import assert from 'node:assert/strict';

// A fresh stopped Studio with synthetic endpoints. Create the smaller group
// first, so the two headers have identical top and left coordinates.
export async function frameMembersChecks(page) {
  const get=selector=>page.locator(selector);
  const action=name=>get('[data-action="'+name+'"]').first().click();
  const press=key=>page.keyboard.press(key);
  const card=n=>get('.fx-card[data-fx-key$="/n'+n+'"]');
  const title=n=>card(n).locator('.fx-title strong');
  const frame=n=>get('.fx-frame[data-frame-id="'+n+'"]');
  const name=n=>frame(n).locator('.fx-frame-name');
  const positions=()=>Promise.all([frame(1),frame(2),card(1),card(2),card(3),card(4)].map(el=>
    el.evaluate(e=>[e.offsetLeft,e.offsetTop])));
  const drag=async(el,cancel=false)=>{
    const {x,y,width,height}=await el.boundingBox();
    const left=x+width/2,top=y+height/2;
    await page.mouse.move(left,top);
    await page.mouse.down();
    await page.mouse.move(left+23,top+32,{steps:5});
    if (cancel) await press('Escape');
    await page.mouse.up();
  };
  const group=async(last,label)=>{
    await press('Escape');
    await title(1).click();
    await title(last).click({modifiers:['Control']});
    await press('Control+g');
    await get('.fx-frame-rename').fill(label);
    await press('Enter');
  };
  await action('graph');
  if (await get('#graph-link').getAttribute('aria-pressed')==='false') await get('#graph-link').click();
  for (let i=0;i<4;i++) {
    await get('.graph-route [data-action=workflow]').click();
    await get('.patch-menu [data-patch=gain]').click();
  }
  await action('fit');
  await group(2,'Inner');
  await group(3,'Outer');
  await press('Escape');
  const initial=await positions();
  assert.deepEqual(initial[0],initial[1]);
  const hit=()=>name(1).evaluate(el=>{
    const r=el.getBoundingClientRect();
    return document.elementFromPoint(r.left+r.width/2,r.top+r.height/2)?.closest('.fx-frame')?.dataset.frameId;
  });
  assert.equal(await hit(),'1','inner header must remain reachable through the newer enclosing frame');
  await title(4).click();
  await name(1).click({modifiers:['Shift']});
  assert.equal(await get('.fx-frame.canvas-selected').count(),1);
  assert.equal(await get('.fx-card.fx-selected').count(),1);
  await drag(title(4),true);
  assert.deepEqual(await positions(),initial);
  assert.equal(await get('.fx-frame.canvas-selected').count(),1);
  await drag(title(4));
  const moved=await positions();
  const delta=moved.map(([x,y],i)=>[x-initial[i][0],y-initial[i][1]]);
  assert.ok(delta[0][1]>10);
  const same=[0,0];
  assert.deepEqual(delta,[delta[0],same,delta[0],delta[0],same,delta[0]]);
  await press('Control+z');
  assert.deepEqual(await positions(),initial);
  assert.equal(await hit(),'1');
  await press('Control+y');
  assert.deepEqual(await positions(),moved);
  await press('Control+z');
  await press('Escape');
  await drag(name(1));
  await press('Control+z');
  assert.deepEqual(await positions(),initial);
  assert.equal(await frame(1).evaluate(e=>e.classList.contains('canvas-selected')),true);
  await press('Delete');
  assert.equal(await frame(1).count(),0);
  assert.equal(await frame(2).count(),1);
  assert.equal(await get('.fx-card').count(),4);
  await press('Control+z');
  assert.deepEqual(await positions(),initial);
  assert.equal(await hit(),'1');
  assert.equal(await page.evaluate(()=>window.traffic.filter(e=>['start','mix'].includes(e.action)).length),0);
  await page.close();
}
