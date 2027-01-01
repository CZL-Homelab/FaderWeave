// SPDX-License-Identifier: AGPL-3.0-only
import assert from 'node:assert/strict';
import { listenerPreviewJump } from './listener_preview_jump.mjs';

// English running Interview, by-listener page: compare bus.A4 against bus.A3
// read-only (exclusions and send differences), filter to differing rows,
// keep focus and host traffic, then clear back to one output; panel stays open.
export async function listenerCompareChecks(page) {
  const get = selector => page.locator(selector).first();
  const sent = () => page.evaluate(() => window.traffic.length);
  const pairs = page.locator('[data-listener-pair]');
  const cells = id => page.locator('[data-listener-pair="' + id + '"] td')
    .evaluateAll(tds => tds.map(td => td.innerText));
  const before = await sent();
  const bus = get('[data-listener-bus]'), compare = get('[data-listener-compare]');
  const diff = get('[data-listener-diff]');
  assert.equal(await bus.inputValue(), 'bus.A4');
  assert.equal(await compare.inputValue(), '');
  assert.equal(await pairs.count(), 0);
  assert.equal(await page.locator('[data-listener-input]').count(), 5);
  await compare.focus();
  await compare.selectOption('bus.A3');
  assert.ok(await compare.evaluate(el => el === document.activeElement));
  assert.equal(await pairs.count(), 5);
  assert.equal(await page.locator('[data-listener-pair="in2"] th').count(), 1);
  const in2 = await cells('in2'), in3 = await cells('in3');
  assert.equal(in2.length, 2);
  assert.match(in2[0], /Original routing/); assert.match(in2[0], /dB/);
  assert.match(in2[1], /Exclude self/); assert.match(in2[1], /Off/);
  assert.match(in3[0], /Exclude self/); assert.match(in3[1], /Original routing/);
  await get('[data-listener-summary]').waitFor({state: 'visible'});
  await diff.focus();
  await page.keyboard.press('Space');
  assert.ok(await diff.evaluate(el => el === document.activeElement));
  assert.ok(await diff.isChecked());
  assert.deepEqual(await pairs.evaluateAll(rows => rows.map(row => row.dataset.listenerPair)), ['in2', 'in3']);
  assert.ok(await page.locator('#studio-panel').evaluate(el => el.scrollWidth <= el.clientWidth + 1));
  await compare.focus();
  await compare.selectOption('');
  assert.ok(await compare.evaluate(el => el === document.activeElement));
  assert.equal(await pairs.count(), 0);
  assert.equal(await page.locator('[data-listener-input]').count(), 5);
  assert.match(await page.locator('[data-listener-input="in2"]').innerText(), /Original routing/);
  assert.ok(await diff.isDisabled());
  assert.ok(!(await diff.isChecked()));
  await compare.selectOption('bus.A3');
  await bus.selectOption('bus.A3');
  assert.equal(await compare.inputValue(), '');
  assert.equal(await pairs.count(), 0);
  await listenerPreviewJump(page);
  assert.equal(await sent(), before);
}
