// SPDX-License-Identifier: AGPL-3.0-only
import assert from 'node:assert/strict';

// Find existing canvas nodes: synthetic page only, no device access.
// Fixture cards are added once through the node library (its own draft
// path); the find dialog itself must never add, edit or record anything,
// so the card count and audio traffic must stay put throughout. Hidden
// is exercised by setting the board's own `hidden` flag on a card —
// canvasBoard.place() is what sets it for a hidden send — and the
// snapshot must then stop offering that card. No locked-node fixture
// exists in the real graph model (nodes carry no lock), so the locked
// flag is covered by the pure core tests only.
export async function findChecks(page) {
  const get = s => page.locator(s);
  const key = k => page.keyboard.press(k);
  const action = a => get('[data-action="' + a + '"]').first().click();
  const findButton = get('.fx-find-button');
  const panel = get('.fx-find-dialog');
  const input = get('.fx-find-input');
  const options = () => panel.locator('.fx-find-option');
  const selected = () => page.evaluate(() =>
    document.querySelector('.fx-card.fx-selected')?.dataset.fxKey ?? null);
  const focusedIs = selector => page.evaluate(s =>
    document.querySelector(s) === document.activeElement, selector);
  const scroll = () => get('.viewport').evaluate(el => [el.scrollLeft, el.scrollTop]);

  await action('graph');
  if (await get('#graph-link').getAttribute('aria-pressed') === 'false') await get('#graph-link').click();

  // A visible Find control, in the toolbar flow, before any dialog.
  await findButton.waitFor();
  assert.ok(await findButton.isVisible());
  assert.match(await findButton.innerText(), /查找节点/);
  assert.ok(await panel.isHidden());

  // Fixture: three detached cards through the library, never via find.
  const toggle = get('.fx-library-toggle');
  if (await toggle.getAttribute('aria-expanded') === 'false') await toggle.click();
  for (const kind of ['gain', 'reverb', 'compressor']) {
    await get('.fx-library-entry[data-kind="' + kind + '"]').click();
  }
  assert.equal(await get('.fx-card').count(), 3);
  const gainKey = await get('.fx-card[data-kind="gain"]').getAttribute('data-fx-key');
  const reverbKey = await get('.fx-card[data-kind="reverb"]').getAttribute('data-fx-key');
  const compressorKey = await get('.fx-card[data-kind="compressor"]').getAttribute('data-fx-key');
  assert.ok(gainKey && reverbKey && compressorKey);
  const before = await selected();

  // Open via the Find control: the panel sits in flow above the
  // viewport (never over it) and the input takes focus.
  await findButton.click();
  await panel.waitFor();
  assert.ok(await panel.isVisible());
  assert.ok(await focusedIs('.fx-find-input'));
  const inFlow = await page.evaluate(() => {
    const panel = document.querySelector('.fx-find-dialog');
    const viewport = document.querySelector('.viewport');
    const p = panel.getBoundingClientRect(), v = viewport.getBoundingClientRect();
    return getComputedStyle(panel).position !== 'absolute' &&
      p.bottom <= v.top + 1 && p.right <= innerWidth + 1 && p.left >= -1;
  });
  assert.equal(inFlow, true, 'find panel is in flow above the viewport, within the window');

  // By title (the displayed Chinese catalog label).
  await input.fill('增益');
  await options().first().waitFor();
  assert.equal(await options().count(), 1);
  assert.equal(await options().first().getAttribute('data-id'), gainKey);
  // By alias only: `trim` is a gain alias, not its title or kind.
  await input.fill('trim');
  assert.equal(await options().count(), 1);
  assert.equal(await options().first().getAttribute('data-id'), gainKey);
  // By kind.
  await input.fill('reverb');
  assert.equal(await options().count(), 1);
  assert.equal(await options().first().getAttribute('data-id'), reverbKey);

  // ArrowDown cycles with wrap-around over every result.
  await input.fill('o'); // hits all three via kind or alias (volume / room / ratio)
  assert.equal(await options().count(), 3);
  const cycle = [];
  for (let i = 0; i < 4; i++) {
    await key('ArrowDown');
    cycle.push(await options().nth(i % 3).getAttribute('aria-selected'));
    const active = await page.evaluate(() => document.querySelector('.fx-find-input')
      ?.getAttribute('aria-activedescendant'));
    assert.equal(active, await options().nth(i % 3).evaluate(el => el.id),
      'aria-activedescendant tracks the active option');
  }
  assert.deepEqual(cycle, ['true', 'true', 'true', 'true']);
  await key('ArrowUp'); // wraps from the first result back to the last
  assert.equal(await options().nth(2).getAttribute('aria-selected'), 'true');
  await key('ArrowDown'); // and back to the first result
  assert.equal(await options().nth(0).getAttribute('aria-selected'), 'true');

  // Enter locates the active result: selection and focus land on it,
  // the dialog closes, and nothing was added or edited.
  assert.equal(await selected(), before);
  await key('Enter');
  assert.ok(await panel.isHidden());
  assert.equal(await selected(), gainKey);
  assert.ok(await focusedIs('.fx-card[data-fx-key="' + gainKey + '"]'),
    'reveal focuses the found card');
  assert.equal(await get('.fx-card').count(), 3);

  // Escape preserves the prior selection and camera, and returns
  // focus to the invoking Find control. Let reveal's fit settle first:
  // scrollTop can transiently overshoot the clamp while it applies.
  await page.waitForTimeout(100);
  const scrollBefore = await scroll();
  const selectionBefore = await selected();
  await findButton.click();
  await input.fill('混响');
  assert.equal(await options().count(), 1);
  await key('Escape');
  assert.ok(await panel.isHidden());
  assert.ok(await focusedIs('.fx-find-button'));
  assert.equal(await selected(), selectionBefore);
  await page.waitForTimeout(100);
  assert.deepEqual(await scroll(), scrollBefore);

  // No match shows the empty state, and Escape still restores focus.
  await findButton.click();
  await panel.waitFor();
  await input.waitFor({ state: 'visible' });
  await input.fill('no-such-node-xyz');
  assert.equal(await options().count(), 0);
  assert.ok(await get('.fx-find-empty').isVisible());
  await key('Escape');
  assert.ok(await panel.isHidden());
  assert.ok(await focusedIs('.fx-find-button'));

  // A hidden card (the board's hidden flag) is never offered.
  await page.evaluate(() => {
    document.querySelector('.fx-card[data-kind="reverb"]').hidden = true;
  });
  await findButton.click();
  await panel.waitFor();
  await input.waitFor({ state: 'visible' });
  // Opening the panel is in-flow and can remount cards, dropping the
  // manual flag set above. Re-arm it after opening, immediately
  // before filling: the snapshot rebuilds on the input event, so
  // this is the state the search must honour. A remount can still
  // land between the flag and the input event, so re-arm and refill
  // up to three times; the final assertion below is unchanged.
  for (let attempt = 0; attempt < 3; attempt++) {
    await page.evaluate(() => {
      document.querySelector('.fx-card[data-kind="reverb"]').hidden = true;
    });
    await input.fill('reverb');
    if ((await options().count()) === 0) break;
  }
  assert.equal(await options().count(), 0);
  assert.ok(await get('.fx-find-empty').isVisible());
  await input.fill('compressor');
  assert.equal(await options().count(), 1);
  assert.equal(await options().first().getAttribute('data-id'), compressorKey);
  await key('Escape');
  await page.evaluate(() => {
    document.querySelector('.fx-card[data-kind="reverb"]').hidden = false;
  });

  assert.equal(await get('.fx-card').count(), 3);
  assert.ok(await page.evaluate(() =>
    window.traffic.filter(x => ['start', 'mix', 'record'].includes(x.action)).length === 0),
    'no audio traffic from find interactions');
  await page.close();
}
