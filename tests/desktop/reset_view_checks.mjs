// SPDX-License-Identifier: AGPL-3.0-only
import assert from 'node:assert/strict';

// Canvas Reset View (ComfyUI_frontend f139c90 `Comfy.Canvas.ResetView`):
// synthetic page only, no device access. Zooming in with Ctrl+wheel and
// panning must be undone in one step by the visible Reset view control:
// scale exactly 1, scroll origin (0,0), card layout positions unchanged,
// selection and focus preserved. It is view state only — no start/mix/
// record traffic, no mute or route change, and a second click at the
// reset view is a harmless no-op. The control stays in flow and
// uncovered at 360px.
export async function resetViewChecks(page) {
  const get = s => page.locator(s);
  const action = a => get('[data-action="' + a + '"]').first().click();
  const reset = get('[data-reset-view]');
  const view = get('.viewport');
  const scroll = () => view.evaluate(el => [el.scrollLeft, el.scrollTop]);
  const camera = () => page.evaluate(() => {
    const board = document.querySelector('.board');
    return {
      // The browser serializes translate() with a space after the comma.
      transform: board.style.transform.replace(/,\s*/g, ','),
      zoom: document.querySelector('#zoom')?.textContent ?? null,
    };
  });
  const positions = () => page.evaluate(() => [...document.querySelectorAll('.fx-card')]
    .map(el => [el.dataset.fxKey, el.offsetLeft, el.offsetTop]));
  const selected = () => page.evaluate(() =>
    [...document.querySelectorAll('.fx-card.fx-selected')].map(el => el.dataset.fxKey));
  const muted = () => page.evaluate(() =>
    document.querySelectorAll('.fx-card[data-muted="true"]').length);
  const arcs = () => get('.fx-arc').evaluateAll(rows =>
    rows.map(r => [r.dataset.scope, r.dataset.from, r.dataset.to, r.dataset.port]).sort());
  const activeIs = selector => page.evaluate(s =>
    document.querySelector(s) === document.activeElement, selector);

  await action('graph');
  if (await get('#graph-link').getAttribute('aria-pressed') === 'false')
    await get('#graph-link').click();

  // A visible, in-flow control before any zoom or pan.
  await reset.waitFor();
  assert.ok(await reset.isVisible(), 'Reset view control is visible');
  assert.match(await reset.innerText(), /复位视图/);
  assert.equal(await reset.getAttribute('aria-label'), '复位视图');

  // Fixture chain, then Fit so the reset target differs from the start.
  for (const kind of ['gain', 'gain', 'mix']) {
    await get('.graph-route [data-action="workflow"]').click();
    await get('.patch-menu [data-patch="' + kind + '"]').click();
  }
  await action('fit');
  const gainKey = await get('.fx-card[data-kind="gain"]').first().getAttribute('data-fx-key');
  assert.ok(gainKey, 'fixture gain card exists');

  // Select the first card: selection and layout are the reset invariants.
  await get('.fx-card[data-kind="gain"]').first().click();
  assert.deepEqual(await selected(), [gainKey], 'fixture card selected');
  const beforePositions = await positions();
  const beforeArcs = await arcs();
  const beforeMuted = await muted();
  assert.ok(beforePositions.length >= 3, 'fixture has at least three cards');

  // First reset from the fitted view: 100% at the origin.
  await reset.click();
  assert.equal(await activeIs('[data-reset-view]'), true,
    'clicked Reset view keeps its own focus');
  assert.deepEqual(await selected(), [gainKey], 'reset preserves selection');
  assert.deepEqual(await camera(), { transform: 'translate(0px,0px) scale(1)', zoom: '100%' });
  assert.deepEqual(await scroll(), [0, 0]);
  assert.deepEqual(await positions(), beforePositions, 'reset moves no card');

  // Reset at the reset view is a harmless no-op.
  await reset.click();
  assert.deepEqual(await camera(), { transform: 'translate(0px,0px) scale(1)', zoom: '100%' });
  assert.deepEqual(await scroll(), [0, 0]);
  assert.deepEqual(await positions(), beforePositions);
  assert.deepEqual(await selected(), [gainKey]);

  // Zoom in with Ctrl+wheel over the viewport.
  const box = await view.boundingBox();
  assert.ok(box, 'viewport has a bounding box');
  await page.mouse.move(box.x + box.width / 2, box.y + box.height / 2);
  await page.keyboard.down('Control');
  await page.mouse.wheel(0, -120);
  await page.mouse.wheel(0, -120);
  await page.keyboard.up('Control');
  await page.waitForFunction(() => document.querySelector('#zoom')?.textContent !== '100%');
  assert.notEqual((await camera()).zoom, '100%', 'Ctrl+wheel zoomed in');
  assert.notEqual((await camera()).transform, 'translate(0px,0px) scale(1)');

  // Pan by dragging empty viewport space.
  const start = await page.evaluate(() => {
    const v = document.querySelector('.viewport').getBoundingClientRect();
    for (let y = v.top + 24; y < v.bottom - 24; y += 24)
      for (let x = v.left + 24; x < v.right - 24; x += 24) {
        const el = document.elementFromPoint(x, y);
        if (el && !el.closest('.node,.fx-card,.fx-frame,.fx-sum,button,input,textarea,select'))
          return { x, y };
      }
    return null;
  });
  assert.ok(start, 'an empty viewport point exists for panning');
  await page.mouse.move(start.x, start.y);
  await page.mouse.down();
  await page.mouse.move(start.x + 90, start.y + 70, { steps: 6 });
  await page.mouse.up();
  await page.waitForFunction(() =>
    document.querySelector('.viewport').scrollLeft !== 0 ||
    document.querySelector('.viewport').scrollTop !== 0);
  assert.deepEqual(await selected(), [gainKey], 'zoom and pan preserve selection');
  assert.deepEqual(await positions(), beforePositions, 'zoom and pan move no card');

  // One Reset view: back to exactly 100% at (0,0), everything else intact.
  await reset.click();
  assert.equal(await activeIs('[data-reset-view]'), true,
    'reset does not steal focus to the viewport');
  assert.deepEqual(await camera(), { transform: 'translate(0px,0px) scale(1)', zoom: '100%' });
  assert.deepEqual(await scroll(), [0, 0]);
  assert.deepEqual(await positions(), beforePositions, 'reset restores card positions');
  assert.deepEqual(await selected(), [gainKey], 'reset preserves selection after zoom/pan');
  assert.deepEqual(await arcs(), beforeArcs, 'reset changes no wire');
  assert.equal(await muted(), beforeMuted, 'reset changes no mute');

  // Narrow viewport: the control stays in flow and uncovered.
  await page.setViewportSize({ width: 360, height: 640 });
  await reset.waitFor();
  assert.ok(await reset.isVisible(), 'Reset view stays visible at 360px');
  const box360 = await reset.boundingBox();
  assert.ok(box360 && box360.x >= -1 && box360.x + box360.width <= 361,
    'Reset view stays inside the window at 360px');
  const hit = await page.evaluate(() => {
    const b = document.querySelector('[data-reset-view]');
    const r = b.getBoundingClientRect();
    const el = document.elementFromPoint(r.left + r.width / 2, r.top + r.height / 2);
    return el === b || b.contains(el);
  });
  assert.equal(hit, true, 'nothing covers Reset view at 360px');
  await page.setViewportSize({ width: 1440, height: 900 });

  assert.equal(await page.evaluate(() =>
    window.traffic.filter(x => ['start', 'mix', 'record'].includes(x.action)).length), 0,
    'no audio traffic from Reset view');
  await page.close();
}
