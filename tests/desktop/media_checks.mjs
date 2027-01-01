// SPDX-License-Identifier: AGPL-3.0-only
import assert from 'node:assert/strict';

export async function mediaChecks(page, output) {
  const click=key=>page.locator('[data-action="'+key+'"]').first().click();
  const pick=id=>page.locator('[data-slot="'+id+'"] select');
  const menu=page.locator('#studio-panel');
  const status=menu.locator('[data-media-status]');
  const sent=()=>page.evaluate(()=>window.traffic.filter(msg=>msg.action==='media'));
  const reply=(state,seconds=0,slot=1)=>page.evaluate(data=>window.respond({...data,run:window.activeRun}),
    {type:'media',state,seconds,slot});
  await click('devices');
  await pick('in1').selectOption('m:player');
  await pick('bus.A1').selectOption(output);
  await click('apply-devices');
  await page.locator('.strip[data-id="in1"] [data-action=route]').first().click();
  await click('media-player');
  assert.equal(await menu.locator('[data-action=media-file]').count(),0);
  assert.equal(await menu.locator('#media-link,[data-action=media-url]').count(),0);
  assert.match(await menu.locator('[data-media-source=file]').innerText(),/FLAC/);
  assert.match(await menu.locator('[data-media-source=https]').innerText(),/32 MiB.*60/);
  assert.deepEqual(await sent(),[]);
  await page.keyboard.press('Escape');
  await click('run-audio');
  await click('confirm-start');
  await page.waitForSelector('[data-action=stop-engine]');
  assert.deepEqual(await sent(),[]);
  await click('media-player');
  await click('media-file');
  const file=(await sent()).at(-1);
  assert.deepEqual(file,{action:'media',op:'file',slot:1,run:1});
  await reply('playing',99,2);
  assert.match(await status.innerText(),/请选择/);
  await reply('playing',71);
  assert.equal(await menu.locator('[data-media-time]').innerText(),'1:11');
  await click('media-pause');
  await reply('paused',72);
  await page.keyboard.press('Escape');
  await click('graph');
  await click('media-player');
  await click('media-resume');
  await reply('playing',73);
  await click('media-stop');
  assert.deepEqual((await sent()).map(m=>m.op),['file','pause','resume','stop']);
  await reply('idle');
  const link=menu.locator('#media-link'),error=menu.locator('#form-error');
  for (const [value,reason] of [
    ['file:///tmp/example',/HTTPS/],['https://audio.example:443/song',/端口/],
    ['https://audio.example/',/路径/],['https://audio.example/'+'x'.repeat(2048),/2,048/]
  ]) {
    await link.fill(value);
    await click('media-url');
    assert.equal((await sent()).length,4);
    assert.ok(await error.isVisible());
    assert.match(await error.innerText(),reason);
    assert.doesNotMatch(await error.innerText(),/audio\.example|tmp/);
    assert.equal(await link.getAttribute('aria-invalid'),'true');
    assert.ok(await link.evaluate(el=>el===document.activeElement));
  }
  const url='https://audio.example/clip.wav?test=1';
  await link.fill(url);
  assert.ok(await error.isHidden());
  assert.equal(await link.getAttribute('aria-invalid'),null);
  await click('media-url');
  assert.deepEqual((await sent()).at(-1),{...file,op:'url',url});
  assert.equal(await menu.locator('#media-link').inputValue(),'');
  assert.ok(!JSON.stringify(await page.evaluate(()=>({...localStorage}))).includes('audio.example'));
  await reply('loading');
  await reply('failed');
  assert.match(await status.innerText(),/失败/);
  await page.setViewportSize({width:800,height:560});
  assert.ok(await menu.evaluate(el=>el.scrollWidth<=el.clientWidth+1));
  await page.keyboard.press('Escape');
  await click('stop-engine');
  await click('probe');
  assert.equal(await page.locator('[data-action=media-player]').count(),0);
  assert.equal((await sent()).length,5);
  await page.close();
}
