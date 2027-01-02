// SPDX-License-Identifier: AGPL-3.0-only
// Hidden-wires indicator for the global link-visibility mode: synthetic
// stopped Studio only, no device access and no audio traffic. Hiding
// a card hides its wires in hideHidden and the in-flow chip reports the
// exact number hidden by view; showAll hides the chip and restores the
// wires, hideAll reports the total. Cycling (from either control) and
// the chip's appearance never change selection, focus, positions or
// the route snapshot.
import assert from 'node:assert/strict';
import { hiddenCardFixture } from './canvas_hidden_fixture.mjs';

export async function linkVisibilityCountChecks(page) {
  const get = s => page.locator(s);
  const action = a => get('[data-action="' + a + '"]').first().click();
  const button = get('.fx-link-visibility-button');
  const chip = get('.fx-link-visibility-count');
  const card = n => get('.fx-card[data-fx-key$="/n' + n + '"]');
  const title = n => card(n).locator('.fx-title strong');
  const hideN2 = hidden => page.evaluate(hiddenCardFixture, {selector: '.fx-card[data-fx-key$="/n2"]', hidden});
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
  const chipState = async () => {
    const count = await chip.count();
    if (!count) return { count: 0, text: null, hidden: null, linkVisibility: null };
    return {
      count,
      text: await chip.innerText(),
      hidden: await chip.getAttribute('data-hidden-count'),
      linkVisibility: await chip.getAttribute('data-link-visibility'),
    };
  };

  await action('graph');
  if (await get('#graph-link').getAttribute('aria-pressed') === 'false') await get('#graph-link').click();
  await button.waitFor();
  assert.ok(await button.isVisible());
  assert.equal(await chip.count(), 0, 'no wires yet: chip absent');
  await cycleTo('showAll');
  assert.equal(await chip.count(), 0, 'chip absent in showAll');
  await cycleTo('hideHidden');
  assert.equal(await chip.count(), 0, 'chip absent when nothing is hidden');

  // Fixture: the workflow chain src>n1>n2>n3>out (four wires).
  for (let i = 0; i < 3; i++) {
    await get('.graph-route [data-action=workflow]').click();
    await get('.patch-menu [data-patch=gain]').click();
  }
  await action('fit');
  assert.equal(await get('.fx-card').count(), 3);
  assert.equal(await get('.fx-arc').count(), 4);
  assert.equal(await visibleCount(), 4);
  assert.equal(await chip.count(), 0, 'all cards normal in hideHidden: chip absent');

  // Stable synthetic hidden state at the board boundary: n2's two
  // wires hide in hideHidden and the chip reports 2 even across a
  // toolbar reflow that calls place() again.
  await hideN2(true);
  await page.waitForFunction(() => document.querySelectorAll('.fx-arc').length === 4);
  await cycleTo('showAll');
  await cycleTo('hideHidden');
  assert.equal(await visibleCount(), 2);
  assert.equal(await arcHidden('n1', 'n2'), true);
  assert.equal(await arcHidden('n2', 'n3'), true);
  assert.equal(await arcHidden('src', 'n1'), false);
  assert.equal(await arcHidden('n3', 'out'), false);
  await chip.waitFor();
  assert.ok(await chip.isVisible());
  assert.deepEqual(await chipState(), {
    count: 1, text: '2 条连线因视图隐藏', hidden: '2', linkVisibility: 'hideHidden',
  });
  assert.match(await chip.getAttribute('aria-label'), /因视图隐藏/);

  // Selection and focus survive the chip appearing and every cycle below.
  await title(1).click();
  assert.equal(await selectedCount(), 1);
  await get('.viewport').focus();
  assert.equal(await focusedIsViewport(), true);
  const hiddenSnapshot = JSON.stringify(await snapshot());

  // showAll: chip disappears, wires return, snapshot byte-identical.
  await button.click();
  assert.equal(await mode(), 'showAll');
  assert.equal(await chip.count(), 0, 'chip absent in showAll');
  assert.equal(await visibleCount(), 4);
  assert.equal(await selectedCount(), 1);
  assert.equal(await focusedIsViewport(), true);
  assert.equal(JSON.stringify(await snapshot()), hiddenSnapshot, 'route snapshot byte-identical in showAll');

  // hideAll: chip shows the total wire count, snapshot byte-identical.
  await button.click();
  assert.equal(await mode(), 'hideAll');
  await chip.waitFor();
  assert.deepEqual(await chipState(), {
    count: 1, text: '4 条连线因视图隐藏', hidden: '4', linkVisibility: 'hideAll',
  });
  assert.equal(await visibleCount(), 0);
  assert.equal(await selectedCount(), 1);
  assert.equal(await focusedIsViewport(), true);
  assert.equal(JSON.stringify(await snapshot()), hiddenSnapshot, 'route snapshot byte-identical in hideAll');

  // Back to hideHidden: chip reports the two hidden-card wires again.
  await button.click();
  assert.equal(await mode(), 'hideHidden');
  assert.deepEqual(await chipState(), {
    count: 1, text: '2 条连线因视图隐藏', hidden: '2', linkVisibility: 'hideHidden',
  });
  assert.equal(await visibleCount(), 2);
  assert.equal(await selectedCount(), 1);
  assert.equal(await focusedIsViewport(), true);
  assert.equal(JSON.stringify(await snapshot()), hiddenSnapshot);

  // Clicking the chip cycles exactly like the button, focus preserved.
  await chip.click();
  assert.equal(await mode(), 'showAll', 'chip click cycles hideHidden -> showAll');
  assert.equal(await chip.count(), 0);
  assert.equal(await visibleCount(), 4);
  assert.equal(await selectedCount(), 1);
  assert.equal(await focusedIsViewport(), true);
  assert.equal(JSON.stringify(await snapshot()), hiddenSnapshot);
  await button.click();
  assert.equal(await mode(), 'hideAll');
  assert.deepEqual(await chipState(), {
    count: 1, text: '4 条连线因视图隐藏', hidden: '4', linkVisibility: 'hideAll',
  });
  await chip.click();
  assert.equal(await mode(), 'hideHidden', 'chip click cycles hideAll -> hideHidden');
  assert.deepEqual(await chipState(), {
    count: 1, text: '2 条连线因视图隐藏', hidden: '2', linkVisibility: 'hideHidden',
  });
  assert.equal(await visibleCount(), 2);
  assert.equal(await selectedCount(), 1);
  assert.equal(await focusedIsViewport(), true);
  await noAudioTraffic();

  // Narrow viewport: chip stays in flow, inside the window, uncovered,
  // and does not push the board off-screen.
  await page.setViewportSize({ width: 360, height: 640 });
  await chip.waitFor();
  assert.ok(await chip.isVisible());
  const box = await chip.boundingBox();
  assert.ok(box && box.x >= -1 && box.x + box.width <= 361, 'chip inside 360px window');
  // In flow, like the visibility button: a plain child of .graph-tools,
  // not an overlay, and inside the toolbar's own box.
  assert.deepEqual(await page.evaluate(() => {
    const el = document.querySelector('.fx-link-visibility-count');
    const tools = document.querySelector('.graph-tools');
    const r = el.getBoundingClientRect(), t = tools.getBoundingClientRect();
    return { parent: el.parentElement?.className, position: getComputedStyle(el).position,
      insideTools: r.right <= t.right + 1 && r.left >= t.left - 1 };
  }), { parent: 'graph-tools', position: 'static', insideTools: true });
  assert.equal(await page.evaluate(() => {
    const el = document.querySelector('.fx-link-visibility-count');
    const r = el.getBoundingClientRect();
    const hit = document.elementFromPoint(r.left + r.width / 2, r.top + r.height / 2);
    return hit === el || el.contains(hit);
  }), true, 'nothing covers the hidden-count chip');
  // The chip appearing/disappearing must not change the page width:
  // the board layout at 360px is the same with and without it.
  const withChip = await page.evaluate(() => document.documentElement.scrollWidth);
  await cycleTo('showAll');
  assert.equal(await chip.count(), 0);
  assert.equal(await visibleCount(), 4);
  assert.equal(await page.evaluate(() => document.documentElement.scrollWidth), withChip,
    'chip does not push the board off-screen');
  await cycleTo('hideHidden');
  assert.equal(await visibleCount(), 2);
  assert.equal(await page.evaluate(() => document.documentElement.scrollWidth), withChip);
  await page.setViewportSize({ width: 1440, height: 900 });

  // English wording uses the same view-hidden phrasing. The fixture
  // also applies to the fresh n2 after language remount; cycle the
  // *real* controls to repaint the wires and chip.
  await action('lang');
  await button.waitFor();
  assert.equal(await card(2).evaluate(el => el.hidden), true);
  await cycleTo('showAll');
  await cycleTo('hideHidden');
  await chip.waitFor();
  assert.ok(await chip.isVisible());
  assert.equal(await chip.innerText(), '2 wires hidden by view');
  assert.equal(await chip.getAttribute('data-hidden-count'), '2');
  assert.equal(await visibleCount(), 2);
  await noAudioTraffic();
  await hideN2(false);
  await cycleTo('showAll');
  await cycleTo('hideHidden');
  assert.equal(await visibleCount(), 4);
  assert.equal(await chip.count(), 0);
  await noAudioTraffic();
  await page.close();
}
