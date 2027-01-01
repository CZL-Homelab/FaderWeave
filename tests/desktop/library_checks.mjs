// SPDX-License-Identifier: AGPL-3.0-only
import assert from 'node:assert/strict';

// Persistent Studio node library: synthetic data only, no device access.
// Every add goes through the existing draft command, so a detached card
// must leave the cable count alone and one undo step must revert it.
export async function libraryChecks(page) {
  const get = s => page.locator(s);
  const key = k => page.keyboard.press(k);
  const action = a => get('[data-action="' + a + '"]').first().click();
  const view = get('.viewport');
  const panel = get('.fx-library');
  const toggle = get('.fx-library-toggle');
  const search = get('.fx-library-search');
  const entry = kind => get('.fx-library-entry[data-kind="' + kind + '"]');
  const visibleEntries = () => panel.locator('.fx-library-entry:not([hidden])');
  const camera = () => view.evaluate(el => [el.scrollLeft, el.scrollTop, document.querySelector('#zoom')?.textContent]);
  // A draft creates the rack (and its src→out arc) but must never cable
  // the new node itself.
  const arcsFor = id => get('.fx-arc[data-from="' + id + '"], .fx-arc[data-to="' + id + '"]').count();
  const selected = () => page.evaluate(() =>
    document.querySelector('.fx-card.fx-selected')?.dataset.fxKey ?? null);

  await action('graph');
  if (await get('#graph-link').getAttribute('aria-pressed') === 'false') await get('#graph-link').click();
  await panel.waitFor();
  // True dock: the panel is a flex sibling of the canvas host in a row
  // wrapper, never positioned over the viewport, so it cannot intercept
  // host controls at any width.
  const docked = await page.evaluate(() => {
    const panel = document.querySelector('.fx-library');
    const host = document.querySelector('.viewport').parentElement;
    const dock = panel.parentElement;
    return dock?.classList.contains('fx-library-dock') === true &&
      host.parentElement === dock && dock.children[0] === panel &&
      dock.children[1] === host && getComputedStyle(panel).position !== 'absolute';
  });
  assert.equal(docked, true, 'library is a flex dock sibling of the host');
  assert.equal(await get('.fx-card').count(), 0);
  // Collapsed by default so the list never covers canvas controls on load.
  assert.equal(await toggle.getAttribute('aria-expanded'), 'false');
  assert.ok(await panel.locator('.fx-library-body').isHidden());
  await toggle.click();
  assert.equal(await toggle.getAttribute('aria-expanded'), 'true');
  assert.ok(await panel.locator('.fx-library-body').isVisible());
  assert.equal(await visibleEntries().count(), 28);

  // Collapse hides only the panel body; the board and its state stay put.
  await toggle.click();
  assert.equal(await toggle.getAttribute('aria-expanded'), 'false');
  assert.ok(await panel.locator('.fx-library-body').isHidden());
  assert.equal(await get('.fx-card').count(), 0);
  await toggle.click();
  assert.equal(await toggle.getAttribute('aria-expanded'), 'true');
  assert.ok(await panel.locator('.fx-library-body').isVisible());

  // Search filters by alias, not just kind name or label.
  await search.fill('齿音');
  assert.equal(await visibleEntries().count(), 1);
  assert.equal(await visibleEntries().first().getAttribute('data-kind'), 'deesser');
  assert.equal(await panel.locator('.fx-library-group:not([hidden])').count(), 1);
  await search.fill('trim');
  assert.equal(await visibleEntries().count(), 1);
  assert.equal(await visibleEntries().first().getAttribute('data-kind'), 'gain');
  await search.fill('no-such-kind');
  assert.equal(await visibleEntries().count(), 0);
  assert.ok(await panel.locator('.fx-library-empty').isVisible());
  await search.fill('');

  // Click adds exactly one detached node: one card, no new cables, camera
  // unchanged, and the new card takes the selection (existing draft flow).
  const cameraBefore = await camera();
  await entry('gain').click();
  assert.equal(await get('.fx-card[data-kind="gain"]').count(), 1);
  assert.equal(await get('.fx-card').count(), 1);
  assert.equal(await arcsFor('n1'), 0, 'detached: no cable touches the new node');
  assert.deepEqual(await camera(), cameraBefore);
  assert.match(await selected(), /^[^/]+\/n1$/);
  const firstCard = await selected();

  // One undo step reverts the add completely.
  await view.focus();
  await key('Control+z');
  assert.equal(await get('.fx-card').count(), 0);
  await key('Control+y');
  assert.equal(await get('.fx-card').count(), 1);

  // Arrow keys move the active entry; Escape clears the query, then
  // returns focus, without adding anything.
  await view.focus();
  await key('Control+z');
  assert.equal(await get('.fx-card').count(), 0);
  await search.focus();
  await search.pressSequentially('gain');
  await key('ArrowDown');
  assert.equal(await search.getAttribute('aria-activedescendant'),
    await entry('gain').evaluate(el => el.id));
  await key('Escape');
  assert.equal(await search.inputValue(), '');
  assert.equal(await get('.fx-card').count(), 0);
  await key('Escape');
  assert.ok(await view.evaluate(el => el === document.activeElement));
  assert.equal(await get('.fx-card').count(), 0);

  // Drag-drop onto the board places a detached card at the drop point.
  const dropped = await page.evaluate(() => {
    const board = document.querySelector('.board');
    const entryEl = document.querySelector('.fx-library-entry[data-kind="gain"]');
    const viewport = document.querySelector('.viewport');
    const r = board.getBoundingClientRect();
    const clientX = r.left + 300, clientY = r.top + 200;
    const data = new DataTransfer();
    entryEl.dispatchEvent(new DragEvent('dragstart', { bubbles: true, dataTransfer: data }));
    viewport.dispatchEvent(new DragEvent('dragover', { bubbles: true, cancelable: true, dataTransfer: data, clientX, clientY }));
    const expected = {
      x: Math.round((clientX - r.left) * board.offsetWidth / r.width),
      y: Math.round((clientY - r.top) * board.offsetHeight / r.height)
    };
    viewport.dispatchEvent(new DragEvent('drop', { bubbles: true, cancelable: true, dataTransfer: data, clientX, clientY }));
    return { expected, found: data.getData('application/x-faderweave-node') };
  });
  assert.equal(dropped.found, 'gain', 'drag payload carries only the kind');
  const placed = get('.fx-card[data-kind="gain"]').last();
  await placed.waitFor();
  const pos = await placed.evaluate(el => [el.offsetLeft, el.offsetTop]);
  assert.ok(Math.abs(pos[0] - dropped.expected.x) <= 2 && Math.abs(pos[1] - dropped.expected.y) <= 2,
    'drop point ' + JSON.stringify(dropped.expected) + ' vs card ' + JSON.stringify(pos));
  assert.equal(await arcsFor('n1'), 0, 'dropped node stays detached');
  assert.equal(await get('.fx-card').count(), 1);

  // Hand mode locks editing: clicking the library adds nothing and the
  // existing selection is untouched.
  const beforeLock = await selected();
  await view.focus();
  await key('h');
  assert.equal(await view.getAttribute('data-tool'), 'hand');
  await entry('gain').click();
  assert.equal(await get('.fx-card').count(), 1);
  assert.equal(await selected(), beforeLock);
  await view.focus(); // The entry click leaves focus on the button.
  await key('v');
  assert.equal(await view.getAttribute('data-tool'), 'select');

  // The background search menu still works unchanged.
  await view.focus();
  await key('Tab');
  await get('.patch-menu input[type=search]').waitFor();
  await key('Escape');
  assert.equal(await get('.patch-menu').count(), 0);
  assert.equal(await get('.fx-card').count(), 1);
  assert.ok(await page.evaluate(() => window.traffic.filter(x => ['start', 'mix', 'record'].includes(x.action)).length === 0),
    'no audio traffic from library interactions');
  await page.close();
}
