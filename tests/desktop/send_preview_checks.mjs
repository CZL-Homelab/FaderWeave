// SPDX-License-Identifier: AGPL-3.0-only
import assert from 'node:assert/strict';

// Canvas send preview opened from an input node during the silent probe.
// Preview flips are transient UI state: the table compares before and after
// per output, never edits the routing graph or saved scenes, never reaches
// the host as live audio, key or device traffic, and clears on input change
// and close. The check stops the probe and closes its fresh page at the end.
export async function sendPreviewChecks(page) {
  const get = selector => page.locator(selector).first();
  const action = key => get('[data-action="' + key + '"]').click();
  const input = () => get('[data-preview-input]');
  const row = bus => get('[data-preview-output="' + bus + '"]');
  const flip = bus => get('[data-preview-flip="' + bus + '"]');
  const traffic = () => page.evaluate(() => window.traffic.map(item => item.action));
  const saved = () => page.evaluate(() =>
    ['scenes', 'templates'].map(key => localStorage.getItem('fw.studio.' + key + '.v1')));
  const settle = () => page.evaluate(() => new Promise(resolve =>
    requestAnimationFrame(() => requestAnimationFrame(resolve))));
  const graphState = () => page.evaluate(() => ({
    boxes: [...document.querySelectorAll('.node,.fx-card,.fx-frame')].map(el => {
      const position = new DOMMatrix(el.style.transform);
      return [el.dataset.fxKey || el.dataset.node || 'frame',
        el.offsetLeft + position.e, el.offsetTop + position.f, el.offsetWidth, el.offsetHeight].join(',');
    }).sort(),
    links: [...document.querySelectorAll('.wire,.fx-arc')].map(el => {
      const {path, scope, from, to, port} = el.dataset;
      return [path, scope, from, to, port].join('/');
    }).sort()
  }));
  const openPreview = async id => {
    await page.locator('.node[data-node="' + id + '"] .node-id').first().click({button: 'right'});
    const entry = get('.patch-menu [data-patch="send-preview"]');
    await entry.waitFor({state: 'visible'});
    await entry.click();
    await input().waitFor({state: 'visible'});
    await settle();
  };
  const closePreview = async () => {
    await input().focus();
    await page.keyboard.press('Escape');
    await input().waitFor({state: 'hidden'});
    await settle();
  };

  // Fresh simulated Chinese session: only the synthetic probe runs.
  assert.deepEqual(await traffic(), []);
  await action('probe');
  await get('[data-action="stop-engine"]').waitFor({state: 'visible'});
  const start = await page.evaluate(() => window.traffic.find(item => item.action === 'start'));
  assert.ok(start, 'probe start');
  assert.equal(start.probe, true);
  assert.ok(start.inputs.every(target => target.startsWith('probe')));
  assert.ok(start.outputs.every(target => target.startsWith('null')));
  assert.deepEqual(await traffic(), ['start']);

  // Switch to the canvas and remember its untouched layout.
  await action('graph');
  await action('fit');
  await page.locator('.node[data-node="in1"] .node-id').waitFor({state: 'visible'});
  await settle();
  const layout = await graphState();
  const original = await saved();
  const plan = await page.evaluate(() =>
    JSON.stringify(window.traffic.find(item => item.action === 'start')?.plan));
  const undo = get('#bar [data-action="undo"]'), redo = get('#bar [data-action="redo"]');
  assert.ok(await undo.isDisabled());
  assert.ok(await redo.isDisabled());
  assert.ok(await input().isHidden(), 'no preview before opening');

  // Right-clicking the input node opens the preview on that same input.
  await openPreview('in1');
  assert.equal(await input().inputValue(), 'in1');
  const target = row('bus.A1'), mark = flip('bus.A1');
  await target.waitFor({state: 'visible'});
  await flip('bus.A1').waitFor({state: 'visible'});
  assert.equal(await mark.isChecked(), false);
  const clean = await target.innerText();
  const current = target.locator('td').nth(1), proposed = target.locator('td').nth(2);
  assert.equal(await current.innerText(),await proposed.innerText());

  // Space toggles the focused flip checkbox and keeps keyboard focus there.
  await mark.focus();
  assert.ok(await mark.evaluate(el => el === document.activeElement));
  await page.keyboard.press('Space');
  await settle();
  assert.equal(await mark.isChecked(), true);
  assert.ok(await mark.evaluate(el => el === document.activeElement));
  assert.doesNotMatch(await current.innerText(),/dB/);
  assert.match(await proposed.innerText(),/−8\.0 \/ −8\.0 dB/);
  assert.match(await page.locator('[data-preview-count]').innerText(),/1.*0/);

  // An absolute gain can accompany a flip. Bad input cannot leave stale results.
  const gain=get('[data-preview-gain="bus.A1"]');
  await gain.fill('-12.5');
  assert.match(await proposed.innerText(),/−20\.5 \/ −20\.5 dB/);
  assert.equal(await current.innerText(), '未连接');
  const impact=get('[data-preview-impact="bus.A1"]');
  assert.equal(await impact.innerText(),'矩阵接通');
  await gain.fill('13');
  assert.equal(await impact.textContent(),'');
  assert.equal(await gain.getAttribute('aria-invalid'),'true');
  assert.equal(await proposed.innerText(),'—');
  assert.equal(await row('bus.A2').locator('td').last().innerText(),'—');
  await gain.fill('0');
  assert.match(await proposed.innerText(),/−8\.0 \/ −8\.0 dB/);
  await gain.fill('-60');
  assert.match(await proposed.innerText(),/发送量为零/);
  assert.ok(await mark.isChecked());

  // Reset returns the preview row to its unflipped state.
  await action('preview-reset');
  await settle();
  assert.equal(await gain.inputValue(),'');
  assert.equal(await mark.isChecked(), false);
  assert.deepEqual(await target.innerText(), clean);

  // Adjusting a disconnected send alone cannot make it open.
  await gain.fill('12');
  assert.equal(await impact.innerText(),'矩阵仍阻断');
  assert.equal(await proposed.innerText(),await current.innerText());
  await flip('bus.A1').click();
  await settle();
  assert.equal(await mark.isChecked(), true);
  assert.notDeepEqual(await target.innerText(), clean);
  await input().selectOption('in2');
  assert.equal(await input().inputValue(), 'in2');
  assert.equal(await gain.inputValue(),'');
  await settle();
  assert.equal(await mark.isChecked(), false);
  await input().selectOption('in1');
  assert.equal(await input().inputValue(), 'in1');
  await settle();
  assert.equal(await mark.isChecked(), false);
  assert.deepEqual(await target.innerText(), clean);

  // Escape closes the preview; reopening leaves no flipped state behind.
  await flip('bus.A1').click();
  await settle();
  assert.equal(await mark.isChecked(), true);
  await closePreview();
  await openPreview('in1');
  assert.equal(await input().inputValue(), 'in1');
  assert.equal(await mark.isChecked(), false);
  assert.deepEqual(await target.innerText(), clean);
  await closePreview();

  // The preview follows whichever input node opened it.
  await openPreview('in2');
  assert.equal(await input().inputValue(), 'in2');
  assert.equal(await mark.isChecked(), false);
  await closePreview();

  // No graph, saved change or host traffic of any kind happened along the way.
  await settle();
  assert.deepEqual(await graphState(), layout);
  assert.deepEqual(await saved(), original);
  assert.deepEqual(await traffic(), ['start']);
  assert.equal(await page.evaluate(() =>
    JSON.stringify(window.traffic.find(item => item.action === 'start')?.plan)), plan);
  assert.ok(await undo.isDisabled());
  assert.ok(await redo.isDisabled());

  // Check the other entry and exit without carrying a draft across tabs.
  await page.setViewportSize({width:800,height:560});
  await action('signals');
  const tab = page.locator('[data-action="signal-tab"][data-id="sendPreview"]');
  await tab.click();
  assert.ok(await get('#studio-panel').evaluate(el=>el.scrollWidth<=el.clientWidth+1));
  await input().selectOption('in1');
  await mark.check();
  await page.locator('[data-action="signal-tab"][data-id="byListener"]').click();
  await tab.click();
  assert.equal(await mark.isChecked(),false);
  await mark.check();
  const commands=await traffic();
  assert.ok(commands.every(name=>name==='start' || name==='inspectInput'));

  // Bare F8 discards an open draft and stops the probe. No mix or device message.
  await page.keyboard.press('F8');
  await get('[data-action="probe"]').waitFor({state: 'visible'});
  assert.equal(await input().count(),0);

  // An uncommitted fader drag must only enter history on its own change.
  await action('mixer');
  const fader=get('input[data-field="fader"][data-id="in1"]');
  await fader.evaluate(el=>{
    el.value='100';
    el.dispatchEvent(new Event('input',{bubbles:true}));
  });
  await action('signals');
  await tab.click();
  assert.equal(await mark.isChecked(),false);
  await mark.check();
  await input().selectOption('in2');
  await closePreview();
  assert.ok(await undo.isDisabled());
  await fader.dispatchEvent('change');
  assert.ok(await undo.isEnabled());
  assert.deepEqual(await traffic(), [...commands, 'stop']);
  await page.close();
}

// In the two-window Interview fixture, the pad still owns the real mute.
// The modal keeps its keyboard focus and recomputes just the proposal.
export async function previewPadMute(page,mute) {
  await page.locator('[data-action="signals"]').first().click();
  await page.locator('[data-action="signal-tab"][data-id="sendPreview"]').click();
  await page.locator('[data-preview-input]').selectOption('in2');
  const mark=page.locator('[data-preview-flip="bus.A3"]');
  const proposed=page.locator('[data-preview-output="bus.A3"] td').last();
  const traffic=()=>page.evaluate(()=>window.traffic.map(item=>item.action));
  const before=await traffic();
  await mark.focus();
  await page.keyboard.press('Space');
  assert.match(await proposed.innerText(),/−12\.0 \/ −12\.0 dB.*可能回送给本人/);
  // A hidden Studio can still accept a pad mute. Paint on restore only.
  const hidden=value=>page.evaluate(value=>{
    if (value) Object.defineProperty(document,'hidden',{value,configurable:true});
    else delete document.hidden;
    document.dispatchEvent(new Event('visibilitychange'));
  },value);
  const impact=page.locator('[data-preview-impact="bus.A3"]');
  assert.equal(await impact.innerText(),'矩阵接通');
  await hidden(true);
  await mute.click();
  await page.waitForFunction(()=>window.traffic.at(-1)?.action==='mix');
  assert.match(await proposed.innerText(),/−12\.0 \/ −12\.0 dB/);
  assert.equal(await impact.innerText(),'矩阵接通');
  await hidden(false);
  assert.equal(await impact.innerText(),'矩阵仍阻断');
  await proposed.filter({hasText:'已静音'}).waitFor();
  assert.doesNotMatch(await proposed.innerText(),/dB/);
  assert.ok(await mark.isChecked());
  assert.ok(await mark.evaluate(el=>el===document.activeElement));
  await page.keyboard.press('Control+z');
  assert.ok(await mark.isChecked());
  assert.match(await proposed.innerText(),/已静音/);
  await page.keyboard.press('Escape');
  await mark.waitFor({state:'detached'});
  assert.deepEqual(await traffic(),[...before,'mix']);
}
