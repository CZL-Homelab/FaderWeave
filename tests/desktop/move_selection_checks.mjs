// SPDX-License-Identifier: AGPL-3.0-only
import assert from 'node:assert/strict';

// Shift+Arrow selection move: synthetic stopped Studio only, no devices
// and no audio traffic. Cards are added through the workflow route, as in
// frame_members_checks. The move is position-only layout history: each
// press is one Ctrl+Z entry, selection and viewport focus survive, pinned
// cards stay put, and a 360px window still moves by one 16px snap step.
export async function moveSelectionChecks(page) {
  const get = selector => page.locator(selector);
  const action = name => get('[data-action="' + name + '"]').first().click();
  const press = key => page.keyboard.press(key);
  const card = n => get('.fx-card[data-fx-key$="/n' + n + '"]');
  const title = n => card(n).locator('.fx-title strong');
  const positions = () => Promise.all([card(1), card(2)].map(el =>
    el.evaluate(e => [e.offsetLeft, e.offsetTop])));
  const selectedCount = () => get('.fx-card.fx-selected').count();
  const focusedIsViewport = () => page.evaluate(() =>
    document.activeElement?.classList.contains('viewport') === true);
  const selectTwo = async () => {
    await title(1).click();
    await title(2).click({ modifiers: ['Control'] });
    assert.equal(await selectedCount(), 2);
    await get('.viewport').focus();
    assert.equal(await focusedIsViewport(), true);
  };

  await action('graph');
  if (await get('#graph-link').getAttribute('aria-pressed') === 'false') await get('#graph-link').click();
  for (let i = 0; i < 2; i++) {
    await get('.graph-route [data-action=workflow]').click();
    await get('.patch-menu [data-patch=gain]').click();
  }
  assert.equal(await get('.fx-card').count(), 2);
  await action('fit');
  const initial = await positions();
  assert.ok(initial[0][1] >= 16 && initial[1][1] >= 16, 'fit leaves a snap step above both cards');

  // Shift+ArrowRight moves both cards by exactly one snap step, preserving
  // selection and viewport focus.
  await selectTwo();
  await press('Shift+ArrowRight');
  assert.deepEqual(await positions(), [[initial[0][0] + 16, initial[0][1]], [initial[1][0] + 16, initial[1][1]]]);
  assert.equal(await selectedCount(), 2);
  assert.equal(await focusedIsViewport(), true);

  // Shift+ArrowUp moves both up by one step.
  await press('Shift+ArrowUp');
  assert.deepEqual(await positions(), [[initial[0][0] + 16, initial[0][1] - 16], [initial[1][0] + 16, initial[1][1] - 16]]);

  // Undo is the reversal path: one Ctrl+Z reverses only the last move,
  // the next restores the original positions exactly, Ctrl+Y reapplies.
  await press('Control+z');
  assert.deepEqual(await positions(), [[initial[0][0] + 16, initial[0][1]], [initial[1][0] + 16, initial[1][1]]]);
  await press('Control+z');
  assert.deepEqual(await positions(), initial);
  await press('Control+y');
  assert.deepEqual(await positions(), [[initial[0][0] + 16, initial[0][1]], [initial[1][0] + 16, initial[1][1]]]);
  await press('Control+z');
  assert.deepEqual(await positions(), initial);

  // Pinned card 1 does not move while its unpinned selection-mate does.
  await title(1).click();
  await press('p');
  assert.equal(await card(1).getAttribute('data-pinned'), 'true');
  assert.equal(await card(2).getAttribute('data-pinned'), 'false');
  await selectTwo();
  await press('Shift+ArrowRight');
  assert.deepEqual(await positions(), [initial[0], [initial[1][0] + 16, initial[1][1]]]);
  assert.equal(await selectedCount(), 2);
  await press('Control+z');
  assert.deepEqual(await positions(), initial);

  // No selection is a no-op, and no audio traffic is produced anywhere.
  await press('Escape');
  assert.equal(await selectedCount(), 0);
  await press('Shift+ArrowRight');
  assert.deepEqual(await positions(), initial);
  assert.equal(await page.evaluate(() =>
    window.traffic.filter(e => ['start', 'mix', 'record'].includes(e.action)).length), 0);

  // Narrow viewport: the keyboard move still works by one snap step.
  // Card 1 is still pinned from above; unpin it first.
  await title(1).click();
  await press('p');
  assert.equal(await card(1).getAttribute('data-pinned'), 'false');
  await page.setViewportSize({ width: 360, height: 640 });
  const narrow = await positions();
  await selectTwo();
  await press('Shift+ArrowRight');
  assert.deepEqual(await positions(), [[narrow[0][0] + 16, narrow[0][1]], [narrow[1][0] + 16, narrow[1][1]]]);
  assert.equal(await selectedCount(), 2);
  await press('Control+z');
  assert.deepEqual(await positions(), narrow);
  await page.setViewportSize({ width: 1440, height: 900 });
  assert.equal(await page.evaluate(() =>
    window.traffic.filter(e => ['start', 'mix', 'record'].includes(e.action)).length), 0);
  await page.close();
}
