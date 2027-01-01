// SPDX-License-Identifier: AGPL-3.0-only
// Anchored reroute draft: synthetic page only, no device access. The
// draft is session-only visual state — arming, anchoring on an existing
// output port, dragging a free end and cancelling with Escape must leave
// the card count, every existing wire and the traffic (mute/record)
// state exactly as they were. The toolbar entry must stay visible and
// uncovered at a narrow viewport.
import assert from 'node:assert/strict';

export async function anchoredDraftChecks(page) {
  const get = s => page.locator(s);
  const action = a => get('[data-action="' + a + '"]').first().click();
  const button = get('.fx-anchored-draft-button');

  await action('graph');
  if (await get('#graph-link').getAttribute('aria-pressed') === 'false') await get('#graph-link').click();

  // Visible toolbar entry, before any draft exists.
  await button.waitFor();
  assert.ok(await button.isVisible());
  assert.match(await button.innerText(), /锚定草稿/);
  assert.equal(await button.getAttribute('aria-pressed'), 'false');
  assert.equal(await get('.fw-anchored-draft-layer').count(), 1);

  // Fixture: detached cards through the node library (its own draft
  // path), so output ports exist without touching any live wire.
  const toggle = get('.fx-library-toggle');
  if (await toggle.getAttribute('aria-expanded') === 'false') await toggle.click();
  for (const kind of ['gain', 'reverb']) {
    await get('.fx-library-entry[data-kind="' + kind + '"]').click();
  }
  assert.equal(await get('.fx-card').count(), 2);

  const state = () => page.evaluate(() => ({
    cards: document.querySelectorAll('.fx-card').length,
    arcs: document.querySelectorAll('.fx-arc').length,
    ports: document.querySelectorAll('.fx-port').length,
    muted: document.querySelectorAll('.fx-card[data-muted="true"]').length,
    taps: document.querySelectorAll('.fx-tap').length,
  }));
  const before = await state();
  assert.ok(before.ports > 0, 'fixture cards render output ports');

  // Arm from the toolbar, anchor on an existing output port, drag free.
  await button.click();
  assert.equal(await button.getAttribute('aria-pressed'), 'true');
  const port = get('.fx-card .fx-port[data-port="out"]').first();
  await port.waitFor();
  const box = await port.boundingBox();
  assert.ok(box, 'output port has a bounding box');
  const start = { x: box.x + box.width / 2, y: box.y + box.height / 2 };
  await page.mouse.move(start.x, start.y);
  await page.mouse.down();
  await page.mouse.move(start.x + 140, start.y + 90, { steps: 4 });
  // Stroke-only SVG paths report as hidden to Playwright's visibility
  // check even when painted, so assert attachment plus path geometry.
  await get('.fw-anchored-draft-preview').waitFor({ state: 'attached' });
  assert.match(await get('.fw-anchored-draft-preview').getAttribute('d'), /^M\d/, 'preview uses wirePath geometry');
  assert.match(await get('.fw-anchored-draft-status').first().innerText(), /已锚定，未连接/);
  await page.mouse.up();
  // Released: the draft dangles, still anchored, still not connected.
  assert.ok(await get('.fw-anchored-draft-handle').isVisible());
  assert.equal(await get('.fw-anchored-draft-handle').getAttribute('data-dangling'), 'true');

  // Escape cancels and disarms; the original state is byte-identical.
  await page.keyboard.press('Escape');
  await page.waitForFunction(() => !document.querySelector('.fw-anchored-draft-handle'));
  assert.equal(await button.getAttribute('aria-pressed'), 'false');
  assert.deepEqual(await state(), before);

  // Narrow viewport: the control stays in flow and uncovered.
  await page.setViewportSize({ width: 360, height: 640 });
  await button.waitFor();
  assert.ok(await button.isVisible());
  const box360 = await button.boundingBox();
  assert.ok(box360 && box360.x + box360.width <= 361 && box360.x >= -1, 'button stays inside the window');
  const hit = await page.evaluate(() => {
    const b = document.querySelector('.fx-anchored-draft-button');
    const r = b.getBoundingClientRect();
    const el = document.elementFromPoint(r.left + r.width / 2, r.top + r.height / 2);
    return el === b || b.contains(el);
  });
  assert.equal(hit, true, 'nothing covers the anchored-draft button');
  await page.setViewportSize({ width: 1440, height: 900 });
}
