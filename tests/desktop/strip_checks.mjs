// SPDX-License-Identifier: AGPL-3.0-only
import assert from 'node:assert/strict';

// All endpoints come from the in-memory browser host in browser.mjs.
export async function stripChecks(page,dev) {
  const action=key=>page.locator(`[data-action="${key}"]`).first().click();
  const option=(key,id)=>page.locator(`#studio-panel [data-action="${key}"][data-id="${id}"]`).click();
  const slot=id=>page.locator(`[data-slot="${id}"] select`);
  const strip=id=>page.locator(`.desk .strip[data-id="${id}"]`);
  const visible=()=>page.locator('.desk .strip').evaluateAll(rows=>rows.map(row=>row.dataset.id));
  const traffic=()=>page.evaluate(()=>window.traffic.map(row=>row.action));
  const close=()=>page.keyboard.press('Escape');
  const layout=()=>page.locator('#bar [data-action="strip-layout"]').click();
  const stripKey='fw.studio.strips.v1';
  const prefs=()=>page.evaluate(prefix=>Object.entries(localStorage).filter(([key])=>key.startsWith(prefix)),stripKey);

  // An empty draft can be fully hidden and restored from either view.
  await layout();
  await action('strip-assigned');
  await close();
  assert.deepEqual(await visible(),[]);
  await action('graph');
  assert.equal(await page.locator('[data-node]').count(),0);
  await page.locator('.strip-empty button').click();
  await option('strip-pin','in1');
  await close();
  assert.equal(await page.locator('[data-node]').count(),1);
  assert.equal(await page.locator('#graph-link').count(),0);
  await layout();
  await action('strip-all');
  await close();
  assert.equal(await page.locator('[data-node]').count(),6);
  await action('mixer');
  assert.deepEqual(await traffic(),[]);

  await action('devices');
  await page.locator('[data-size="inputs"]').selectOption('8');
  await page.locator('[data-size="buses"]').selectOption('8');
  await slot('in2').selectOption(dev('i',1));
  await slot('in8').selectOption(dev('l',6));
  await slot('bus.A1').selectOption(dev('o',4));
  await slot('bus.B1').selectOption(dev('o',5));
  await action('apply-devices');
  const send=page.locator('.desk .send-pad[data-id="in8:B1"]');
  await send.click();
  await strip('in8').locator('.strip-head').click();
  await action('save');
  await page.locator('#scene-title').fill('Synthetic layout');
  await action('save-scene');
  const before=await traffic();
  await layout();
  await option('strip-density','compact');
  await close();
  for (const lang of ['zh','en']) {
    for (const [width,height] of [[1440,900],[1280,720],[800,560]]) {
      await page.setViewportSize({width,height});
      assert.ok(await page.evaluate(()=>{
        const desk=document.querySelector('.desk.strip-compact');
        const tooWide=el=>el.scrollWidth>el.clientWidth+2;
        return !tooWide(document.documentElement) && (innerWidth<1280 || !tooWide(desk)) &&
          ![...document.querySelectorAll('.pad,.send-pad,#bar .tool')].some(tooWide);
      }),lang+' · '+width);
    }
    await action('lang');
  }
  await page.setViewportSize({width:1440,height:900});
  await layout();
  await action('strip-assigned');
  await option('strip-pin','in4');
  await close();
  assert.deepEqual(await visible(),['in2','in4','in8','bus.A1','bus.B1']);
  await strip('in4').click({button:'right'});
  await close();
  assert.equal(await page.locator('.strip').count(),5);
  await strip('in4').click({button:'right'});
  await action('strip-hide');
  assert.deepEqual(await visible(),['in2','in8','bus.A1','bus.B1']);
  await strip('in8').locator('.strip-jump').click();
  assert.equal(await page.locator('[data-node]').count(),4);
  assert.equal(await page.locator('#graph-source').inputValue(),'in8');
  assert.equal(await page.locator('#graph-bus').inputValue(),'bus.B1');
  assert.ok(await page.locator('.node.strip-located[data-node="in8"]').isVisible());
  assert.equal(await page.locator('.wire').count(),1);
  await action('strip-mixer');
  assert.ok(await send.evaluate(button=>button.classList.contains('strip-located')));
  assert.ok(await page.locator('.send-row.strip-located[data-strip-send="in8:B1"]').isVisible());
  await page.keyboard.press('Enter');
  assert.equal(await send.getAttribute('aria-pressed'),'true');
  await page.locator('.send-row [data-action="strip-graph"][data-id="in8:A1"]').click();
  assert.equal(await page.locator('#graph-link').getAttribute('aria-pressed'),'false');
  await page.locator('.send-row [data-action="strip-graph"][data-id="in8:B1"]').click();
  assert.ok(await page.locator('.wire.current[data-path="in8:B1"]').isVisible());
  await action('strip-mixer');
  assert.deepEqual(await traffic(),before);
  assert.equal(await page.locator('#bar .changed').count(),0);
  await layout();
  await page.locator('[data-strip="in8"]').uncheck();
  await close();
  assert.equal(await page.locator('#bar [data-filtered=assigned]').count(),1);
  await action('matrix');
  assert.equal(await page.locator('#modal td').count(),64);
  assert.equal(await page.locator('#modal [data-action="route"][aria-pressed=true]').count(),1);
  await close();
  const saved=await prefs();
  assert.doesNotMatch(JSON.stringify(saved),/USB|Studio|Virtual cable|Synthetic|[a-f0-9]{64}/);
  await page.reload();
  await action('scenes');
  await action('load-scene');
  await page.locator('.desk.strip-compact .strip[data-id="in2"]').waitFor();
  assert.deepEqual(await visible(),['in2','bus.A1','bus.B1']);
  await layout();
  await page.locator('[data-strip="in8"]').check();
  await close();
  assert.equal(await send.getAttribute('aria-pressed'),'true');

  // Run a silent test. View operations never send a mix command, reset a
  // mute, edit a route or persist the temporary channel selection.
  const normal=await prefs();
  await action('probe');
  await page.locator('[data-action="stop-engine"]').waitFor();
  const running=await traffic();
  await layout();
  await page.locator('[data-strip="in1"]').uncheck();
  await close();
  await action('graph');
  assert.equal(await page.locator('[data-node="in1"]').count(),0);
  await action('mixer');
  await strip('in2').click({button:'right'});
  await close();
  assert.deepEqual(await traffic(),running);
  await layout();
  await page.keyboard.press('F8');
  await page.locator('[data-action="probe"]').waitFor();
  assert.equal(await page.locator('dialog[open]').count(),0);
  assert.deepEqual(await prefs(),normal);
  assert.deepEqual(await visible(),['in2','in8','bus.A1','bus.B1']);
  assert.equal((await traffic()).filter(key=>key==='stop').length,1);
  await page.close();
}
