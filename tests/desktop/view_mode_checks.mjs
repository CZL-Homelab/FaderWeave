// SPDX-License-Identifier: AGPL-3.0-only
import assert from 'node:assert/strict';

// ComfyUI_frontend f139c90: CanvasModeSelector, Lock/Unlock and
// LGraphCanvas primary-button precedence. No endpoint is opened.
export async function viewModeChecks(page) {
  const get=s=>page.locator(s),key=k=>page.keyboard.press(k);
  const tool=get('[data-canvas-tool]'),view=get('.viewport'),card=get('.fx-card').first();
  const selectedTool=()=>view.getAttribute('data-tool');
  const action=a=>get('[data-action="'+a+'"]').first().click();
  const layout=()=>page.evaluate(()=>[...document.querySelectorAll('.board :is(.node,.fx-card,.fx-frame)')]
    .map(n=>[n.offsetLeft,n.offsetTop,n.offsetWidth,n.offsetHeight,n.dataset.bypass]));
  try {
    await action('graph');
    if (await get('#graph-link').getAttribute('aria-pressed')==='false') await get('#graph-link').click();
    await get('.graph-route [data-action=workflow]').click();
    await get('[data-patch=gain]').click();
    await action('fit');
    await card.locator('.fx-title strong').click();
    const before=await layout();
    assert.equal(await selectedTool(),'select');
    assert.equal(await view.getAttribute('data-navigation'),'drag');
    // Start on the title in Select, before testing Hand on the inert board.
    // Pointer capture should transfer the remaining moves to the viewport.
    const mouse=page.mouse, title=await card.locator('.fx-title strong').boundingBox();
    const tx=title.x+title.width/2, ty=title.y+title.height/2;
    await mouse.move(tx,ty);
    await page.keyboard.down('Control');
    await mouse.down();
    await mouse.move(tx+32,ty+24,{steps:4});
    await get('.fx-marquee').waitFor({state:'visible'});
    await mouse.up();
    await page.keyboard.up('Control');
    assert.ok(!await get('.fx-marquee').isVisible());
    assert.ok(await card.evaluate(el=>el.classList.contains('fx-selected')));
    assert.deepEqual(await layout(),before);
    await tool.click();
    const focused=()=>page.evaluate(()=>document.activeElement.dataset.tool);
    assert.equal(await focused(),'select');
    await key('ArrowUp');
    assert.equal(await focused(),'hand');
    await key('Escape');
    assert.ok(await tool.evaluate(e=>e===document.activeElement));
    await key('ArrowDown');
    await key('ArrowDown');
    await key('Enter');
    assert.equal(await selectedTool(),'hand');
    assert.ok(await view.evaluate(e=>e===document.activeElement));
    assert.ok(await get('[data-action=arrange]').first().isDisabled());
    assert.ok(await get('[data-canvas-templates]').isDisabled());
    assert.ok(await get('.bounds').evaluate(e=>e.inert));
    await key('h');
    await key('Control+v');
    await key('Control+z');
    await key('Control+b');
    await key('Delete');
    assert.equal(await selectedTool(),'hand');
    assert.deepEqual(await layout(),before);

    // Even a fitted board with no scroll range can move in either direction.
    const start=await card.boundingBox();
    const x=start.x+start.width/2,y=start.y+start.height/2;
    await mouse.move(x,y);
    await mouse.down();
    await mouse.move(x+48,y+29,{steps:4});
    await key('v'); // no tool switch while a pointer owns a gesture
    assert.equal(await selectedTool(),'hand');
    await mouse.up();
    const moved=await card.boundingBox();
    assert.ok(Math.abs(moved.x-start.x-48)<0.2 && Math.abs(moved.y-start.y-29)<0.2);
    await mouse.dblclick(x+48,y+29);
    await mouse.click(x+48,y+29,{button:'right'});
    assert.equal(await get('.patch-menu').count(),0);
    assert.deepEqual(await layout(),before);
    // In Drag navigation Ctrl-marquee precedes hand panning upstream.
    const rect=await view.boundingBox();
    await mouse.move(rect.x+12,rect.y+12);
    await page.keyboard.down('Control');
    await mouse.down();
    await mouse.move(rect.x+86,rect.y+78,{steps:4});
    assert.ok(await get('.fx-marquee').isVisible());
    await mouse.up();
    await page.keyboard.up('Control');
    await mouse.move(x+48,y+29);
    await mouse.down();
    await mouse.move(x+26,y+13);
    await page.evaluate(()=>window.dispatchEvent(new Event('blur')));
    await mouse.up();
    assert.ok(!await view.evaluate(e=>e.classList.contains('panning')));
    await key('v');
    assert.equal(await selectedTool(),'select');
    assert.ok(!await get('.bounds').evaluate(e=>e.inert));
    await view.focus();
    await key('Control+z');
    assert.equal(await get('.fx-card').count(),0);
    await key('Control+y');
    assert.deepEqual(await layout(),before);
    await view.focus();
    await key('Tab');
    const search=get('.patch-menu input[type=search]');
    await search.pressSequentially('hv');
    assert.equal(await search.inputValue(),'hv');
    assert.equal(await selectedTool(),'select');
    await key('Escape');
    await view.focus();
    await key('h');
    await action('fit'); // remount must retain tool but not persist it to disk
    assert.equal(await selectedTool(),'hand');
    await page.setViewportSize({width:820,height:680});
    await tool.click();
    const menu=await get('.canvas-tool-menu').boundingBox();
    assert.ok(menu.x>=0 && menu.x+menu.width<=820);
    await get('[role=menuitemradio][data-tool=select]').click();
    assert.equal(await selectedTool(),'select');
    await get('[data-canvas-settings]').click();
    await get('[data-canvas-mode="standard"] input').check();
    await key('Escape');
    await view.focus();
    await key('h');
    const at=await view.boundingBox();
    await mouse.move(at.x+30,at.y+60);
    await mouse.down();
    await mouse.move(at.x+105,at.y+30);
    assert.ok(!await get('.fx-marquee').isVisible());
    await mouse.up();
    await key('v');
    assert.equal(await view.getAttribute('data-navigation'),'standard');
    assert.equal(await page.evaluate(()=>window.traffic.filter(x=>['start','mix','record'].includes(x.action)).length),0);
    // An in-flight camera transition followed by a Hand drag must not
    // intercept a bare emergency stop or send a parameter change.
    await action('probe');
    await view.focus();
    await key('h');
    assert.equal(await selectedTool(),'hand');
    await page.emulateMedia({reducedMotion:'no-preference'});
    const writes=()=>page.evaluate(()=>window.traffic.filter(x=>x.action==='mix').length);
    const baseline=await writes();
    await key('Control+m');
    await key('f');
    const area=await view.boundingBox();
    await mouse.move(area.x+95,area.y+55);
    await mouse.down();
    await mouse.move(area.x+195,area.y+105,{steps:4});
    assert.equal(await writes(),baseline);
    await key('F8');
    await mouse.up();
    await get('[data-action=probe]').first().waitFor();
    assert.equal(await page.evaluate(()=>window.traffic.filter(x=>x.action==='stop').length),1);
  } finally { await page.close(); }
}
