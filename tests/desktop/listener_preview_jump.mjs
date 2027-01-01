// SPDX-License-Identifier: AGPL-3.0-only
import assert from 'node:assert/strict';

// By-listener jump to the send preview: keeps the stable input, clears the
// previous preview draft, focuses A3 gain, explains self-return and matrix
// impact, and emits no host traffic. The preview page stays open.
export async function listenerPreviewJump(page) {
  const get = selector => page.locator(selector).first();
  const sent = () => page.evaluate(() => window.traffic.length);
  const before = await sent();
  const single = id => page.locator('[data-listener-input="' + id + '"] th button[data-listener-preview]').first();
  const pair = id => page.locator('[data-listener-pair="' + id + '"] th button[data-listener-preview]').first();
  const input = () => get('[data-preview-input]');
  const gain = () => get('[data-preview-gain="bus.A3"]');
  const flip = () => get('[data-preview-flip="bus.A3"]');
  const proposed = () => get('[data-preview-output="bus.A3"]').locator('td').nth(2);
  const enter = async button => {
    await button.focus();
    await page.keyboard.press('Enter');
    await input().waitFor({state: 'visible'});
  };
  // Single A3 view: every input row exposes the preview jump in its th.
  assert.equal(await get('[data-listener-bus]').inputValue(), 'bus.A3');
  assert.equal(await page.locator('[data-listener-input] th button[data-listener-preview]').count(), 5);
  await enter(single('in2'));
  assert.equal(await input().inputValue(), 'in2');
  assert.ok(await gain().evaluate(el => el === document.activeElement));
  await flip().check();
  assert.match(await proposed().innerText(), /Possible self-return/);
  const impact = get('[data-preview-impact="bus.A3"]');
  await impact.waitFor({state: 'visible'});
  assert.match(await impact.innerText(), /Matrix opens/);
  // Back on byListener A3, dual comparison rows expose the same button.
  await page.locator('[data-action="signal-tab"][data-id="byListener"]').click();
  assert.equal(await get('[data-listener-bus]').inputValue(), 'bus.A3');
  assert.equal(await page.locator('[data-listener-input] th button[data-listener-preview]').count(), 5);
  await get('[data-listener-compare]').selectOption('bus.A4');
  assert.equal(await page.locator('[data-listener-pair] th button[data-listener-preview]').count(), 5);
  await get('[data-listener-diff]').check();
  assert.equal(await page.locator('[data-listener-pair] th button[data-listener-preview]').count(), 2);
  await enter(pair('in3'));
  // The in3 jump selects in3 and clears the reused preview draft.
  assert.equal(await input().inputValue(), 'in3');
  assert.ok(await gain().evaluate(el => el === document.activeElement));
  assert.equal(await flip().isChecked(), false);
  assert.equal(await gain().inputValue(), '');
  await gain().fill('-6');
  assert.match(await proposed().innerText(), /−18\.0 \/ −18\.0 dB/);
  assert.match(await impact.innerText(), /−6\.0 \/ −6\.0 dB/);
  assert.equal(await page.locator('[data-action="signal-tab"][data-id="sendPreview"]').getAttribute('aria-pressed'), 'true');
  await gain().fill('13');
  assert.equal(await impact.textContent(),'');
  assert.equal(await proposed().textContent(),'—');
  await gain().fill('-60');
  assert.match(await impact.innerText(),/Matrix closes/);
  assert.equal(await sent(), before);
}
