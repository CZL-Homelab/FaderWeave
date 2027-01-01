// SPDX-License-Identifier: AGPL-3.0-only
import assert from 'node:assert/strict';
import { frameChecks } from './frame_checks.mjs';

export async function patchChecks(page) {
  const click=selector=>page.locator(selector).first().click();
  const action=key=>click('[data-action="'+key+'"]');
  const command=key=>click('.patch-menu [data-patch="'+key+'"]');
  const view=page.locator('.viewport');
  const menu=page.locator('.patch-menu');
  const right=async selector=>page.locator(selector).first().click({button:'right'});
  const cards=page.locator('.fx-card');
  const blank=()=>view.click({button:'right',position:{x:10,y:8}});
  await action('graph');
  if (await page.locator('#graph-link').getAttribute('aria-pressed')==='false') await click('#graph-link');
  const path=await page.locator('.graph-route [data-action=workflow]').getAttribute('data-id');
  await click('.graph-route [data-action=workflow]');
  await menu.locator('input').fill('shortIR');
  await menu.locator('input').press('Enter');
  const original=page.locator('[data-fx-key="'+path+'/n1"]');
  assert.equal(await cards.count(),1);
  assert.equal(await original.getAttribute('data-kind'),'shortIR');
  assert.equal(await page.locator('#workflow[open]').count(),0);
  assert.equal(await page.locator('.fx-arc').count(),2);
  await right('.fx-title');
  await command('parallel');
  assert.equal(await cards.count(),2);
  assert.equal(await page.locator('.fx-arc').count(),4);
  await right('[data-kind=shortIR] .fx-title');
  await command('bypass');
  assert.equal(await original.getAttribute('data-bypass'),'true');
  // The bypassed card stays selected, and that selection's toolbar is a real
  // pointer target over the fixed blank corner. Clear the selection with a
  // real Escape, prove the toolbar retired and the corner stays empty board,
  // then double-click the same spot and keep every assertion below.
  await view.focus();
  await page.keyboard.press('Escape');
  assert.equal(await page.locator('.fx-card.fx-selected').count(),0);
  assert.ok(await page.locator('.fx-toolbox').isHidden(),'the cleared selection hides the toolbar');
  const corner=await view.evaluate((el,point)=>{
    const r=el.getBoundingClientRect();
    const hit=document.elementFromPoint(r.left+point.x,r.top+point.y);
    const blocker=hit?.closest('.node,.fx-card,.wire,.fx-arc,.fx-knot,.fx-frame,.fx-sum,.fx-toolbox,.patch-menu,.canvas-map,button,input,textarea');
    return hit?{tag:hit.tagName,cls:hit.getAttribute('class')||'',inside:el.contains(hit),
      blocker:blocker?blocker.tagName+'.'+(blocker.getAttribute('class')||''):''}:null;
  },{x:10,y:8});
  assert.ok(corner&&corner.inside&&!corner.blocker,'blank corner (10,8) must be empty board: '+JSON.stringify(corner));
  await view.dblclick({position:{x:10,y:8}});
  await command('chorus');
  assert.equal(await cards.count(),3);
  await right('[data-kind=chorus] .fx-title');
  await page.keyboard.press('Escape');
  assert.equal(await menu.count(),0);
  await action('fit');
  await action('in');
  await page.locator('.canvas-map-toggle').click();
  assert.equal(await page.locator('.canvas-map-toggle').getAttribute('aria-expanded'),'false');
  await page.locator('.canvas-map-toggle').click();
  await page.locator('.canvas-map-board').click({position:{x:5,y:5}});
  assert.ok(await view.evaluate(el=>el.scrollLeft<3));
  await action('fit');
  await frameChecks(page);
  await view.focus();
  await page.keyboard.press('Control+a');
  await page.keyboard.press('Control+b');
  assert.equal(await page.locator('.fx-card[data-bypass=true]').count(),3);
  await page.keyboard.press('Control+b');
  assert.equal(await page.locator('.fx-card[data-bypass=true]').count(),0);
  await page.keyboard.press('Control+z');
  await page.keyboard.press('Control+z');
  assert.equal(await original.getAttribute('data-bypass'),'true');
  await view.focus();
  await page.keyboard.press('Control+a');
  await page.keyboard.press('Control+m');
  assert.equal(await page.locator('.fx-card[data-muted=true]').count(),3);
  await page.keyboard.press('Control+m');
  assert.equal(await page.locator('.fx-card[data-muted=true]').count(),0);
  await view.focus();
  await page.keyboard.press('Escape');
  await right('[data-kind=chorus] .fx-title');
  await command('delete');
  assert.equal(await cards.count(),2);
  await page.keyboard.press('Control+z');
  assert.equal(await cards.count(),3);
  await page.keyboard.press('Control+Shift+z');
  assert.equal(await cards.count(),2);

  // Insert on one real branch. Feedback must be rejected without
  // changing either the graph or its other branch.
  const wire=page.locator('.fx-arc[data-from=n1][data-to=n2] .hit');
  const spot=await wire.evaluate(line=>{
    const p=line.getPointAtLength(line.getTotalLength()*.5).matrixTransform(line.getScreenCTM());
    return {x:p.x,y:p.y};
  });
  await page.mouse.click(spot.x,spot.y,{button:'right'});
  await command('add');
  await command('gain');
  assert.equal(await page.locator('.fx-arc[data-from=n1][data-to=n3]').count(),1);
  assert.equal(await page.locator('.fx-arc[data-from=n3][data-to=n2]').count(),1);
  await page.locator('.fx-card[data-kind=gain] [data-port=out]').dragTo(original.locator('[data-port=in]'));
  assert.ok(await page.locator('.fx-feedback').isVisible());
  assert.equal(await page.locator('.fx-arc[data-from=src][data-to=n1]').count(),1);
  await original.locator('.fx-title').click({button:'right'});
  await command('mixer');
  const send=page.locator('.desk .send-pad.strip-located[data-id="'+path+'"]');
  await send.waitFor();
  assert.equal(await send.getAttribute('aria-pressed'),'true');
  await click('.send-row [data-action="strip-graph"][data-id="'+path+'"]');
  await action('fit');
  await right('.node.sink .node-id');
  await command('add');
  await command('voiceColor');
  // Scope to the card: the node library's entry carries data-kind too.
  assert.ok(await page.locator('.fx-card[data-kind=voiceColor] [data-fx-xy]').isVisible());
  assert.match(await page.locator('.fx-card[data-kind=voiceColor]').getAttribute('data-scope'),/^bus\./);
  const xy=page.locator('.fx-card[data-kind=voiceColor] [data-fx-xy]');
  await xy.click({position:{x:28,y:21}});
  assert.equal(await page.locator('#workflow[open]').count(),0);
  await action('fit');
  await page.locator('.node.src .node-id').first().dblclick();
  await page.waitForSelector('body.inspecting',{state:'attached'});
  await page.setViewportSize({width:800,height:560});
  await page.keyboard.press('Escape');
  await blank();
  await command('add');
  assert.ok(await menu.evaluate(el=>{
    const r=el.getBoundingClientRect();
    return r.left>=0 && r.top>=0 && r.right<=innerWidth && r.bottom<=innerHeight;
  }));
  await page.keyboard.press('Escape');
  assert.equal(await page.evaluate(()=>window.traffic.filter(x=>['start','mix','record'].includes(x.action)).length),0);
  await page.close();
}
