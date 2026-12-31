// SPDX-License-Identifier: AGPL-3.0-only
import assert from 'node:assert/strict';

// A stopped Studio page. Use real CSS geometry, including native scroll
// quantization, and an independent calculation of the expected camera.
export async function fitMotionChecks(page) {
  const get=s=>page.locator(s),key=k=>page.keyboard.press(k);
  const action=name=>get('[data-action='+name+']').first().click();
  const view=get('.viewport');
  await action('graph');
  if (await get('#graph-link').getAttribute('aria-pressed')==='false') await get('#graph-link').click();
  for (const kind of ['gain','gate']) {
    await get('.graph-route [data-action=workflow]').click();
    await get('[data-patch='+kind+']').click();
  }
  await action('fit');
  const layout=()=>view.evaluate(v=>[...v.querySelectorAll('.board,.node,.fx-card,.wire .line')].map(el=>
    el.matches('path')?el.getAttribute('d'):[el.offsetLeft,el.offsetTop,el.offsetWidth,el.offsetHeight,
      el.matches('.node')?el.style.transform:null]));
  const before=await layout();
  async function centered(selector) {
    const {dx,dy,scale,expected}=await view.evaluate((v,s)=>{
      const b=v.querySelector('.board'),r=v.getBoundingClientRect();
      const scale=b.getBoundingClientRect().width/b.offsetWidth;
      const boxes=[...b.querySelectorAll(s)].map(el=>el.getBoundingClientRect());
      const left=Math.min(...boxes.map(b=>b.left)),right=Math.max(...boxes.map(b=>b.right));
      const top=Math.min(...boxes.map(b=>b.top)),bottom=Math.max(...boxes.map(b=>b.bottom));
      const expected=.75*Math.min(v.offsetWidth/Math.max(300,(right-left)/scale+20),
        v.offsetHeight/Math.max(300,(bottom-top)/scale+20));
      return {dx:(left+right-v.offsetWidth)/2-r.left,dy:(top+bottom-v.offsetHeight)/2-r.top,scale,expected};
    },selector);
    assert.ok(Math.hypot(dx,dy)<.15,'fit center drift '+[dx,dy]);
    assert.ok(Math.abs(scale-expected)<.001,'fit scale '+scale+' expected '+expected);
    assert.equal(await get('#zoom').textContent(),Math.round(scale*100)+'%');
  }
  await view.focus();
  await key('Escape');
  await key('.');
  await centered('.node,.fx-card');
  await key('Control+a');
  await get('.node.src .node-id').first().click({modifiers:['Control']});
  assert.equal(await get('.fx-selected').count(),3);
  await view.focus();
  await key('.');
  await centered('.fx-selected');
  await key('0');
  assert.equal(await get('#zoom').textContent(),'100%');
  await get('[data-selection-action=fit]').click();
  await centered('.fx-selected');
  await view.focus();
  await key('Escape');
  await get('.fx-card').first().locator('.fx-title strong').click();
  await view.focus();
  await page.emulateMedia({reducedMotion:'no-preference'});
  const projected=await view.evaluate(async v=>{
    const b=v.querySelector('.board'),start=b.style.transform;
    v.dispatchEvent(new KeyboardEvent('keydown',{key:'.',bubbles:true,cancelable:true}));
    const initial=b.style.transform;
    await new Promise(resolve=>setTimeout(resolve,400));
    await new Promise(requestAnimationFrame);
    return [start===initial,initial!==b.style.transform];
  });
  assert.deepEqual(projected,[true,true],'animation must defer projection to a frame');
  await centered('.fx-selected');

  // User input wins even before the first frame. A later fit while hidden
  // must leave no work to replay on return.
  await key('0');
  await view.focus();
  const interrupted=await view.evaluate(async v=>{
    const b=v.querySelector('.board'),r=v.getBoundingClientRect();
    const fit=()=>v.dispatchEvent(new KeyboardEvent('keydown',{key:'.',bubbles:true,cancelable:true}));
    const pose=()=>[b.style.transform,v.scrollLeft,v.scrollTop].join('/');
    const frames=async()=>{ for (let i=0;i<3;i++) await new Promise(requestAnimationFrame); };
    fit();
    v.dispatchEvent(new WheelEvent('wheel',{bubbles:true,cancelable:true,ctrlKey:true,
      clientX:r.left+250,clientY:r.top+100,deltaY:-120}));
    const afterWheel=pose();
    await frames();
    const wheelHeld=afterWheel===pose();
    fit();
    Object.defineProperty(document,'hidden',{value:true,configurable:true});
    try {
      document.dispatchEvent(new Event('visibilitychange'));
      fit();
      await frames();
    } finally {
      delete document.hidden;
      document.dispatchEvent(new Event('visibilitychange'));
    }
    await frames();
    return [wheelHeld,afterWheel===pose()];
  });
  assert.deepEqual(interrupted,[true,true]);
  assert.equal(await get('#zoom').textContent(),'110%');
  await page.emulateMedia({reducedMotion:'reduce'});
  await key('.');
  await centered('.fx-selected');
  assert.deepEqual(await layout(),before,'camera must leave cards and wires unchanged');

  // A frame is a positionable item in its own right. Typing a period in
  // its title stays local. Framing must leave group creation next in undo.
  await key('Control+a');
  await key('Control+g');
  const prior=await get('#zoom').textContent();
  await key('.');
  assert.equal(await get('.fx-frame-rename').inputValue(),'.');
  assert.equal(await get('#zoom').textContent(),prior);
  await key('Escape');
  await get('.fx-frame-head').focus();
  await key('.');
  await centered('.fx-frame');
  await view.focus();
  await key('Control+z');
  assert.equal(await get('.fx-frame').count(),0);

  await action('fit');
  const p=await get('.fx-arc[data-from=n1] .hit').evaluate(path=>{
    const point=path.getPointAtLength(path.getTotalLength()/2).matrixTransform(path.getScreenCTM());
    return [point.x,point.y];
  });
  await page.keyboard.down('Alt');
  try { await page.mouse.click(...p); } finally { await page.keyboard.up('Alt'); }
  await get('.fx-knot').click({modifiers:['Control']});
  await view.focus();
  await key('.');
  await centered('.fx-knot');
  await key('Control+z');
  assert.equal(await get('.fx-knot').count(),0);
  assert.equal(await page.evaluate(()=>window.traffic.filter(m=>['mix','start','record'].includes(m.action)).length),0);
  await page.close();
}
