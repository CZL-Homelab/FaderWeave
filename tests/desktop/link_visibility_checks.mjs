// SPDX-License-Identifier: AGPL-3.0-only
// Global link-visibility cycle: synthetic stopped Studio only, no device
// access and no audio traffic. The toolbar button cycles
// hideHidden -> showAll -> hideAll -> hideHidden, repainting wire
// visibility only: a hidden card's wires hide in hideHidden and
// reappear in showAll, hideAll hides every wire, a per-scope `lines`
// hide still wins in showAll, and selection, focus, card positions and
// the route snapshot stay put across cycles.
import assert from 'node:assert/strict';

export async function linkVisibilityChecks(page) {
  const get = s => page.locator(s);
  const action = a => get('[data-action="' + a + '"]').first().click();
  const button = get('.fx-link-visibility-button');
  const card = n => get('.fx-card[data-fx-key$="/n' + n + '"]');
  const title = n => card(n).locator('.fx-title strong');
  const visibleCount = () => page.evaluate(() => [...document.querySelectorAll('.fx-arc')]
    .filter(el => !el.classList.contains('fx-lines-hidden') && el.style.display !== 'none' &&
      getComputedStyle(el).display !== 'none').length);
  const arcHidden = (from, to) => page.evaluate(([f, t]) => {
    const el = document.querySelector('.fx-arc[data-from="' + f + '"][data-to="' + t + '"]');
    return !!el && el.classList.contains('fx-lines-hidden');
  }, [from, to]);
  const selectedCount = () => get('.fx-card.fx-selected').count();
  const focusedIsViewport = () => page.evaluate(() =>
    document.activeElement?.classList.contains('viewport') === true);
  const positions = () => Promise.all([1, 2, 3].map(n =>
    card(n).evaluate(e => [e.offsetLeft, e.offsetTop])));
  const snapshot = () => page.evaluate(() => ({
    arcs: [...document.querySelectorAll('.fx-arc')]
      .map(el => [el.dataset.scope, el.dataset.from, el.dataset.to, el.dataset.port]).sort(),
    cards: [...document.querySelectorAll('.fx-card')]
      .map(el => [el.dataset.fxKey, el.dataset.muted, el.dataset.bypass, el.dataset.chainBypass]).sort(),
    positions: [...document.querySelectorAll('.fx-card')]
      .map(el => [el.dataset.fxKey, el.offsetLeft, el.offsetTop]).sort(),
  }));
  const mode = () => button.getAttribute('data-link-visibility');
  const cycleTo = async target => {
    for (let i = 0; i < 4 && await mode() !== target; i++) await button.click();
    assert.equal(await mode(), target, 'button cycles to ' + target);
  };
  const noAudioTraffic = async () => assert.equal(await page.evaluate(() =>
    window.traffic.filter(e => ['start', 'mix', 'record'].includes(e.action)).length), 0);

  await action('graph');
  if (await get('#graph-link').getAttribute('aria-pressed') === 'false') await get('#graph-link').click();
  await button.waitFor();
  assert.ok(await button.isVisible());
  assert.match(await button.innerText(), /隐藏隐藏节点连线/);
  await cycleTo('showAll');
  assert.equal(await page.evaluate(() => JSON.parse(localStorage.getItem('fw.studio.link-visibility.v1')).mode), 'showAll');
  await cycleTo('hideHidden');

  // Fixture: the workflow chain src>n1>n2>n3>out (four wires).
  for (let i = 0; i < 3; i++) {
    await get('.graph-route [data-action=workflow]').click();
    await get('.patch-menu [data-patch=gain]').click();
  }
  await action('fit');
  assert.equal(await get('.fx-card').count(), 3);
  assert.equal(await get('.fx-arc').count(), 4);
  assert.equal(await visibleCount(), 4);

  // A full cycle with all cards normal: 4 -> 4 -> 0 -> 4, with
  // selection, viewport focus and card positions unchanged.
  await title(1).click();
  assert.equal(await selectedCount(), 1);
  await get('.viewport').focus();
  assert.equal(await focusedIsViewport(), true);
  const before = { snapshot: await snapshot(), positions: await positions() };
  await button.click();
  assert.equal(await mode(), 'showAll');
  assert.equal(await visibleCount(), 4);
  assert.equal(await selectedCount(), 1);
  assert.equal(await focusedIsViewport(), true);
  await button.click();
  assert.equal(await mode(), 'hideAll');
  assert.equal(await visibleCount(), 0);
  assert.equal(await selectedCount(), 1);
  assert.equal(await focusedIsViewport(), true);
  assert.deepEqual(await positions(), before.positions);
  await button.click();
  assert.equal(await mode(), 'hideHidden');
  assert.equal(await visibleCount(), 4);
  assert.deepEqual(await snapshot(), before.snapshot);
  await noAudioTraffic();

  // Hide n2 via the board's hidden flag: its two wires hide in
  // hideHidden and return in showAll. (Bypassed/muted cards keep their
  // wires visible: their signal still flows.) Cycle twice to force a
  // redraw that re-reads the flag.
  await page.evaluate(() => {
    document.querySelector('.fx-card[data-fx-key$="/n2"]').hidden = true;
  });
  await cycleTo('showAll');
  await cycleTo('hideHidden');
  assert.equal(await visibleCount(), 2);
  assert.equal(await arcHidden('n1', 'n2'), true);
  assert.equal(await arcHidden('n2', 'n3'), true);
  assert.equal(await arcHidden('src', 'n1'), false);
  assert.equal(await arcHidden('n3', 'out'), false);
  const hiddenCard = await snapshot();
  await button.click();
  assert.equal(await mode(), 'showAll');
  assert.equal(await visibleCount(), 4);
  assert.equal(await arcHidden('n1', 'n2'), false);
  assert.equal(await arcHidden('n2', 'n3'), false);
  await button.click();
  assert.equal(await mode(), 'hideAll');
  assert.equal(await visibleCount(), 0);
  await button.click();
  assert.equal(await mode(), 'hideHidden');
  assert.equal(await visibleCount(), 2);
  assert.deepEqual(await snapshot(), hiddenCard);
  await noAudioTraffic();

  await page.evaluate(() => {
    document.querySelector('.fx-card[data-fx-key$="/n2"]').hidden = false;
  });
  // The mode is already hideHidden, so cycle away and back to force the
  // redraw that re-reads the cleared hidden flag.
  await cycleTo('showAll');
  await cycleTo('hideHidden');
  assert.equal(await visibleCount(), 4);
  // Per-scope `lines` on n1 (L) hides src>n1 and n1>n2 in every mode,
  // including showAll, where the hidden n2 wires reappear.
  await title(1).click();
  assert.equal(await selectedCount(), 1);
  await get('.viewport').focus();
  await page.keyboard.press('l');
  assert.equal(await mode(), 'hideHidden');
  assert.equal(await visibleCount(), 1, 'only n3>out remains in hideHidden');
  await button.click();
  assert.equal(await mode(), 'showAll');
  assert.equal(await visibleCount(), 2, 'per-scope hide still wins in showAll');
  assert.equal(await arcHidden('src', 'n1'), true);
  assert.equal(await arcHidden('n1', 'n2'), true);
  assert.equal(await arcHidden('n2', 'n3'), false);
  await cycleTo('hideAll');
  assert.equal(await visibleCount(), 0);
  await cycleTo('hideHidden');
  assert.equal(await visibleCount(), 2, 'n2>n3 and n3>out remain');
  // Clearing the per-scope hide restores hideHidden behaviour.
  await title(1).click();
  await get('.viewport').focus();
  await page.keyboard.press('l');
  assert.equal(await visibleCount(), 4);
  await noAudioTraffic();

  // Narrow viewport: the control stays in flow, inside the window and
  // uncovered, and cycling still works.
  await page.setViewportSize({ width: 360, height: 640 });
  await button.waitFor();
  assert.ok(await button.isVisible());
  const box = await button.boundingBox();
  assert.ok(box && box.x >= -1 && box.x + box.width <= 361, 'button inside 360px window');
  assert.equal(await page.evaluate(() => {
    const b = document.querySelector('.fx-link-visibility-button');
    const r = b.getBoundingClientRect();
    const el = document.elementFromPoint(r.left + r.width / 2, r.top + r.height / 2);
    return el === b || b.contains(el);
  }), true, 'nothing covers the link-visibility button');
  await cycleTo('showAll');
  assert.equal(await visibleCount(), 4);
  await cycleTo('hideHidden');
  assert.equal(await visibleCount(), 4);
  await page.setViewportSize({ width: 1440, height: 900 });

  // The choice is a local view preference: it survives a reload.
  await cycleTo('showAll');
  assert.equal(await page.evaluate(() => JSON.parse(localStorage.getItem('fw.studio.link-visibility.v1')).mode), 'showAll');
  await page.reload();
  await page.waitForSelector('[data-action="probe"]');
  await action('graph');
  if (await get('#graph-link').getAttribute('aria-pressed') === 'false') await get('#graph-link').click();
  await button.waitFor();
  assert.equal(await mode(), 'showAll', 'persisted mode restored after reload');
  await noAudioTraffic();
  await page.close();
}
