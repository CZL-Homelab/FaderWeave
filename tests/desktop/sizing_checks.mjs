// SPDX-License-Identifier: AGPL-3.0-only
import assert from 'node:assert/strict';

const box=el=>el.evaluate(e=>[e.offsetLeft,e.offsetTop,e.offsetWidth,e.offsetHeight]);
async function drag(page,el,dx,dy,cancel=false) {
  const dir=await el.getAttribute('data-resize');
  if (await el.evaluate(h=>h.classList.contains('node-handle'))) await el.locator('..').hover();
  const b=await el.boundingBox();
  const x=b.x+b.width*(dir?.length===2?(dir.includes('W')?0.27:0.73):0.5);
  const y=b.y+b.height*(dir?.length===2?(dir.includes('N')?0.27:0.73):0.5);
  if (dir) assert.equal(await page.evaluate(([x,y])=>document.elementFromPoint(x,y)?.dataset.resize,[x,y]),dir);
  await page.mouse.move(x,y);
  await page.mouse.down();
  await page.mouse.move(x+dx,y+dy,{steps:5});
  if (cancel) await page.keyboard.press('Escape');
  await page.mouse.up();
}
async function graph(page,kinds) {
  const get=s=>page.locator(s);
  const btn=a=>get('[data-action='+a+']').first().click();
  const key=k=>page.keyboard.press(k);
  const view=get('.viewport');
  await btn('graph');
  if (await get('#graph-link').getAttribute('aria-pressed')==='false') await get('#graph-link').click();
  for (const kind of kinds) {
    await get('.graph-route [data-action=workflow]').click();
    await get('[data-patch='+kind+']').click();
  }
  await btn('fit');
  await view.focus();
  return {get,btn,key,view};
}

export async function sizingChecks(page) {
  const {get,btn,key,view}=await graph(page,['voiceColor','gate']);
  await key('Tab');
  await get('[data-patch=note]').click();
  await btn('fit');
  const xy=get('.fx-card[data-kind=voiceColor]'),gate=get('.fx-card[data-kind=gate]'),note=get('.fx-card[data-kind=note]');
  const grip=(card,dir)=>card.locator('[data-resize='+dir+']');
  const bounds=get('.fx-selection-bounds');
  const dims=()=>Promise.all([xy,gate,note].map(box));
  const panel=xy.locator('.fx-xy'),memo=note.locator('textarea');
  const baseline=await dims(),pad=await box(panel),text=await box(memo);
  const controls=()=>xy.locator('[data-fx-param]').evaluateAll(ns=>ns.map(n=>n.getAttribute('aria-valuenow')));
  const initial=await controls();
  const wires=()=>get('.fx-arc').evaluateAll(ns=>ns.map(n=>[n.dataset.from,n.dataset.to,n.dataset.port]));
  const edges=await wires();
  await drag(page,grip(xy,'SE'),20,45,true);
  assert.deepEqual(await dims(),baseline);
  await drag(page,grip(xy,'SE'),20,45);
  const larger=await box(xy);
  assert.ok(await get('[data-action=undo]').first().isEnabled());
  assert.ok(larger[2]>212 && larger[3]>baseline[0][3]);
  assert.equal((await box(panel))[3]-pad[3],larger[3]-baseline[0][3]);
  const contact=await page.evaluate(()=>{
    const port=document.querySelector('.fx-card[data-kind=voiceColor] [data-port=out]').getBoundingClientRect();
    const wire=document.querySelector('.fx-arc[data-from=n1] .line');
    const p=wire.getPointAtLength(0).matrixTransform(wire.getScreenCTM());
    return Math.hypot(port.left+port.width/2-p.x,port.top+port.height/2-p.y);
  });
  assert.ok(contact<1,'wire must start on the resized port');
  await key('Control+z');
  assert.deepEqual(await dims(),baseline);
  await key('Control+y');
  assert.deepEqual(await box(xy),larger);
  await drag(page,grip(xy,'NW'),-20,-8);
  const upper=await box(xy);
  assert.equal(upper[0]+upper[2],larger[0]+larger[2]);
  assert.equal(upper[1]+upper[3],larger[1]+larger[3]);
  await key('Control+z');
  await drag(page,grip(note,'SE'),58,40);
  assert.ok((await box(memo))[3]>text[3]);
  const grown=await dims();
  await key('Control+a');
  assert.equal(await bounds.locator('.selection-handle:visible').count(),8);
  await drag(page,grip(bounds,'E'),70,0,true);
  assert.deepEqual(await dims(),grown);
  await drag(page,grip(bounds,'E'),70,0);
  const stretched=await dims();
  assert.ok(stretched[0][2]>grown[0][2] && stretched[2][2]>grown[2][2]);
  assert.deepEqual(stretched.map(c=>c[3]),grown.map(c=>c[3]));
  const gap=([a,b])=>b[0]-a[0]-a[2];
  assert.equal(gap(stretched),gap(grown));
  await key('Control+z');
  assert.deepEqual(await dims(),grown);
  await key('Control+a');
  await get('[data-align-menu]').click();
  assert.equal(await get('[data-arrange]:enabled').count(),10);
  await get('[data-arrange=matchWidth]').click();
  assert.equal(new Set((await dims()).map(c=>c[2])).size,1);
  await key('Control+z');
  assert.deepEqual(await dims(),grown);
  await key('Control+a');
  await get('[data-align-menu]').click();
  await get('[data-arrange=top]').click();
  assert.equal(new Set((await dims()).map(c=>c[1])).size,1);
  await key('Control+z');
  assert.deepEqual(await dims(),grown);
  await key('Escape');
  await xy.locator('.fx-title strong').click();
  await key('Alt+c');
  assert.equal(await xy.locator('.node-handle').count(),0);
  await key('Alt+c');
  assert.deepEqual(await box(xy),larger);
  await key('p');
  await key('Control+a');
  assert.equal(await bounds.locator('.selection-handle:visible').count(),0);
  await get('[data-align-menu]').click();
  assert.ok(await get('[data-arrange=distributeX]').isDisabled());
  await key('Escape');
  await view.focus();
  await key('Escape');
  await xy.locator('.fx-title strong').click();
  await key('p');
  await key('Control+a');
  await key('Control+g');
  await key('Enter');
  const frame=get('.fx-frame');
  assert.equal(await frame.locator('.group-handle').count(),4);
  await frame.locator('[data-frame-action=menu]').click();
  await get('[data-patch=template]').click();
  await get('[data-template-name]').fill('Resized');
  await get('[data-template-save]').click();
  const sizes=await page.evaluate(()=>JSON.parse(localStorage.getItem('fw.studio.templates.v1'))[0].data.parts[0].sizes);
  assert.ok(sizes.some(s=>s && s[0]===larger[2] && s[1]===larger[3]));
  // Fit remounts the canvas. Current card sizes must not become new
  // automatic row/column constraints and displace unedited channels.
  const geometry=()=>view.evaluate(el=>[...el.querySelectorAll('.board,.fx-card,.fx-frame,.node,.wire .line')].map(c=>
    c.matches('path')?c.getAttribute('d'):[c.offsetLeft,c.offsetTop,c.offsetWidth,c.offsetHeight,c.style.transform && c.matches('.node')?c.style.transform:null]));
  const saved=await geometry();
  await btn('fit');
  assert.deepEqual(await geometry(),saved);
  await frame.locator('.fx-frame-name').click();
  await key('Delete');
  assert.equal(await frame.count(),0);
  assert.equal(await get('.fx-card').count(),3);
  const beforeMove=await box(xy);
  await drag(page,xy.locator('.fx-title strong'),-15,12);
  assert.notDeepEqual(await box(xy),beforeMove);
  await key('Control+z');
  assert.deepEqual(await box(xy),beforeMove);
  // Use real pointer capture and native click targeting, not dispatchEvent.
  await xy.hover();
  const corner=await grip(xy,'SE').boundingBox();
  await page.mouse.dblclick(corner.x+corner.width*.75,corner.y+corner.height*.75);
  assert.deepEqual((await box(xy)).slice(2),baseline[0].slice(2));
  await key('Control+z');
  assert.deepEqual(await box(xy),beforeMove);
  // Drag the selection, wheel-zoom at the pointer, then continue dragging.
  // The outline has screen-space padding while the cards use board pixels.
  await btn('fit');
  await view.focus();
  await key('Control+a');
  const beforeZoom=await dims(),east=grip(bounds,'E');
  const edgeBox=await east.boundingBox();
  const x=edgeBox.x+edgeBox.width/2;
  const y=edgeBox.y+edgeBox.height/2;
  await page.mouse.move(x,y);
  await page.mouse.down();
  await page.mouse.move(x+18,y,{steps:4});
  const percent=()=>get('#zoom').evaluate(el=>parseInt(el.textContent,10));
  const startScale=await percent();
  await page.keyboard.down('Control');
  for (let i=0;i<5;i++) {
    const prior=await percent();
    if (prior>startScale*1.4) break;
    await page.mouse.wheel(0,-120);
    await page.waitForFunction(n=>parseInt(document.querySelector('#zoom').textContent,10)>n,prior);
  }
  await page.keyboard.up('Control');
  await page.mouse.move(x+30,y,{steps:3});
  await page.waitForFunction(clientX=>{
    const r=document.querySelector('.selection-handle.active[data-resize=E]')?.getBoundingClientRect();
    return r && Math.abs(r.left+r.width/2-clientX)<2;
  },x+30);
  assert.notDeepEqual(await dims(),beforeZoom);
  await key('Escape');
  await page.mouse.up();
  assert.deepEqual(await dims(),beforeZoom);
  assert.deepEqual(await controls(),initial);
  assert.deepEqual(await wires(),edges);
  assert.equal(await page.evaluate(()=>window.traffic.filter(e=>['mix','start'].includes(e.action)).length),0);
  await page.close();
}
