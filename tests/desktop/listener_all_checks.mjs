// SPDX-License-Identifier: AGPL-3.0-only
import assert from 'node:assert/strict';

// Real Chromium proof for the read-only "All listeners" diff view
// (data-listener-all): the all-outputs table, picker preservation, the
// differences-and-warnings filter, non-Interview honesty, keyboard access,
// a 360px viewport, and no side effects. Synthetic pages only: the trial
// page comes from `rehearse` (in-memory probe, no devices) and the honesty
// page is a fresh stopped draft. The only `start` on the trial page is the
// rehearsal itself, captured before any panel interaction; every assertion
// about side effects is relative to that baseline.
export async function listenerAllChecks(create) {
  const click = (page, key) => page.locator('[data-action="' + key + '"]').first().click();
  const openByListener = async page => {
    await click(page, 'signals');
    await page.locator('[data-action="signal-tab"][data-id="byListener"]').click();
    await page.locator('[data-listener-bus]').waitFor({ state: 'visible' });
  };
  const allBox = page => page.locator('input[data-listener-all]').first();
  const allRows = page => page.locator('tr[data-listener-all]');
  const allPairs = page => page.locator('[data-listener-all-pair]');
  const diffBox = page => page.locator('input[data-listener-diff]').first();
  const rowIds = async page => allRows(page).evaluateAll(rows => rows.map(row => row.dataset.listenerAll));
  const reportText = async page => page.locator('[data-listener-report]').innerText();
  const trafficCounts = async page => page.evaluate(() => ({
    total: window.traffic.length,
    start: window.traffic.filter(item => item.action === 'start').length,
    mix: window.traffic.filter(item => item.action === 'mix').length,
    record: window.traffic.filter(item => item.action === 'record').length
  }));
  // Existing state accessors used by other desktop checks: strip mutes and
  // solos, send pads, graph wires, and the last posted start plan.
  const snapshot = async page => page.evaluate(() => ({
    strips: [...document.querySelectorAll('.strip')].map(el => [
      el.dataset.id,
      el.querySelector('.mute')?.getAttribute('aria-pressed') ?? null,
      el.querySelector('.solo')?.getAttribute('aria-pressed') ?? null,
      el.querySelector('input[type="range"]')?.value ?? null
    ]),
    sends: [...document.querySelectorAll('.send-pad')].map(el => [el.dataset.id, el.getAttribute('aria-pressed')]),
    wires: [...document.querySelectorAll('.wire')].map(el => [el.dataset.path, [...el.classList].sort().join(' ')]),
    startPlan: JSON.stringify(window.traffic.findLast(item => item.action === 'start')?.plan ?? null),
    actions: window.traffic.map(item => item.action).join(',')
  }));
  const isActive = async (page, selector) => page.locator(selector).first()
    .evaluate(el => el === document.activeElement);

  // --- Trial page: Interview rehearsal, English. ---
  const page = await create();
  await click(page, 'lang'); // zh-CN default -> English
  await click(page, 'rehearse');
  await page.waitForFunction(() => window.traffic.some(item =>
    item.action === 'start' && item.probe && item.rehearsal));
  await openByListener(page);
  const before = await snapshot(page);
  const baseline = await trafficCounts(page);
  assert.equal(baseline.start, 1, 'rehearsal is the only start before panel work');
  assert.equal(baseline.mix, 0);
  assert.equal(baseline.record, 0);

  // 1. All listeners renders every output, exclusions and pair differences;
  //    unchecking returns to the single-output view.
  await page.locator('[data-listener-bus]').selectOption('bus.A3');
  await page.locator('[data-listener-compare]').selectOption('');
  await allBox(page).setChecked(true);
  assert.deepEqual(await rowIds(page), ['in1', 'in2', 'in3', 'in4', 'in5']);
  assert.equal(await page.locator('.listener-all thead th').count(), 5);
  assert.equal(await allPairs(page).count(), 6);
  assert.match(await page.locator('[data-listener-summary]').innerText(),
    /Differing across listeners 3 \/ 5 · With warnings 1/);
  // The rehearsal topology disables excluded sends, so A3 vs A4 differs in
  // sends as well as isolation: a real difference, not "Exclusion only".
  // (Isolation-only pairs need every send enabled; see the Node tests.)
  assert.equal(await page.locator('[data-listener-all-pair="bus.A3:bus.A4"]').innerText(),
    'A3 vs A4 · 2 Routing differences');
  assert.doesNotMatch(await reportText(page), /Exclusion only/);
  assert.match(await page.locator('tr[data-listener-all="in2"]').innerText(), /Exclude self/);
  assert.match(await page.locator('tr[data-listener-all="in4"]').innerText(), /Return not isolated/);
  assert.match(await page.locator('tr[data-listener-all="in4"]').innerText(), /Exclude entire OBS return/);
  assert.match(await reportText(page), /Sound at the receiver is unverified/);
  assert.match(await reportText(page), /Guest previews exclude self/);
  await allBox(page).setChecked(false);
  assert.equal(await allRows(page).count(), 0);
  assert.equal(await page.locator('[data-listener-input]').count(), 5);
  assert.match(await page.locator('[data-listener-input="in2"]').innerText(), /Exclude self/);

  // 2. Picker preservation: main and compare survive All listeners on/off.
  await page.locator('[data-listener-bus]').selectOption('bus.A2');
  await page.locator('[data-listener-compare]').selectOption('bus.A4');
  await allBox(page).setChecked(true);
  assert.equal(await page.locator('[data-listener-bus]').inputValue(), 'bus.A2');
  assert.equal(await page.locator('[data-listener-compare]').inputValue(), 'bus.A4');
  assert.deepEqual(await rowIds(page), ['in1', 'in2', 'in3', 'in4', 'in5']);
  await allBox(page).setChecked(false);
  assert.equal(await page.locator('[data-listener-bus]').inputValue(), 'bus.A2');
  assert.equal(await page.locator('[data-listener-compare]').inputValue(), 'bus.A4');
  assert.equal(await page.locator('[data-listener-pair]').count(), 5,
    'the preserved compare selection restores the pairwise view');

  // 3. Differences-and-warnings filter in the all-listeners view hides
  //    matching pairs and keeps differing ones.
  await allBox(page).setChecked(true);
  await diffBox(page).setChecked(false);
  assert.deepEqual(await rowIds(page), ['in1', 'in2', 'in3', 'in4', 'in5']);
  await diffBox(page).setChecked(true);
  assert.deepEqual(await rowIds(page), ['in2', 'in3', 'in4']);
  assert.equal(await allPairs(page).count(), 6, 'pair summary is not filtered away');
  assert.match(await page.locator('[data-listener-summary]').innerText(),
    /Differing across listeners 3 \/ 5 · With warnings 1/);
  await diffBox(page).setChecked(false);
  assert.deepEqual(await rowIds(page), ['in1', 'in2', 'in3', 'in4', 'in5']);

  // 5. Keyboard: Tab reaches both pickers and the All listeners checkbox;
  //    Space toggles it.
  await allBox(page).setChecked(false);
  await page.locator('[data-listener-bus]').focus();
  assert.ok(await isActive(page, '[data-listener-bus]'));
  await page.keyboard.press('Tab');
  assert.ok(await isActive(page, '[data-listener-compare]'), 'Tab reaches the compare picker');
  await page.keyboard.press('Tab');
  assert.ok(await isActive(page, 'input[data-listener-diff]'), 'Tab reaches the diff filter');
  await page.keyboard.press('Tab');
  assert.ok(await isActive(page, 'input[data-listener-all]'), 'Tab reaches All listeners');
  await page.keyboard.press('Space');
  assert.ok(await allBox(page).isChecked(), 'Space turns All listeners on');
  assert.deepEqual(await rowIds(page), ['in1', 'in2', 'in3', 'in4', 'in5']);
  await page.keyboard.press('Space');
  assert.ok(!(await allBox(page).isChecked()), 'Space turns All listeners off');
  assert.equal(await allRows(page).count(), 0);

  // 6. Narrow viewport: the all-listener table stays inside the window and
  //    does not cover the panel controls.
  await allBox(page).setChecked(true);
  await page.setViewportSize({ width: 360, height: 720 });
  await page.waitForTimeout(80);
  const narrow = await page.evaluate(() => {
    const panel = document.querySelector('#studio-panel');
    const table = document.querySelector('.listener-all');
    const close = document.querySelector('#studio-panel [data-action="cancel-panel"]');
    const rect = el => { const r = el.getBoundingClientRect(); return { left: r.left, right: r.right, top: r.top, bottom: r.bottom }; };
    return {
      docWidth: document.documentElement.scrollWidth,
      panelWidth: panel.scrollWidth, panelClient: panel.clientWidth,
      panelRect: rect(panel), tableRect: rect(table), closeRect: rect(close),
      innerWidth: innerWidth, innerHeight: innerHeight
    };
  });
  // The graph canvas behind the modal is pannable and wider than 360px on
  // its own (document scrollWidth ~593 with or without the all view, see
  // below). What must not overflow is the panel, its table, and its controls.
  assert.ok(narrow.panelWidth <= narrow.panelClient + 1, 'panel does not overflow itself');
  assert.ok(narrow.tableRect.left >= 0 && narrow.tableRect.right <= narrow.innerWidth + 1,
    'all-listener table stays inside the window');
  assert.ok(narrow.panelRect.right <= narrow.innerWidth + 1, 'panel stays inside the window');
  assert.ok(narrow.closeRect.right <= narrow.innerWidth + 1 && narrow.closeRect.bottom <= narrow.innerHeight + 1,
    'panel close control stays visible inside the window');
  // Same document width with the all view off: the overflow belongs to the
  // background canvas, not to the listener table.
  await allBox(page).setChecked(false);
  const narrowSingle = await page.evaluate(() => document.documentElement.scrollWidth);
  assert.equal(narrowSingle, narrow.docWidth, 'document width is unchanged by the all-listeners view');
  await allBox(page).setChecked(true);
  await page.setViewportSize({ width: 1440, height: 900 });

  // 7. No side effects on the trial page: no new start/mix/record, and
  //    mutes, sends, wires and the start plan are byte-identical.
  assert.deepEqual(await trafficCounts(page), baseline);
  assert.deepEqual(await snapshot(page), before);
  await page.keyboard.press('Escape');
  await click(page, 'stop-engine');
  await page.waitForSelector('[data-action="probe"]');
  await page.close();

  // 4 + 7. Fresh stopped draft (no probe, no Interview): unverified/unknown
  //    wording only, never guest exclusions as fact, and zero host traffic.
  const plain = await create();
  const plainBefore = await snapshot(plain);
  assert.deepEqual(await trafficCounts(plain), { total: 0, start: 0, mix: 0, record: 0 });
  await openByListener(plain);
  assert.equal(await plain.locator('[data-listener-input]').count(), 4);
  await allBox(plain).setChecked(true);
  assert.equal(await allRows(plain).count(), 4);
  assert.equal(await allPairs(plain).count(), 1, 'two outputs make one pair');
  assert.match(await reportText(plain), /输出不能证明听众身份/);
  assert.match(await reportText(plain), /不可判|混合来源不可拆分/);
  assert.doesNotMatch(await reportText(plain), /排除本人|整路排除 OBS 回传|回传未隔离/);
  assert.doesNotMatch(await reportText(plain), /Exclude self|Exclude entire OBS return|Return not isolated|Guest previews/);
  await allBox(plain).setChecked(false);
  assert.equal(await plain.locator('[data-listener-input]').count(), 4);
  assert.match(await reportText(plain), /输出不能证明听众身份/);
  assert.doesNotMatch(await reportText(plain), /排除本人|整路排除 OBS 回传|回传未隔离/);
  // Same honesty in English, reopened after the language switch.
  await click(plain, 'cancel-panel');
  await click(plain, 'lang');
  await openByListener(plain);
  await allBox(plain).setChecked(true);
  assert.match(await reportText(plain), /An output does not identify a listener\. Self-return is unknown\./);
  assert.match(await reportText(plain), /Unknown|Mixed source · cannot split/);
  assert.doesNotMatch(await reportText(plain), /Exclude self|Exclude entire OBS return|Return not isolated|Guest previews/);
  await allBox(plain).setChecked(false);
  assert.match(await reportText(plain), /An output does not identify a listener/);
  assert.deepEqual(await trafficCounts(plain), { total: 0, start: 0, mix: 0, record: 0 });
  assert.deepEqual(await snapshot(plain), plainBefore);
  await plain.close();
}
