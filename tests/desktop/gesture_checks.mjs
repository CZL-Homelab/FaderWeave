// SPDX-License-Identifier: AGPL-3.0-only
import assert from 'node:assert/strict';

// Model a candidate key reported as 229 after isComposing has cleared.
// Leave native candidate selection and focus with the input.
export async function checkImeKey(input,key) {
  const kept=await input.evaluate((el,key)=>{
    const event=new KeyboardEvent('keydown',{key,bubbles:true,cancelable:true});
    Object.defineProperty(event,'keyCode',{value:229});
    return el.dispatchEvent(event) && el.isConnected && document.activeElement===el;
  },key);
  assert.ok(kept,'the input method keeps '+key+' and focus');
}

// Chromium, synthetic bridge, stopped engine. Test actual pointer capture,
// keyboard focus and remounts in addition to the pure graph transactions.
export async function gestureChecks(page) {
  const get=selector=>page.locator(selector);
  const view=get('.viewport');
  const key=k=>page.keyboard.press(k);
  const item=id=>get('.fx-card[data-fx-key$="/'+id+'"]');
  const port=(id,d)=>item(id).locator('[data-port="'+d+'"]');
  const pin=id=>item(id).getAttribute('data-pinned');
  const menu=get('.patch-menu');
  const option=k=>menu.locator('[data-patch="'+k+'"]').click();
  const action=k=>get('[data-action="'+k+'"]').first().click();
  const arcs=()=>get('.fx-arc').evaluateAll(items=>items.map(el=>{
    const {from,to,port}=el.dataset;
    return from+'>'+to+':'+port;
  }).sort());
  const center=async el=>{
    const r=await el.boundingBox();
    return {x:r.x+r.width/2,y:r.y+r.height/2};
  };
  const drag=async(a,b)=>{
    await page.mouse.move(a.x,a.y);
    await page.mouse.down();
    await page.mouse.move(b.x,b.y,{steps:6});
    await page.mouse.up();
  };
  const point=async (locator,fractions=[.5,.7,.3,.85,.15])=>locator.evaluate((line,ratios)=>{
    for (const t of ratios) {
      const p=line.getPointAtLength(line.getTotalLength()*t).matrixTransform(line.getScreenCTM());
      if (document.elementFromPoint(p.x,p.y)===line) return {x:p.x,y:p.y};
    }
    throw new Error('No visible wire segment');
  },fractions);
  await action('graph');
  if (await get('#graph-link').getAttribute('aria-pressed')==='false') await get('#graph-link').click();
  const append=async kind=>{
    await get('.graph-route [data-action=workflow]').click();
    await option(kind);
  };
  await append('gain');
  await append('gate');
  await action('fit');
  const original=['n1>n2:0','n2>out:0','src>n1:0'];
  assert.deepEqual(await arcs(),original);
  const first=item('n1'), title=first.locator('.fx-title strong');

  await view.click({button:'right',position:{x:8,y:7}});
  await option('add');
  assert.ok(await menu.locator('select').isVisible());
  await key('Escape');
  assert.ok(await menu.locator('[data-patch=add]').isVisible());
  await key('Escape');
  assert.equal(await menu.count(),0);
  await view.dblclick({position:{x:8,y:7}});
  await menu.locator('input').fill('门限');
  await checkImeKey(menu.locator('input'),'Enter');
  assert.equal(await item('n3').count(),0);
  await key('Enter');
  assert.equal(await item('n3').getAttribute('data-kind'),'gate');
  assert.deepEqual(await arcs(),original);
  assert.ok(await item('n3').evaluate(el=>el.offsetLeft<26 && el.offsetTop<26));
  await key('Control+z');
  assert.equal(await item('n3').count(),0);
  await key('Control+y');
  assert.equal(await item('n3').count(),1);
  await key('Control+z');
  await view.focus();
  await key('Tab');
  const search=menu.locator('input');
  await search.fill('compressor');
  await key('ArrowDown');
  assert.equal(await search.evaluate(el=>document.activeElement===el),true);
  const current=menu.locator('[role=option][aria-selected=true]');
  assert.equal(await current.getAttribute('data-patch'),'compressor');
  assert.equal(await search.getAttribute('aria-activedescendant'),await current.getAttribute('id'));
  await key('Backspace');
  assert.equal(await search.inputValue(),'compresso');
  assert.equal(await current.count(),0);
  assert.equal(await search.getAttribute('aria-activedescendant'),null);
  await key('Escape');
  assert.equal(await menu.count(),0);
  // Closing the focused search on a viewport scroll keeps Tab usable.
  await view.focus();
  await key('Tab');
  assert.equal(await search.evaluate(el=>document.activeElement===el),true);
  await view.dispatchEvent('scroll');
  assert.equal(await menu.count(),0);
  assert.equal(await view.evaluate(el=>document.activeElement===el),true);

  // Change input devices without giving up the editable search field.
  await key('Tab');
  await search.fill('stereo');
  await key('ArrowDown');
  const widthOption=menu.locator('[data-patch=width]');
  await widthOption.hover();
  assert.equal(await current.getAttribute('data-patch'),'width');
  assert.equal(await search.getAttribute('aria-activedescendant'),await widthOption.getAttribute('id'));
  assert.equal(await search.evaluate(el=>document.activeElement===el),true);
  await key('Enter');
  assert.equal(await item('n3').getAttribute('data-kind'),'width');
  assert.deepEqual(await arcs(),original);
  await key('Control+z');
  assert.equal(await item('n3').count(),0);
  await action('fit');
  const scale=()=>get('#zoom').evaluate(el=>parseInt(el.textContent,10));
  const normal=await scale();
  await view.focus();
  await key('Alt+=');
  assert.ok(await scale()>normal);
  await action('fit');
  const empty=await view.evaluate(el=>{
    const {x,y}=el.getBoundingClientRect();
    return {x:x+12,y:y+13};
  });
  await page.keyboard.down('Control');
  await page.keyboard.down('Shift');
  await drag(empty,{x:empty.x+5,y:empty.y+38});
  await page.keyboard.up('Shift');
  await page.keyboard.up('Control');
  assert.ok(await scale()<normal);
  await key('0');
  await action('in');
  await action('in');
  const coords=()=>first.evaluate(el=>[el.offsetLeft,el.offsetTop]);
  const fixed=await coords();
  for (const button of ['middle','left']) {
    const pt=await center(title);
    await view.focus();
    if (button==='left') await page.keyboard.down('Space');
    await page.mouse.move(pt.x,pt.y);
    await page.mouse.down({button});
    await page.mouse.move(pt.x-18,pt.y-8,{steps:3});
    await page.mouse.up({button});
    if (button==='left') await page.keyboard.up('Space');
    assert.deepEqual(await coords(),fixed);
  }
  await action('fit');
  // Drag out from an occupied output. Cancel must not split the old wire.
  const blank=await view.evaluate(el=>{
    // Use the graph's empty lane even when the fitted board is letterboxed.
    const r=el.querySelector('.board').getBoundingClientRect();
    return {x:r.left+r.width*.38,y:r.top+r.height*.69};
  });
  const origin=port('n1','out');
  await drag(await center(origin),blank);
  assert.equal(await menu.locator('[data-patch=note]').count(),0);
  await menu.locator('input').waitFor();
  await key('Escape');
  assert.deepEqual(await arcs(),original);
  await drag(await center(origin),blank);
  await option('delay');
  assert.deepEqual(await arcs(),[...original,'n1>n3:0'].sort());
  await action('fit');
  const input=port('n3','in');
  await input.click({modifiers:['Control','Alt']});
  assert.deepEqual(await arcs(),original);
  // Pick the stroke on each side of a bend, away from both sockets.
  // Only the downstream span shares the bend when Shift starts a branch.
  const stroke=get('.fx-arc[data-from=n1][data-to=n2] .hit');
  const insertion=await point(stroke);
  await page.mouse.dblclick(insertion.x,insertion.y,{delay:20});
  await menu.locator('input').waitFor();
  assert.equal(await menu.locator('[data-patch=note]').count(),0,'wire insertion targets a port');
  await key('Escape');
  assert.deepEqual(await arcs(),original);
  await page.keyboard.down('Alt');
  await page.mouse.click(insertion.x,insertion.y);
  await page.keyboard.up('Alt');
  const dot=get('.fx-knot');
  const bendStart=await center(dot);
  await drag(bendStart,{x:bendStart.x,y:bendStart.y+94});
  assert.equal(await get('.fx-knot.canvas-selected').count(),1);
  for (const [ratios,shared] of [[[.25,.18,.31],false],[[.75,.81,.69],true]]) {
    const hit=await point(stroke,ratios);
    await page.keyboard.down('Shift');
    await drag(hit,await center(input));
    await page.keyboard.up('Shift');
    assert.deepEqual(await arcs(),[...original,'n1>n3:0'].sort());
    assert.equal(await get('.fx-shared').count(),shared?2:0);
    assert.equal(await dot.count(),shared?2:1);
    if (shared) {
      // Both SVG handles represent one selectable point.
      const sharedPoint=await center(dot.first());
      await page.mouse.click(sharedPoint.x,sharedPoint.y);
      assert.equal(await get('.fx-knot.canvas-selected').count(),2);
      assert.equal(await get('.fx-toolbox-count').textContent(),'1');
      assert.deepEqual(await arcs(),[...original,'n1>n3:0'].sort());
      await origin.click({modifiers:['Control','Alt']});
      await option('confirm-fan');
      assert.deepEqual(await arcs(),original.slice(1));
      assert.equal(await dot.count(),0);
      await key('Control+z');
      assert.equal(await get('.fx-shared').count(),2);
    }
    await key('Control+z');
    assert.deepEqual(await arcs(),original);
    assert.equal(await dot.count(),1);
  }
  await key('Control+z');
  await key('Control+z');
  assert.equal(await dot.count(),0);
  // Move an entire fan-out with one preview. Cancelling leaves it untouched.
  await page.keyboard.down('Shift');
  await drag(await center(origin),await center(port('n3','out')));
  await page.keyboard.up('Shift');
  await menu.locator('[data-patch=confirm-fan]').waitFor();
  await key('Escape');
  assert.deepEqual(await arcs(),original);
  await origin.click({modifiers:['Control','Alt']});
  await option('confirm-fan');
  assert.deepEqual(await arcs(),original.slice(1));
  await key('Control+z');
  await page.keyboard.down('Shift');
  await drag(await center(origin),await center(port('n3','out')));
  await page.keyboard.up('Shift');
  await option('confirm-fan');
  assert.deepEqual(await arcs(),['n2>out:0','n3>n2:0','src>n1:0']);
  await key('Control+z');
  await origin.click();
  assert.ok(await input.evaluate(el=>el.classList.contains('fx-legal')));
  assert.equal(await port('n1','in').evaluate(el=>el.classList.contains('fx-legal')),false);
  await key('Escape');
  assert.equal(await get('.fx-legal').count(),0);
  // A modified second click must not complete a pending connection.
  await origin.click();
  await input.click({modifiers:['Shift']});
  assert.deepEqual(await arcs(),original);
  assert.equal(await get('.fx-armed,.fx-legal,.board.fx-wiring').count(),0);
  await origin.click();
  await input.click();
  assert.deepEqual(await arcs(),[...original,'n1>n3:0'].sort());
  await input.click({modifiers:['Alt']});
  await page.keyboard.down('Shift');
  await drag(await center(port('n2','in')),await center(input));
  await page.keyboard.up('Shift');
  assert.deepEqual(await arcs(),['n1>n3:0','n2>out:0','src>n1:0']);
  await key('Control+z');
  assert.deepEqual(await arcs(),original);
  await item('n3').focus();
  await key('Backspace');
  assert.equal(await item('n3').count(),0);

  // Metadata operations must not touch the audio graph or pollute Ctrl+Z.
  await action('fit');
  // Ctrl begins a marquee. Changing modifiers uses the original selection.
  await first.focus();
  const other=await item('n2').boundingBox();
  const selectCount=()=>get('.fx-card.fx-selected').count();
  await page.keyboard.down('Control');
  await page.mouse.move(other.x+20,other.y-14);
  await page.mouse.down();
  await page.mouse.move(other.x+40,other.y+10,{steps:3});
  await page.keyboard.down('Shift');
  await page.mouse.move(other.x+45,other.y+12);
  await page.waitForSelector('.fx-marquee[data-mode=add]');
  assert.equal(await selectCount(),2);
  await page.keyboard.up('Shift');
  await page.keyboard.down('Alt');
  await page.mouse.move(other.x+46,other.y+13);
  await page.waitForSelector('.fx-marquee[data-mode=remove]');
  assert.equal(await selectCount(),1);
  await key('Escape');
  await page.mouse.up();
  await page.keyboard.up('Control');
  await page.keyboard.up('Alt');
  assert.equal(await selectCount(),1);
  assert.ok(await first.evaluate(el=>el.classList.contains('fx-selected')));
  await title.dblclick();
  assert.equal(await first.getAttribute('data-collapsed'),'true');
  assert.ok(await origin.isVisible());
  assert.ok(await first.locator('.fx-controls').isHidden());
  await key('Alt+c');
  assert.ok(await first.locator('.fx-controls').isVisible());
  await key('p');
  assert.equal(await pin('n1'),'true');
  const start=await center(title);
  await drag(start,{x:start.x+70,y:start.y+42});
  assert.deepEqual(await center(title),start);
  await view.focus();
  await key('p');
  assert.equal(await pin('n1'),'false');
  await key('l');
  assert.equal(await get('.fx-arc:visible').count(),1);
  await key('l');
  assert.deepEqual(await arcs(),original);
  const field=first.locator('[data-fx-param="0"]');
  await field.click();
  const entry=first.locator('.fx-entry');
  await entry.fill('-7');
  await checkImeKey(entry,'Escape');
  assert.equal(await entry.inputValue(),'-7');
  await key('Escape');
  assert.equal(await field.getAttribute('aria-valuenow'),'0');
  await action('fit');
  const line=get('.fx-arc[data-from=n1][data-to=n2] .hit');
  const p=await point(line);
  await page.keyboard.down('Alt');
  await page.mouse.click(p.x,p.y);
  await page.keyboard.up('Alt');
  const bend=get('.fx-knot');
  assert.equal(await bend.count(),1);
  const at=await center(bend);
  await drag(at,{x:at.x,y:at.y+52});
  assert.ok((await center(bend)).y>at.y+40);
  await bend.click({button:'right'});
  await option('remove-knot');
  assert.equal(await bend.count(),0);
  assert.deepEqual(await arcs(),original);
  const q=await point(line);
  await page.mouse.click(q.x,q.y);
  await key('Delete');
  assert.deepEqual(await arcs(),original.slice(1));
  await key('Control+z');
  assert.deepEqual(await arcs(),original);

  await first.focus();
  await key('Control+c');
  await key('Control+Shift+v');
  await menu.locator('[data-patch=paste-inputs]').waitFor();
  await key('Escape');
  assert.equal(await item('n3').count(),0);
  await view.focus();
  await key('Control+Shift+v');
  await option('paste-inputs');
  assert.deepEqual(await arcs(),[...original,'src>n3:0'].sort());
  await key('Control+z');
  await action('fit');
  const a=await center(title);
  await page.keyboard.down('Alt');
  await drag(a,{x:a.x+22,y:a.y+150});
  await page.keyboard.up('Alt');
  assert.equal(await item('n3').getAttribute('data-kind'),'gain');
  assert.deepEqual(await arcs(),original);
  await view.focus();
  await key('Control+a');
  await key('Control+g');
  await key('Enter');
  const frame=get('.fx-frame');
  assert.equal(await frame.getAttribute('data-effects'),'3');
  await frame.locator('[data-frame-action=menu]').click();
  await option('mute');
  assert.equal(await get('.fx-card[data-muted=true]').count(),3);
  await frame.locator('[data-frame-action=menu]').click();
  await option('unmute');
  assert.equal(await get('.fx-card[data-muted=true]').count(),0);
  await key('.');
  await action('in');
  await get('.canvas-map-group').first().waitFor();
  assert.equal(await get('.canvas-map-wire').count()>=3,true);
  const beforeWheel=await scale();
  await get('.canvas-map-board').hover();
  await page.mouse.wheel(0,-110);
  await page.waitForFunction(n=>parseInt(document.querySelector('#zoom').textContent,10)>n,beforeWheel);
  await get('.canvas-map-lines').click();
  assert.equal(await get('.canvas-map-wire').count(),0);
  await view.focus();
  await key('Alt+Shift+m');
  assert.ok(await get('.canvas-map').isHidden());
  await key('Alt+Shift+m');
  assert.ok(await get('.canvas-map').isVisible());
  assert.equal(await page.evaluate(()=>window.traffic.filter(x=>['start','mix','record'].includes(x.action)).length),0);
  assert.equal(await get('#workflow[open]').count(),0);
  await page.close();
}
