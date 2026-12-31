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

  // Header selection projects its contents for audio commands only. Check
  // that a card pin and a later mixer mute survive frame history independently.
  const pin=frame(1).locator('[data-frame-pin]');
  const tool=get('[data-selection-action=pin]');
  const checkPin=async on=>{
    assert.equal(await pin.getAttribute('aria-pressed'),String(on));
    assert.equal(await frame(1).getAttribute('data-pinned'),String(on));
    assert.equal(await frame(1).locator('.group-handle').count(),on?0:4);
    assert.equal(await card(1).getAttribute('data-pinned'),'false');
    assert.equal(await card(2).getAttribute('data-pinned'),'true');
    assert.equal(await frame(2).getAttribute('data-pinned'),'false');
  };
  await title(2).click();
  await press('p');
  await checkPin(false);
  await pin.click();
  await checkPin(true);
  await drag(name(1));
  assert.deepEqual(await positions(),initial);
  await action('mixer');
  await get('.strip[data-id=in1] .mute').click();
  await action('graph');
  await get('.viewport').focus();
  for (const [key,on] of [['Control+z',false],['Control+y',true]]) {
    await press(key);
    await checkPin(on);
    assert.equal(await get('[data-node=in1] .node-flag').textContent(),'M');
  }
  await name(1).click({button:'right'});
  assert.equal(await get('.patch-menu [data-patch=wrap]').count(),0);
  await get('.patch-menu [data-patch=pin]').click();
  await checkPin(false);
  await press('p');
  await checkPin(true);
  await press('Alt+F10');
  assert.equal(await tool.getAttribute('aria-pressed'),'true');
  await press('End');
  await press('ArrowLeft');
  assert.ok(await tool.evaluate(el=>document.activeElement===el));
  await press('Space');
  await checkPin(false);

  await title(4).click();
  await name(1).click({modifiers:['Shift']});
  await press('p');
  await checkPin(true);
  assert.equal(await card(4).getAttribute('data-pinned'),'true');
  await press('Control+z');
  await checkPin(false);
  assert.equal(await card(4).getAttribute('data-pinned'),'false');

  // Shrink through the real corner grip. At the minimum width the text can
  // ellipsize, but all controls must still receive pointer and keyboard input.
  await press('Escape');
  const grip=await frame(1).locator('.fx-frame-resize').boundingBox();
  const start=await frame(1).boundingBox();
  const y=grip.y+grip.height*.75;
  await page.mouse.move(grip.x+grip.width*.75,y);
  await page.mouse.down();
  await page.mouse.move(start.x+24,y,{steps:6});
  await page.mouse.up();
  assert.equal(await frame(1).evaluate(el=>el.offsetWidth),172);
  await name(1).click();
  await press('F2');
  await frame(1).locator('.fx-frame-rename').fill('Pinned group with a long name');
  await press('Enter');
  assert.ok(await name(1).evaluate(el=>el.clientWidth>24 && el.scrollWidth>el.clientWidth));
  assert.deepEqual(await frame(1).locator('.fx-frame-head button').evaluateAll(buttons=>buttons.map(b=>{
    const r=b.getBoundingClientRect();
    return b.contains(document.elementFromPoint(r.x+r.width/2,r.y+r.height/2)) && b.dataset.frameAction;
  })),['pin','toggle-bypass','toggle-mute','menu']);
  await pin.focus();
  await press('Space');
  await checkPin(true);
  assert.ok(await pin.evaluate(el=>document.activeElement===el));
  await frame(1).locator('[data-frame-action=toggle-mute]').click();
  assert.equal(await card(1).getAttribute('data-muted'),'true');
  assert.equal(await card(2).getAttribute('data-muted'),'false');
  await checkPin(true);
  await name(1).click();
  await press('Delete');
  assert.equal(await frame(1).count(),0);
  assert.equal(await get('.fx-card').count(),4);
  assert.equal(await page.evaluate(()=>window.traffic.filter(e=>['start','mix','record'].includes(e.action)).length),0);
  // The frame belongs to this local layout, independently of the saved mix.
  await press('Control+z');
  await checkPin(true);
  await action('save');
  await get('#scene-title').fill('Local frame recall');
  await action('save-scene');
  if (await get('#studio-panel[open]').count()) await action('save-scene');
  assert.doesNotMatch(await page.evaluate(()=>localStorage.getItem('fw.studio.scenes.v1')),/Pinned group with a long name|"pinned"/);
  await page.reload();
  await get('[data-action="probe"]').first().waitFor();
  await action('scenes');
  await action('load-scene');
  if (await get('#studio-panel[open]').count()) await action('load-scene');
  await action('graph');
  assert.equal(await name(1).textContent(),'Pinned group with a long name');
  assert.equal(await pin.getAttribute('aria-pressed'),'true');
  assert.equal(await frame(1).locator('.group-handle').count(),0);
  assert.equal(await frame(2).getAttribute('data-pinned'),'false');
  assert.equal(await page.evaluate(()=>window.traffic.filter(e=>['start','mix','record'].includes(e.action)).length),0);
  await page.close();
}
