// SPDX-License-Identifier: AGPL-3.0-only
// Isolated browser profile, loopback origins, synthetic data, no audio devices.
import assert from 'node:assert/strict';
import { createRequire } from 'node:module';
import { mkdir } from 'node:fs/promises';
import { fileURLToPath } from 'node:url';
import { buildDemo } from '../scripts/build-demo.mjs';
import { checkCustomTheme, checkThemes } from './themes.mjs';
import { startLocal } from '../services/local.mjs';
import { wire, meterFrame, engineInfo } from './fixtures.mjs';
import { snapshot, update, meters, status } from '../adapters/hydra/protocol.mjs';

const { chromium } = createRequire(import.meta.url)('playwright-core');
const browser = await chromium.launch({
  channel: process.env.FW_BROWSER || 'chrome',
  headless: true,
  args: ['--disable-background-networking', '--disable-component-update', '--disable-sync']
});
const offline = await startLocal();
let publish;
const live = await startLocal({
  hydra: { code: 'TEST-2345' },
  observe: ({ emit }) => { publish = emit; return () => {}; }
});
const problems = [];
const origins = new Set([offline.url, live.url].map(url => new URL(url).origin));
async function createPage(width, height, reducedMotion = 'reduce') {
  const page = await browser.newPage({ viewport: { width, height }, reducedMotion, locale: 'zh-CN' });
  page.setDefaultTimeout(4500);
  // Allow a cold Chrome navigation on shared runners the same budget as
  // Studio. Control and assertion timeouts remain unchanged.
  page.setDefaultNavigationTimeout(15000);
  page.on('pageerror', error => problems.push(error.message));
  page.on('console', msg => { if (msg.type() === 'error') problems.push(msg.text()); });
  await page.route('**/*', route => {
    const url = new URL(route.request().url());
    if (origins.has(url.origin) || (url.protocol === 'file:' && url.pathname.endsWith('/FaderWeave-Demo.html'))) {
      return route.continue();
    }
    problems.push('Unexpected external request');
    return route.abort();
  });
  return page;
}
const action = (page, key) => page.locator(`[data-action="${key}"]`).first();
const strip = (page, id) => page.locator(`.strip[data-id="${id}"]`);
const pressed = async locator => (await locator.getAttribute('aria-pressed')) === 'true';

async function desktop() {
  const page = await createPage(1440,900,'no-preference');
  await page.goto(offline.url);
  await page.waitForSelector('.strip');
  assert.equal(await page.locator('.strip').count(), 6);
  assert.equal(await page.locator('.strip.selected').getAttribute('data-id'), 'in2');
  const mic = strip(page, 'in2');
  const fader = mic.locator('input');
  const box = await fader.boundingBox();
  const x = box.x + box.width/2;
  await page.mouse.move(x, box.y + box.height*0.3);
  await page.mouse.down();
  await page.mouse.move(x, box.y + box.height*0.7, { steps: 10 });
  await page.mouse.up();
  assert.ok(Number(await fader.inputValue()) < 350);
  assert.equal(await pressed(mic.locator('.mute')),false);
  const changed = await mic.locator('output').textContent();
  assert.notEqual(changed,'−2.5');
  await action(page,'graph').click();
  assert.equal(await page.locator('[data-node="in2"] output').textContent(),changed);
  await action(page,'undo').click();
  assert.equal(await page.locator('[data-node="in2"] output').textContent(),'−2.5');
  await action(page,'redo').click();
  assert.equal(await page.locator('[data-node="in2"] output').textContent(),changed);
  await action(page,'reset').click();
  await action(page,'mixer').click();
  await fader.dblclick();
  assert.equal(await mic.locator('output').textContent(),'0.0');
  await action(page,'graph').click();
  await page.locator('#scene').selectOption('share');
  assert.equal(await page.locator('.wire').count(),5);
  assert.ok(await page.locator('.lights i').count() > 0);
  await action(page,'motion').click();
  assert.equal(await page.locator('.lights i').count(),0);
  const music = page.locator('[data-node="in5"]');
  await music.click();
  assert.ok(await pressed(music));
  const before = await music.boundingBox();
  await page.mouse.move(before.x + 34,before.y + 34);
  await page.mouse.down();
  await page.mouse.move(before.x + 120, before.y + 48, { steps: 8 });
  await page.mouse.up();
  assert.ok((await music.boundingBox()).x > before.x + 60);
  await action(page,'arrange').click();
  assert.ok(Math.abs((await music.boundingBox()).x - before.x) < 1);
  await action(page,'in').click();
  assert.ok(parseInt(await page.locator('#zoom').textContent()) > 100);
  await action(page,'fit').click();
  await action(page,'mixer').click();
  assert.equal(await page.locator('.strip.selected').getAttribute('data-id'), 'in5');
  await mic.locator('.mute').click();
  assert.ok(await pressed(mic.locator('.mute')));
  const voices = page.locator('.summary[data-role="chat"]');
  assert.doesNotMatch(await voices.innerText(),/麦克风/);
  assert.match(await voices.innerText(),/音乐/);
  await action(page,'graph').click();
  assert.equal(await page.locator('.wire.gated').count(),1);
  await action(page,'matrix').click();
  const cell = page.locator('dialog [data-id="in6:B1"]');
  await cell.click();
  assert.ok(await pressed(cell));
  await page.keyboard.press('Escape');
  assert.match(await page.locator('#alerts').textContent(),/回声/);
  await page.locator('#scene').selectOption('solo');
  assert.match(await page.locator('#alerts').textContent(),/独听优先/);
  await page.locator('#scene').selectOption('call');
  await action(page,'mixer').click();
  await mic.locator('.strip-head').click();
  await page.locator('#balance').press('ArrowRight');
  assert.equal(await page.locator('[data-pan]').textContent(),'右 1');
  await page.locator('[data-field="send"][data-id="in2:B1"]').press('ArrowLeft');
  assert.equal(await page.locator('[data-send="in2:B1"]').textContent(),'−0.5 dB');
  await action(page,'lang').click();
  assert.match(await mic.innerText(), /Microphone/);
  await action(page,'help').click();
  assert.match(await page.locator('dialog').innerText(), /AudioRouter/);
  await page.keyboard.press('Escape');
  await page.reload();
  await page.waitForSelector('.strip');
  assert.match(await mic.innerText(), /Microphone/);
  assert.equal(await mic.locator('output').textContent(), '−2.5');
  await page.close();
  console.log('Demo: drag, selection, sends, mute, Solo, scenes, history, graph, matrix and language passed');
}

async function numericEntry() {
  const page = await createPage(1440, 900, 'no-preference');
  await page.goto(offline.url);
  await page.waitForSelector('.strip');
  // in2 is selected by default, so its inspector shows pan and sends.
  const send = 'input[data-field="send"][data-id="in2:B1"]';
  const pan = 'input[data-field="pan"][data-id="in2"]';
  const entryFor = selector => page.locator(selector + ' + .numeric-entry');
  const editor = () => page.locator('.numeric-editor');
  const openEditor = async selector => {
    await entryFor(selector).click();
    await editor().waitFor({ state: 'visible' });
    return editor();
  };
  const commit = async (field, value) => {
    await field.fill(value);
    await page.keyboard.press('Enter');
    await field.waitFor({ state: 'detached' });
  };
  const assertSend = async (id, value, output) => {
    await page.waitForFunction(([selector, wanted]) =>
      document.querySelector(selector)?.value === wanted,
      [`input[data-field="send"][data-id="${id}"]`, value]);
    assert.equal(await page.locator(`[data-send="${id}"]`).textContent(), output);
    assert.match(await entryFor(`input[data-field="send"][data-id="${id}"]`).textContent(), /dB/);
  };
  // (1) Inspector send: type a dB value, Enter commits to slider + <output>.
  assert.equal(await page.locator(send).inputValue(), '0');
  assert.equal(await page.locator('[data-send="in2:B1"]').textContent(), '0.0 dB');
  await commit(await openEditor(send), '-3.5');
  await assertSend('in2:B1', '-3.5', '−3.5 dB');
  // (2) Esc cancels a typed value without touching the slider or <output>.
  {
    const field = await openEditor(send);
    await field.fill('5');
    await page.keyboard.press('Escape');
    await field.waitFor({ state: 'detached' });
  }
  assert.equal(await page.locator(send).inputValue(), '-3.5');
  assert.equal(await page.locator('[data-send="in2:B1"]').textContent(), '−3.5 dB');
  // (3) Unparsable and out-of-range input is rejected, never clamped.
  for (const bad of ['abc', '99', '-61']) {
    await commit(await openEditor(send), bad);
    assert.equal(await page.locator(send).inputValue(), '-3.5', bad);
    assert.equal(await page.locator('[data-send="in2:B1"]').textContent(), '−3.5 dB', bad);
  }
  // (4) Pan takes plain numbers: negative is left, positive is right.
  assert.equal(await page.locator(pan).inputValue(), '0');
  await commit(await openEditor(pan), '-25');
  await page.waitForFunction(selector => document.querySelector(selector)?.value === '-25', pan);
  assert.equal(await page.locator('[data-pan="in2"]').textContent(), '左 25');
  await commit(await openEditor(pan), '30');
  await page.waitForFunction(selector => document.querySelector(selector)?.value === '30', pan);
  assert.equal(await page.locator('[data-pan="in2"]').textContent(), '右 30');
  // (5) Undo after a numeric commit restores the previous mix value.
  // (#graph-send's route editor only exists in the Studio host's local mix,
  // so its numeric entry is covered by tests/desktop/browser.mjs.)
  await action(page, 'undo').click();
  await page.waitForFunction(selector => document.querySelector(selector)?.value === '-25', pan);
  assert.equal(await page.locator('[data-pan="in2"]').textContent(), '左 25');
  // (6) Vertical fader: the 0..1000 position rounds -59.9 to 0 (-60/-inf),
  // so a typed -59.9 must reach the model exactly, the entry and
  // aria-valuetext show -59.9 dB, and the slider stays at position 0.
  const fader = 'input[data-field="fader"][data-id="in2"]';
  const faderEntry = entryFor(fader);
  await commit(await openEditor(fader), '-59.9');
  await page.waitForFunction(selector => document.querySelector(selector)?.dataset.numericDb === '-59.9', fader);
  assert.match(await page.locator(fader).getAttribute('aria-valuetext'), /59\.9 dB/);
  assert.match(await faderEntry.textContent(), /59\.9 dB/);
  assert.equal(await page.locator(fader).inputValue(), '0');
  assert.match(await page.locator('[data-gain="in2"]').textContent(), /59\.9/);
  // Typing -60 keeps the close semantics: -60 / -inf, position 0.
  await commit(await openEditor(fader), '-60');
  await page.waitForFunction(selector => document.querySelector(selector)?.dataset.numericDb === '-60', fader);
  assert.match(await page.locator(fader).getAttribute('aria-valuetext'), /∞ dB/);
  assert.match(await faderEntry.textContent(), /∞ dB/);
  assert.equal(await page.locator(fader).inputValue(), '0');
  // Undo restores the exact -59.9 model value, not the position rounding.
  await action(page, 'undo').click();
  await page.waitForFunction(selector => document.querySelector(selector)?.dataset.numericDb === '-59.9', fader);
  assert.match(await faderEntry.textContent(), /59\.9 dB/);
  await page.close();
  console.log('Numeric entry: inspector send, Esc, invalid input, pan, undo, fader -59.9/-60 round-trip passed');
}

async function sizes() {
  const page = await createPage(1280,720);
  await page.goto(offline.url);
  for (const [width,height] of [[1280,720],[1440,900],[1024,768],[768,1024],[390,844],[320,660]]) {
    await page.setViewportSize({ width, height });
    for (const view of ['mixer','graph']) {
      await action(page,view).click();
      await page.waitForFunction(() => document.querySelector('#workspace').children.length === 2);
      const sizes = await page.evaluate(() => {
        const surface = document.querySelector('.viewport, .desk');
        return {
          page: document.documentElement.scrollWidth, height: document.body.scrollHeight,
          visible: surface.clientWidth, content: surface.scrollWidth,
          horizontal: document.body.scrollWidth
        };
      });
      assert.ok(sizes.page <= width && sizes.horizontal <= width, 'Page overflow at ' + width);
      if (width >= 1280) assert.ok(sizes.height <= height, 'Desktop overflow at ' + width);
      if (width >= 1280 || view === 'graph') {
        assert.ok(sizes.content <= sizes.visible + 1, 'Clipped ' + view + ' at ' + width);
      }
      assert.equal(await page.locator('.lights i').count(),0, 'Respect reduced motion');
    }
  }
  await page.close();
  console.log('Layout: six widths, two views and reduced motion passed');
}

async function readOnly() {
  const page = await createPage(1440,900);
  const frame = wire();
  frame.inputs[1].name = '<img src=x onerror="throw 1">';
  const data = snapshot(frame);
  publish({ type: 'snapshot', generation: 1, mix: data.mix });
  publish({ type: 'status', info: status(engineInfo) });
  await page.goto(live.url);
  await page.waitForSelector('.strip');
  assert.equal(new URL(page.url()).hash, '');
  assert.equal(await page.locator('.strip img').count(),0);
  assert.equal(await page.locator('input:enabled, .pad:enabled, [data-action="route"]:enabled').count(),0);
  assert.equal(await page.locator('#scene').count(),0);
  assert.match(await page.locator('footer').innerText(),/48 kHz/);
  const mic = strip(page,'in2');
  await mic.locator('.strip-head').click();
  publish({ type: 'meters', levels: meters(data,meterFrame) });
  await page.waitForFunction(() => document.querySelector('[data-peak]')?.textContent === '−5.9 dB');
  update(data, { 'in2.mute': [1,'On'], 'in2.solo': [1,'On'] });
  publish({ type: 'mix', generation: 1, mix: data.mix });
  await page.waitForSelector('.warning');
  assert.ok(await pressed(mic.locator('.mute')));
  [frame.inputs[0].src,frame.inputs[1].src] = [frame.inputs[1].src,frame.inputs[0].src];
  frame.inputs[0].name = 'Moved';
  const moved = snapshot(frame).mix;
  moved.changedFeeds = ['bus.B1'];
  publish({ type: 'snapshot', generation: 1, mix: moved });
  await page.waitForSelector('.strip.selected[data-id="in5"]');
  const review = page.locator('.review-feeds');
  assert.match(await review.innerText(), /V1.*总线输入有变化/);
  await review.locator('[data-action="matrix"]').click();
  assert.equal(await page.locator('dialog td button').count(), 4);
  await page.keyboard.press('Escape');
  await review.locator('[data-action="dismiss-feeds"]').click();
  publish({ type: 'status', info: status(engineInfo) });
  assert.equal(await review.count(), 0);
  await action(page,'matrix').click();
  assert.equal(await page.locator('dialog td button:enabled').count(),0);
  await page.keyboard.press('Escape');
  await page.keyboard.press('2');
  const wireTitle = page.locator('title[data-edge-gain="in5:A1"]');
  for (const [value, expected] of [[-31.9, '−31.9'], [-15, '−15.0']]) {
    moved.edges.find(e => e.id === 'in5:A1').gain = value;
    publish({ type: 'mix', generation: 1, mix: moved });
    await page.waitForFunction(gain => document.querySelector('title[data-edge-gain="in5:A1"]')
      ?.textContent.endsWith(gain + ' dB'), expected);
  }
  const boardWidth = await page.locator('.board').evaluate(el => el.style.width);
  await page.setViewportSize({ width: 1280, height: 800 });
  await page.waitForFunction(previous => document.querySelector('.board').style.width !== previous, boardWidth);
  assert.match(await wireTitle.textContent(), /−15.0 dB$/);
  await page.keyboard.press('1');
  await action(page,'matrix').click();
  publish({ type: 'link', phase: 'retrying', why: 'timeout' });
  await page.waitForSelector('#workspace.empty');
  assert.equal(await page.locator('dialog[open],.strip,.meter').count(),0);
  publish({ type: 'snapshot', generation: 2, mix: snapshot(wire({ full: true })).mix });
  await page.waitForSelector('.strip');
  assert.equal(await page.locator('.strip.selected').count(),0);
  assert.equal(await page.locator('.strip').count(),32);
  await action(page,'graph').click();
  assert.equal(await page.locator('.node').count(),32);
  assert.equal(await page.locator('.wire').count(),256);
  await page.locator('[data-node="in1"]').click();
  assert.equal(await page.locator('.wire').count(),16);
  await action(page,'fit').click();
  await action(page,'matrix').click();
  assert.equal(await page.locator('dialog td button').count(),256);
  await page.keyboard.press('Escape');
  publish({ type: 'status', info: { ...status(engineInfo), audio: false } });
  await page.waitForSelector('.warning');
  assert.match(await page.locator('#alerts').textContent(),/设备未开启/);
  await page.reload();
  await page.waitForSelector('.strip');
  assert.equal(await page.locator('.strip').count(),32);
  await page.close();
  console.log('Observer: inert labels, read-only controls, meters, reordering, disconnect, 256 routes and reload passed');
}

async function previews() {
  const page = await createPage(1440,900);
  await page.goto(offline.url);
  await page.waitForSelector('.strip');
  const target = new URL('../docs/images/',import.meta.url);
  await mkdir(target,{ recursive: true });
  await page.waitForFunction(() => document.querySelector('.chart-line')?.getAttribute('d')?.length > 700, null, { timeout: 7000 });
  for (const view of ['mixer','graph']) {
    if (view === 'graph') {
      await page.locator('#scene').selectOption('share');
      await action(page,view).click();
    }
    for (const locale of ['zh','en']) {
      if (!((await page.locator('html').getAttribute('lang')).startsWith(locale))) await action(page,'lang').click();
      await page.mouse.move(1,1);
      await page.waitForFunction(() => document.querySelector('.meter i').style.getPropertyValue('--extent'));
      await page.screenshot({ path: fileURLToPath(new URL(view + '-' + locale + '.png', target)), animations:'disabled' });
    }
  }
  await page.close();
}

async function standalone() {
  const file = await buildDemo();
  const page = await createPage(1280,800);
  await page.goto(file.href);
  await page.waitForSelector('.strip');
  assert.equal(await page.locator('.strip').count(),6);
  await page.locator('#scene').selectOption('share');
  await action(page,'graph').click();
  assert.equal(await page.locator('.wire').count(),5);
  await action(page,'help').click();
  assert.equal(await page.locator('dialog a[download]').count(),3);
  await page.keyboard.press('Escape');
  await page.locator('#appearance').click();
  await page.locator('[data-palette=daylight]').click();
  assert.equal(await page.locator('html').getAttribute('data-theme'),'daylight');
  await checkCustomTheme(page,true);
  await page.close();
  console.log('Standalone HTML: loads without a server, both views and three license downloads passed');
}

try {
  await desktop();
  await numericEntry();
  await sizes();
  await readOnly();
  await standalone();
  const appearance = await createPage(1280,720);
  await appearance.goto(offline.url);
  await checkThemes(appearance);
  await appearance.close();
  const custom = await createPage(1000,820);
  await custom.goto(offline.url);
  await custom.waitForSelector('.strip');
  await checkCustomTheme(custom);
  await custom.close();
  console.log('Themes: preview, focus, system changes, storage, reset, no network, forced colors and offline switching passed');
  if (process.argv.includes('--previews')) await previews();
  assert.deepEqual(problems, []);
} finally {
  await browser.close();
  await Promise.all([live.close(),offline.close()]);
}
