// SPDX-License-Identifier: AGPL-3.0-only
// FaderWeave I · ComfyUI parity browser acceptance gates for the single canvas.
//
// Test-only module. Gates run against the synthetic host tests/desktop/browser.mjs
// builds (stopped engine, synthetic devices, every non-origin request aborted)
// and assert live DOM geometry, selection, focus and layout history. There are
// no screenshot-only gates and no hardware or real-device claims. Gesture
// provenance: the pinned ComfyUI frontend f139c90 plus the Studio behaviour
// integrated at b0079e1 (selection toolbox, equal-gap guides, Shift grid and
// no-op layout history). The reroute branch and reroute edge-pan sub-checks
// additionally require the immutable reroute commits 65363ab/1595f2e; on an
// E-only base they fail loudly at the first C-specific assertion instead of
// skipping, so a missing integration can never pass as coverage.
//
// Runner integration hook (added by the integrator; see
// docs/comfy-next-browser-acceptance.md):
//   import { comfyNextChecks } from './comfy_next_checks.mjs';
//   if (process.argv.includes('--comfy-next-only')) return comfyNextChecks(create);
//
// Every gate is exported separately so staged runs can drive it directly.
// Manual card positions stay local and survive scene recalls, so one page can
// only serve gates that leave no position edits; staged runs and
// comfyNextChecks give every gate its own fresh page. Gates never close a page
// they did not create.
import assert from 'node:assert/strict';

const cardSel = id => '.fx-card[data-fx-key$="/' + id + '"]';

// Shared baseline. Each gate re-establishes the fixture and finishes with
// Escape. Manual card positions stay local (fw.canvas.v1.*,
// docs/node-studio.md) and a recall keeps them as edited, so gates that edit
// positions cannot share one page; comfyNextChecks gives every gate its own
// fresh page.
// The synthetic host boots without a rack, and canvas keyboard travel
// intentionally never undoes unrelated mixer entries: an empty or exhausted
// canvas history cannot undo a microphone mute or the graph-link patch. The
// fixture therefore establishes the chain explicitly and pins it through the
// scene UI. Recall is the only sanctioned reset - changeContext empties both
// stacks and remounts the canvas, while loadScene restores the exact racks
// and routes but not the local positions. The board centers its content on
// the live viewport width (place(): left=(w-minWidth)/2+370+...) and the
// remount recomputes that width, so a recall can translate every card by the
// same amount; card sizes and offsets between cards are the geometry
// invariants, not the absolute origin. The baseline therefore pins the
// inserted fixture geometry and chain at save time, recalls before any
// inspection and compares them relatively.
// Scenes stay inside localStorage, so no baseline action reaches the host
// channel.
const SCENE_TITLE = 'Comfy acceptance';
// page -> { geometry, chain } captured when the fixture scene is pinned.
const savedPages = new WeakMap();

// Normalize every card against the first: exact relative x/y and sizes.
// Equal normalized geometry is one common translation shared by all cards;
// any individual drift fails the comparison.
const relative = geometry =>
  geometry.map(r => ({ dx: r.x - geometry[0].x, dy: r.y - geometry[0].y, w: r.w, h: r.h }));

const FIXTURE_CHAIN = ['n1>n2:0', 'n2>n3:0', 'n3>out:0', 'src>n1:0'];

// Recall the pinned fixture scene: the only sanctioned history reset. A dirty
// mix warns before the second click; scenes live in localStorage only.
async function recallScene(page) {
  const get = s => page.locator(s);
  await get('[data-action="scenes"]').first().click();
  await get('[data-action="load-scene"]').first().click();
  if (await get('#studio-panel[open]').count()) await get('[data-action="load-scene"]').first().click();
  await page.waitForSelector('#studio-panel:not([open])', { state: 'attached', timeout: 5000 });
}

async function baseline(page) {
  const get = s => page.locator(s), key = k => page.keyboard.press(k);
  await get('[data-action="graph"]').first().click();
  if (await get('#graph-link').getAttribute('aria-pressed') === 'false') await get('#graph-link').click();
  await key('Escape');
  await get('.viewport').focus();
  const geometry = async () => Promise.all(['n1', 'n2', 'n3'].map(id => cardRect(page, cardSel(id))));
  const chain = async () => (await edges(page)).map(e => e[1] + '>' + e[2] + ':' + e[3]).sort();
  const expected = FIXTURE_CHAIN;
  let saved = savedPages.get(page);
  if (!saved) {
    // First gate on this page: build the chain exactly as the workflow menu
    // inserts it, pin it as the scene and remember its geometry and chain.
    if (!await get(cardSel('n1')).count()) {
      for (const kind of ['gain', 'gain', 'mix']) {
        await get('.graph-route [data-action=workflow]').click();
        await get('.patch-menu [data-patch="' + kind + '"]').click();
      }
    }
    await get('[data-action="fit"]').first().click();
    // Diagnostic baseline: the chain the gates gesture on exists exactly once,
    // wired as the workflow menu inserted it. The mix card keeps its B input
    // free for the reroute branch target.
    for (const id of ['n1', 'n2', 'n3']) assert.equal(await get(cardSel(id)).count(), 1);
    assert.equal(await get(cardSel('n3')).getAttribute('data-kind'), 'mix');
    assert.equal(await get('#graph-link').getAttribute('aria-pressed'), 'true');
    assert.deepEqual(await chain(), expected, 'the fixture chain is wired as inserted');
    saved = { geometry: await geometry(), chain: await chain() };
    await get('[data-action="save"]').first().click();
    await page.locator('#scene-title').fill(SCENE_TITLE);
    await get('[data-action="save-scene"]').click();
    if (await get('#studio-panel[open]').count()) await get('[data-action="save-scene"]').click();
    await page.waitForSelector('#studio-panel:not([open])', { state: 'attached', timeout: 5000 });
    savedPages.set(page, saved);
  }
  // Recall the pinned scene before any inspection: clean histories, preserved
  // routes and the fixture geometry under one common translation. Inspections
  // run only after the recall, never on state an earlier gesture may have
  // modified.
  await recallScene(page);
  assert.ok(await get('[data-action="undo"]').isDisabled(), 'recall must leave the undo stack empty');
  assert.ok(await get('[data-action="redo"]').isDisabled(), 'recall must leave the redo stack empty');
  assert.equal(await get('#graph-link').getAttribute('aria-pressed'), 'true',
    'recall preserves the configured route');
  assert.equal(await get(cardSel('n3')).getAttribute('data-kind'), 'mix',
    'recall preserves the fixture chain kinds');
  assert.deepEqual(await chain(), saved.chain, 'recall preserves the fixture chain');
  assert.deepEqual(relative(await geometry()), relative(saved.geometry),
    'recall preserves the exact relative card geometry under one common translation');
  await get('.viewport').focus();
  return { get, key, saved };
}

const cardRect = (page, sel) => page.locator(sel).evaluate(el =>
  ({ x: el.offsetLeft, y: el.offsetTop, w: el.offsetWidth, h: el.offsetHeight }));

const boardBox = page => page.locator('.board').evaluate(el => {
  const r = el.getBoundingClientRect();
  return { left: r.left, top: r.top, scale: r.width / el.offsetWidth, width: el.offsetWidth, height: el.offsetHeight };
});

const clientOf = async (page, x, y) => {
  const b = await boardBox(page);
  return { x: b.left + x * b.scale, y: b.top + y * b.scale };
};

const worldAt = (page, x, y) => page.locator('.board').evaluate((el, [x, y]) => {
  const r = el.getBoundingClientRect();
  return [(x - r.left) * el.offsetWidth / r.width, (y - r.top) * el.offsetHeight / r.height];
}, [x, y]);

const center = async el => {
  const r = await el.boundingBox();
  assert.ok(r, 'element has no box');
  return { x: r.x + r.width / 2, y: r.y + r.height / 2 };
};

// A visible point on a wire segment, exactly as the gesture suite hits wires.
const point = async line => line.evaluate(el => {
  for (const t of [.5, .7, .3, .85, .15]) {
    const p = el.getPointAtLength(el.getTotalLength() * t).matrixTransform(el.getScreenCTM());
    if (document.elementFromPoint(p.x, p.y) === el) return { x: p.x, y: p.y };
  }
  throw new Error('No visible wire segment');
});

const edges = page => page.locator('.fx-arc').evaluateAll(rows =>
  rows.map(r => [r.dataset.scope, r.dataset.from, r.dataset.to, r.dataset.port]).sort());

// Keep keyboard undo scoped to the canvas even when a toolbar button has focus.
const travel = async (page, get, k) => {
  await get('.viewport').focus();
  await page.keyboard.press(k);
};

// The first board lane no card, channel, wire or control occupies.
async function emptyPoint(page) {
  const v = await page.locator('.viewport').boundingBox();
  const b = await boardBox(page);
  for (const [fx, fy] of [[.38, .69], [.5, .85], [.24, .5], [.72, .32], [.5, .16]]) {
    const x = Math.min(v.x + v.width * fx, b.left + b.width * b.scale - 10);
    const y = Math.min(v.y + v.height * fy, b.top + b.height * b.scale - 10);
    const clear = await page.evaluate(([x, y]) => {
      const el = document.elementFromPoint(x, y);
      return !!el && !el.closest('.fx-card,.node,.fx-frame,.fx-arc,.fx-knot,input,button,select,textarea');
    }, [x, y]);
    if (clear) return { x, y };
  }
  throw new Error('No empty board lane for the branch drop');
}

// Gate 1 · Mixed selection, toolbar visibility and keyboard focus across a drag.
// The toolbox is context aware: it follows the live selection, retires during a
// running drag, keeps focus on the canvas for Alt+F10 and roving arrows, and
// hides the delete button for an ambiguous mixed cards+wire set.
export async function mixedSelectionChecks(page) {
  const { get, key } = await baseline(page);
  const toolbox = get('.fx-toolbox'), row = get('.fx-toolbox-row'), count = get('.fx-toolbox-count');
  const panel = get('.fx-toolbox-panel');
  const tool = k => row.locator('[data-selection-action="' + k + '"]');
  const n1sel = cardSel('n1'), n2sel = cardSel('n2');
  const title = sel => page.locator(sel + ' .fx-title strong').first();
  const active = () => page.evaluate(() => {
    const el = document.activeElement;
    return el ? {
      action: el.dataset?.selectionAction ?? null,
      arrange: el.dataset?.arrange ?? null,
      viewport: !!el.matches?.('.graph-workspace .viewport')
    } : null;
  });
  // Visibility follows the selection and the keyboard hint is exposed.
  assert.ok(await toolbox.isHidden());
  assert.match(await get('.viewport').getAttribute('aria-description'), /Alt\+F10/);
  await title(n1sel).click();
  assert.ok(await toolbox.isVisible());
  assert.equal(await count.textContent(), '1');
  assert.equal(await row.getAttribute('role'), 'toolbar');
  assert.equal(await row.getAttribute('aria-keyshortcuts'), 'Alt+F10');
  await title(n2sel).click({ modifiers: ['Control'] });
  assert.equal(await count.textContent(), '2');
  // A wire joins the cards as a mixed selection. The delete button cannot name
  // a safe target for an ambiguous set, so it stays hidden; Ctrl+click toggles
  // the wire back out and only then does the card-only delete show.
  const p = await point(get('.fx-arc[data-from=n1][data-to=n2] .hit').first());
  await page.keyboard.down('Control');
  await page.mouse.click(p.x, p.y);
  await page.keyboard.up('Control');
  assert.equal(await get('.fx-arc.canvas-selected').count(), 1);
  assert.equal(await count.textContent(), '3');
  assert.ok(await tool('delete').isHidden(), 'the mixed selection hides the ambiguous delete');
  await page.keyboard.down('Control');
  await page.mouse.click(p.x, p.y);
  await page.keyboard.up('Control');
  assert.equal(await get('.fx-arc.canvas-selected').count(), 0);
  assert.equal(await count.textContent(), '2');
  assert.ok(await tool('delete').isVisible(), 'the card-only selection shows the delete');
  assert.match(await tool('delete').getAttribute('title'), /效果|effects/i);
  // Wire-only through the same real toggle: Escape clears the cards, the
  // Ctrl+click adds the link, and only the wire-only delete names the links.
  await key('Escape');
  await page.keyboard.down('Control');
  await page.mouse.click(p.x, p.y);
  await page.keyboard.up('Control');
  assert.equal(await count.textContent(), '1');
  assert.equal(await get('.fx-arc.canvas-selected').count(), 1);
  assert.ok(await tool('delete').isVisible(), 'the wire-only selection shows the delete');
  assert.match(await tool('delete').getAttribute('title'), /连线|links/i);
  // Restore the two-card selection with real clicks for the remaining gestures.
  await title(n1sel).click();
  assert.equal(await count.textContent(), '1');
  await title(n2sel).click({ modifiers: ['Control'] });
  assert.equal(await count.textContent(), '2');
  assert.equal(await get('.fx-arc.canvas-selected').count(), 0);
  // A running drag retires the toolbar and keeps focus on the canvas.
  const before = [await cardRect(page, n1sel), await cardRect(page, n2sel)];
  const start = await center(title(n1sel));
  await page.mouse.move(start.x, start.y);
  await page.mouse.down();
  await page.mouse.move(start.x + 12, start.y + 8, { steps: 3 });
  assert.ok(await toolbox.isHidden(), 'the running drag retires the toolbar');
  assert.ok((await active()).viewport, 'the drag keeps focus on the canvas');
  await page.mouse.up();
  assert.ok(await toolbox.isVisible());
  assert.equal(await count.textContent(), '2');
  const moved = [await cardRect(page, n1sel), await cardRect(page, n2sel)];
  const dx = moved[0].x - before[0].x, dy = moved[0].y - before[0].y;
  assert.ok(dx > 6 && dy > 3, 'the selection moved');
  assert.deepEqual([moved[1].x - before[1].x, moved[1].y - before[1].y], [dx, dy]);
  await travel(page, get, 'Control+z');
  assert.deepEqual(await cardRect(page, n1sel), before[0]);
  // Alt+F10 enters the row; arrows rove; the align panel opens with the keyboard.
  await get('.viewport').focus();
  await key('Alt+F10');
  const first = await active();
  assert.ok(first.action, 'Alt+F10 focuses the first enabled tool');
  assert.equal(await tool(first.action).getAttribute('tabindex'), '0');
  await key('ArrowRight');
  const second = await active();
  assert.ok(second.action && second.action !== first.action, 'arrow keys rove between tools');
  assert.equal(await row.locator('.fx-toolbox-option[tabindex="0"]').count(), 1);
  let onMenu = false;
  for (let i = 0; i < 10 && !onMenu; i++) {
    onMenu = (await active()).action === 'align';
    if (!onMenu) await key('ArrowRight');
  }
  assert.ok(onMenu, 'the align menu is reachable by roving focus');
  await key('ArrowDown');
  assert.ok(await panel.isVisible());
  assert.equal(await tool('align').getAttribute('aria-expanded'), 'true');
  assert.equal((await active()).arrange, 'left');
  await key('ArrowDown');
  assert.equal((await active()).arrange, 'center');
  // The arrange command runs through the same action channel as shortcuts.
  await panel.locator('[data-arrange=center]').click();
  assert.ok(await panel.isHidden());
  assert.ok((await active()).viewport);
  const aligned = await Promise.all([cardRect(page, n1sel), cardRect(page, n2sel)]);
  assert.ok(Math.abs((aligned[0].x + aligned[0].w / 2) - (aligned[1].x + aligned[1].w / 2)) < 1,
    'center alignment equalises the centers');
  await travel(page, get, 'Control+z');
  const undone = await Promise.all([cardRect(page, n1sel), cardRect(page, n2sel)]);
  assert.ok(Math.abs((undone[0].x + undone[0].w / 2) - (undone[1].x + undone[1].w / 2)) > 1);
  await travel(page, get, 'Control+y');
  const redone = await Promise.all([cardRect(page, n1sel), cardRect(page, n2sel)]);
  assert.ok(Math.abs((redone[0].x + redone[0].w / 2) - (redone[1].x + redone[1].w / 2)) < 1);
  await travel(page, get, 'Control+z');
  await key('Escape');
  assert.ok(await toolbox.isHidden(), 'an empty selection hides the toolbar');
  assert.equal(await get('.fx-selected').count(), 0);
}

// Gate 2 · Equal-gap labels, the Shift grid override and the fixture row.
// One card is dragged into a repeated gap: the gap labels must show the matched
// distance and the release must land exactly on the slot. Shift releases the
// measurement and holds the 16px grid instead.
export async function equalGapChecks(page) {
  const { get, key, saved } = await baseline(page);
  const n3sel = cardSel('n3');
  await get('[data-action="fit"]').first().click();
  const board = await boardBox(page);
  const n1sel = cardSel('n1'), n2sel = cardSel('n2');
  const n1 = await cardRect(page, n1sel), n2r = await cardRect(page, n2sel), n3 = await cardRect(page, n3sel);
  // Build one free row well below the routed chain so channels stay out of the
  // lanes. The row carries every placed card and the mix is taller than the
  // gains; a card that would hang over the board bottom is clamped and the
  // guides clear mid-drag, so the lane must fit the tallest card unclipped.
  const tall = Math.max(n1.h, n2r.h, n3.h);
  let rowY = n1.y + 200;
  if (rowY + tall + 8 > board.height) rowY = Math.max(8, n1.y - 200);
  assert.ok(rowY + tall + 8 <= board.height, 'no free row for the equal-gap fixture');
  const place = async (sel, x, y) => {
    const cur = await cardRect(page, sel);
    const from = await center(page.locator(sel + ' .fx-title strong').first());
    const to = { x: from.x + (x - cur.x) * board.scale, y: from.y + (y - cur.y) * board.scale };
    await page.mouse.move(from.x, from.y);
    await page.mouse.down();
    await page.mouse.move(to.x, to.y, { steps: 5 });
    await page.mouse.up();
    const landed = await cardRect(page, sel);
    assert.ok(Math.abs(landed.x - x) <= 8 && Math.abs(landed.y - y) <= 8,
      sel + ' landed at ' + JSON.stringify(landed) + ' instead of ' + (x + ',' + y));
    return landed;
  };
  const a = await place(n1sel, 100, rowY);
  const b = await place(n2sel, 100 + a.w + 96, rowY);
  const G = b.x - (a.x + a.w);
  assert.ok(G >= 24, 'the fixture gap is too small: ' + G);
  const slotX = b.x + b.w + G;
  assert.ok(slotX + n3.w + 8 <= board.width, 'the repeat slot does not fit the board');
  // No stationary target may cross the slot lane, or the snap stays suppressed.
  const channels = await page.locator('.node[data-node]').evaluateAll(els => els.map(el => {
    const r = el.getBoundingClientRect(), boardEl = document.querySelector('.board');
    const br = boardEl.getBoundingClientRect(), s = br.width / boardEl.offsetWidth;
    return { x: (r.left - br.left) / s, y: (r.top - br.top) / s, w: r.width / s, h: r.height / s };
  }));
  for (const t of [...channels, a]) {
    const crosses = t.x < slotX + n3.w + 6 && t.x + t.w > slotX - 6 &&
      t.y < rowY + n3.h + 6 && t.y + t.h > rowY - 6;
    assert.ok(!crosses, 'the slot lane is obstructed by ' + JSON.stringify(t));
  }
  // Approach four screen pixels short of the slot: inside the enter threshold.
  const short = 4 / board.scale;
  const from = await center(page.locator(n3sel + ' .fx-title strong').first());
  const to = { x: from.x + (slotX - short - n3.x) * board.scale, y: from.y + (rowY - n3.y) * board.scale };
  await page.mouse.move(from.x, from.y);
  await page.mouse.down();
  await page.mouse.move(to.x, to.y, { steps: 6 });
  await page.waitForSelector('.fx-guides .fx-gap[data-axis=x]', { timeout: 5000 });
  const labels = await get('.fx-guides .fx-gap[data-axis=x] span').allTextContents();
  assert.ok(labels.length >= 1 && labels.every(t => t === String(Math.round(G))),
    'gap labels show the matched distance: ' + labels.join(','));
  await page.mouse.up();
  const landed = await cardRect(page, n3sel);
  assert.ok(Math.abs(landed.x - slotX) <= 1 && Math.abs(landed.y - a.y) <= 1,
    'the selection snapped into the repeat slot: ' + JSON.stringify(landed));
  assert.ok(Math.abs((landed.x - (b.x + b.w)) - G) <= 1, 'the snapped gap matches the fixture gap');
  assert.ok(await get('.fx-guides').isHidden(), 'the guide layer clears on release');
  // Shift mid-drag releases the measurement and holds the 16px grid.
  await key('Escape');
  const cur = (await cardRect(page, n3sel)).x;
  let dx = 20;
  if ((cur + dx) % 16 === 0) dx = 21;
  const cell = Math.round((cur + dx) / 16) * 16;
  assert.notEqual(cell, cur + dx, 'the grid fixture must prove the override');
  const grab = await center(page.locator(n3sel + ' .fx-title strong').first());
  await page.mouse.move(grab.x, grab.y);
  await page.mouse.down();
  // First move stays past the 4px threshold and inside the snap threshold, so
  // the gap measurement is active when Shift releases it.
  await page.mouse.move(grab.x - 5, grab.y, { steps: 2 });
  await page.keyboard.down('Shift');
  await page.mouse.move(grab.x + dx * board.scale, grab.y, { steps: 4 });
  await page.waitForFunction(() => document.querySelector('.fx-guides')?.hidden === true,
    undefined, { timeout: 5000 });
  await page.mouse.up();
  await page.keyboard.up('Shift');
  const gridded = await cardRect(page, n3sel);
  assert.ok(Math.abs(gridded.x - cell) <= 1 && gridded.x % 16 === 0,
    'Shift snapped to the 16px grid: ' + gridded.x + ' vs ' + cell);
  assert.notEqual(gridded.x, cur + dx, 'the raw offset was overridden');
  await key('Escape');
  // Positive regression for the intended production contract: manual card
  // positions stay in the local canvas layout (fw.canvas.v1.*, saved
  // synchronously on release; docs/node-studio.md) and never enter the scene,
  // so a same-layout recall restores the mix, empties both stacks and keeps
  // the edited positions. The recall may translate the board, so compare
  // relative geometry exactly; the edits must differ from the pinned baseline
  // or this check would be vacuous.
  const edited = await Promise.all([n1sel, n2sel, n3sel].map(sel => cardRect(page, sel)));
  assert.ok(await page.evaluate(() =>
    Object.keys(localStorage).some(k => k.startsWith('fw.canvas.v1.'))),
  'the edited positions persist in the local canvas layout');
  assert.notDeepEqual(relative(edited), relative(saved.geometry),
    'the fixture edits must differ from the pinned baseline or this regression is vacuous');
  await recallScene(page);
  assert.ok(await get('[data-action="undo"]').isDisabled(), 'the regression recall leaves the undo stack empty');
  assert.ok(await get('[data-action="redo"]').isDisabled(), 'the regression recall leaves the redo stack empty');
  assert.equal(await get('#graph-link').getAttribute('aria-pressed'), 'true',
    'the regression recall preserves the configured route');
  assert.deepEqual((await edges(page)).map(e => e[1] + '>' + e[2] + ':' + e[3]).sort(), FIXTURE_CHAIN,
    'the regression recall preserves the fixture chain');
  assert.deepEqual(
    relative(await Promise.all([n1sel, n2sel, n3sel].map(sel => cardRect(page, sel)))),
    relative(edited), 'a same-layout scene recall preserves the edited local positions');
}

// Gate 3 · No-op drags write no history; a committed move is one reversible entry.
export async function historyChecks(page) {
  const { get, key } = await baseline(page);
  const sel = cardSel('n3');
  const undo = get('[data-action="undo"]'), redo = get('[data-action="redo"]');
  const rect = () => cardRect(page, sel);
  const start = await center(page.locator(sel + ' .fx-title strong').first());
  const r0 = await rect();
  // Below the 4px threshold: no drag state, no history.
  await page.mouse.move(start.x, start.y);
  await page.mouse.down();
  await page.mouse.move(start.x + 2, start.y + 1);
  await page.mouse.up();
  assert.deepEqual(await rect(), r0, 'a sub-threshold drag changes nothing');
  assert.ok(await undo.isDisabled());
  // Escape during a drag restores positions without a history entry.
  await page.mouse.move(start.x, start.y);
  await page.mouse.down();
  await page.mouse.move(start.x + 30, start.y + 12, { steps: 4 });
  await key('Escape');
  await page.mouse.up();
  assert.deepEqual(await rect(), r0, 'cancel restores the drag');
  assert.ok(await undo.isDisabled());
  // A committed move is one reversible journal entry.
  await page.mouse.move(start.x, start.y);
  await page.mouse.down();
  await page.mouse.move(start.x + 40, start.y + 20, { steps: 5 });
  await page.mouse.up();
  const moved = await rect();
  assert.ok(moved.x - r0.x > 10 && moved.y - r0.y > 5, 'the move committed');
  assert.ok(await undo.isEnabled());
  await travel(page, get, 'Control+z');
  assert.deepEqual(await rect(), r0);
  assert.ok(await undo.isDisabled());
  assert.ok(await redo.isEnabled());
  await travel(page, get, 'Control+y');
  assert.ok((await rect()).x - r0.x > 10);
  assert.ok(await undo.isEnabled());
  await travel(page, get, 'Control+z');
  assert.deepEqual(await rect(), r0);
  assert.ok(await undo.isDisabled());
  await key('Escape');
}

// Gate 4 · Reroute points: insert, plain geometry drag, cancel, Shift branch
// from the wire source and the shared edge pan. The branch and pan sub-checks
// are C-dependent (65363ab); everything before them runs on the E-only base.
export async function rerouteChecks(page) {
  const { get, key } = await baseline(page);
  const n3sel = cardSel('n3');
  await get('[data-action="fit"]').first().click();
  const undo = get('[data-action="undo"]');
  const arc = get('.fx-arc[data-from=n1][data-to=n2]').first();
  const scope = await arc.getAttribute('data-scope');
  const knot = () => arc.locator('.fx-knot');
  const knotPos = async () => knot().first().evaluate(el => [+el.getAttribute('cx'), +el.getAttribute('cy')]);
  const knotClient = async () => clientOf(page, ...(await knotPos()));
  const wiring = () => get('.board').evaluate(el => el.classList.contains('fx-wiring'));
  const p = await point(arc.locator('.hit').first());
  // Alt+click inserts one reroute point through the real journal.
  await page.keyboard.down('Alt');
  await page.mouse.click(p.x, p.y);
  await page.keyboard.up('Alt');
  assert.equal(await knot().count(), 1);
  assert.ok(await undo.isEnabled());
  const insert = await knotPos();
  // A plain button 0 drag moves only geometry, never the cable graph.
  let c = await knotClient();
  await page.mouse.move(c.x, c.y);
  await page.mouse.down();
  await page.mouse.move(c.x + 70, c.y + 50, { steps: 5 });
  assert.ok(!(await wiring()), 'a point drag is not a cable drag');
  const mid = await knotPos();
  assert.ok(mid[0] > insert[0] + 10 && mid[1] > insert[1] + 10, 'the point follows the pointer');
  await page.mouse.up();
  const dragged = await knotPos();
  assert.ok(Math.abs(dragged[0] - mid[0]) <= 2 && Math.abs(dragged[1] - mid[1]) <= 2);
  // One undo delta per gesture, reversible in order.
  await travel(page, get, 'Control+z');
  assert.deepEqual(await knotPos(), insert);
  await travel(page, get, 'Control+z');
  assert.equal(await knot().count(), 0);
  assert.ok(await undo.isDisabled());
  await travel(page, get, 'Control+y');
  assert.equal(await knot().count(), 1);
  assert.deepEqual(await knotPos(), insert);
  await travel(page, get, 'Control+y');
  assert.ok(Math.abs((await knotPos())[0] - dragged[0]) <= 2);
  await travel(page, get, 'Control+z');
  assert.deepEqual(await knotPos(), insert);
  // Window blur cancels the captured drag like any other lost pointer. The
  // Node contract (65363ab) covers a real window switch; dispatching blur on
  // the same one-line listener keeps the headless session alive. Release the
  // physical button next: production ignores the pointerup once the drag is
  // cancelled, but the synthetic pointer would otherwise stay pressed into
  // the branch gesture that follows.
  c = await knotClient();
  await page.mouse.move(c.x, c.y);
  await page.mouse.down();
  await page.mouse.move(c.x + 40, c.y + 25, { steps: 4 });
  await page.evaluate(() => window.dispatchEvent(new Event('blur')));
  await page.mouse.up();
  assert.deepEqual(await knotPos(), insert, 'blur restores the point');
  await travel(page, get, 'Control+z');
  assert.equal(await knot().count(), 0, 'the cancelled drag added no history entry');
  await travel(page, get, 'Control+y');
  assert.deepEqual(await knotPos(), insert);
  // C-dependent (65363ab): Shift turns the reroute grab into a branch drag
  // from the wire source. On an E-only base this fails here, loudly.
  const edges0 = await edges(page);
  const t3 = await center(page.locator(n3sel + ' .fx-title strong').first());
  c = await knotClient();
  await page.keyboard.down('Shift');
  await page.mouse.move(c.x, c.y);
  await page.mouse.down();
  await page.mouse.move(t3.x, t3.y, { steps: 6 });
  assert.ok(await wiring(), 'the branch arms the cable gesture');
  assert.ok(await get('.fx-ghost').count() >= 1, 'the branch previews a ghost cable');
  assert.deepEqual(await knotPos(), insert, 'the branch leaves the reroute point alone');
  await page.mouse.up();
  await page.keyboard.up('Shift');
  const edges1 = await edges(page);
  assert.equal(edges1.length, edges0.length + 1);
  assert.ok(edges1.some(e => e[0] === scope && e[1] === 'n1' && e[2] === 'n3'),
    'the branch runs from the wire source');
  assert.equal(await get('.fx-ghost').count(), 0);
  assert.ok(!(await wiring()));
  assert.deepEqual(await knotPos(), insert);
  await travel(page, get, 'Control+z');
  assert.deepEqual(await edges(page), edges0);
  // A branch dropped on empty canvas offers the wire source to the search menu.
  const empty = await emptyPoint(page);
  c = await knotClient();
  await page.keyboard.down('Shift');
  await page.mouse.move(c.x, c.y);
  await page.mouse.down();
  await page.mouse.move(empty.x, empty.y, { steps: 5 });
  await page.mouse.up();
  await page.keyboard.up('Shift');
  await get('.patch-menu input').waitFor();
  await key('Escape');
  assert.equal(await get('.patch-menu').count(), 0);
  assert.deepEqual(await edges(page), edges0);
  assert.deepEqual(await knotPos(), insert);
  // C-dependent (65363ab): a reroute drag reuses the shared edge pan curve and
  // stops with the gesture. Requires a scrollable viewport, so zoom in first.
  let scrollable = false;
  for (let i = 0; i < 16 && !scrollable; i++) {
    await get('[data-action="in"]').first().click();
    scrollable = await get('.viewport').evaluate(el =>
      el.scrollWidth > el.clientWidth + 4 && el.scrollHeight > el.clientHeight + 4);
  }
  assert.ok(scrollable, 'the viewport never became scrollable for the edge pan');
  await knot().first().evaluate(el => el.scrollIntoView({ block: 'center', inline: 'center' }));
  const s0 = await get('.viewport').evaluate(el => [el.scrollLeft, el.scrollTop]);
  const v = await get('.viewport').boundingBox();
  c = await knotClient();
  await page.mouse.move(c.x, c.y);
  await page.mouse.down();
  await page.mouse.move(v.x + v.width - 8, v.y + v.height * 0.5, { steps: 8 });
  await page.waitForFunction(([x, y]) => {
    const el = document.querySelector('.viewport');
    return el.scrollLeft > x || el.scrollTop > y;
  }, s0, { timeout: 4000 });
  await page.mouse.up();
  const s1 = await get('.viewport').evaluate(el => [el.scrollLeft, el.scrollTop]);
  await page.waitForTimeout(250); // rAF pan frames are bounded; a fixed sample proves the stop
  assert.deepEqual(s1, await get('.viewport').evaluate(el => [el.scrollLeft, el.scrollTop]),
    'the edge pan stops with the gesture');
  await travel(page, get, 'Control+z');
  assert.deepEqual(await knotPos(), insert);
  await key('Escape');
}

// The sockets are real SVG hit targets even between two default-width
// cards. Check the preview, committed geometry and actual history together.
// A branch from a reroute shares that point instead of copying it: both arcs
// keep their own .fx-knot on the same bend inside an outer .fx-reroute.fx-shared,
// one drag of the shared handle moves both arcs and their hit lines at once,
// and the shared input socket asks for confirmation before re-sourcing both
// targets. The coincident handles overlap exactly, so every shared gesture
// picks the topmost truly reachable handle by hit testing, never by DOM order.
// The old drag/geometry helpers keep their fixed single-arc before/bend
// references; the shared phase uses sharedDrag with its own edge snapshot.
export async function rerouteSocketChecks(page) {
  const { get, key } = await baseline(page);
  await get('[data-action="fit"]').first().click();
  const original=get('.fx-arc[data-from=n2][data-to=n3][data-port="0"]');
  const changed=get('.fx-arc[data-from=n1][data-to=n3][data-port="0"]');
  const branch=get('.fx-arc[data-from=n2][data-to=n3][data-port="1"]');
  const card=id=>get(cardSel(id));
  const port=(id,dir)=>card(id).locator('.fx-port[data-port='+dir+']');
  const undo=()=>travel(page,get,'Control+z');
  const redo=()=>travel(page,get,'Control+y');
  const before=await edges(page);
  const p=await point(original.locator('.hit'));
  await page.keyboard.down('Alt');
  await page.mouse.click(p.x,p.y);
  await page.keyboard.up('Alt');
  const knot=original.locator('.fx-knot');
  const position=el=>el.evaluate(n=>[+n.getAttribute('cx'),+n.getAttribute('cy')]);
  const bend=await position(knot);
  assert.equal(await get('.fx-reroute.fx-shared').count(),0,'a lone reroute point is not shared');
  const wiring=()=>get('.board').evaluate(el=>el.classList.contains('fx-wiring'));
  const geometry=async (arc,at=bend)=>{
    assert.deepEqual(await position(arc.locator('.fx-knot')),at);
    const paths=await arc.locator('path').evaluateAll(rows=>rows.map(el=>el.getAttribute('d')));
    assert.equal(new Set(paths).size,1,'hit area and visible path agree');
    assert.ok(paths[0].includes(' '+at.join(',')+' C'),'cable goes through the bend');
  };
  const drag=async (side,to,cancel)=>{
    const socket=original.locator('[data-socket='+side+']');
    const c=await center(knot);
    await page.mouse.move(c.x,c.y);
    assert.ok(await socket.evaluate(el=>Number(getComputedStyle(el).opacity)>0),'socket revealed on hover');
    const start=await center(socket);
    assert.equal(side==='input',start.x<c.x);
    await page.mouse.move(start.x,start.y,{steps:3});
    assert.ok(await socket.evaluate(el=>el.matches(':hover')),'can reach '+side+' socket in the card gap');
    await page.mouse.down();
    await page.mouse.move(to.x,to.y,{steps:6});
    const ghost=await get('.fx-ghost').getAttribute('d');
    assert.ok(side==='input'?ghost.endsWith(' '+bend.join(',')):ghost.startsWith('M'+bend.join(',')+' '),
      'preview anchors at the selected bend');
    assert.deepEqual(await edges(page),before,'no speculative graph edits');
    if (cancel==='escape') await key('Escape');
    if (cancel==='blur') await page.evaluate(()=>window.dispatchEvent(new Event('blur')));
    await page.mouse.up();
    assert.equal(await get('.fx-ghost,.fx-wiring,.fx-legal,.fx-armed').count(),0);
  };
  const out=await center(port('n1','out'));
  const mixB=await center(port('n3','b'));
  await drag('input',out,'escape');
  await drag('output',mixB,'blur');
  await drag('input',await center(port('n3','out'))); // self
  await drag('input',mixB); // wrong direction
  await drag('output',await center(port('n1','in'))); // feedback
  await drag('input',await emptyPoint(page));
  assert.deepEqual(await edges(page),before);
  assert.equal(await get('.patch-menu').count(),0);
  await undo();
  assert.equal(await get('.fx-reroute').count(),0,'no cancelled grab wrote history');
  await redo();
  await drag('input',out);
  assert.equal(await original.count(),0);
  await geometry(changed);
  await undo();
  assert.deepEqual(await edges(page),before);
  await geometry(original);
  await redo();
  await geometry(changed);
  await undo();
  // The right-socket branch shares the reroute point: both arcs keep their
  // own handle on the same bend and the outer wrap is marked fx-shared.
  await drag('output',mixB);
  assert.equal(await branch.count(),1,'the branch fills the B input');
  const shared=await edges(page);
  assert.equal(shared.length,before.length+1);
  assert.ok(shared.some(e=>e[1]==='n2'&&e[2]==='n3'&&e[3]==='1'),'the branch runs from the shared source');
  assert.equal(await original.locator('.fx-knot').count(),1,'the original arc keeps its handle');
  assert.equal(await branch.locator('.fx-knot').count(),1,'the branch keeps its own handle');
  assert.deepEqual(await position(branch.locator('.fx-knot')),bend,'both handles sit on the shared bend');
  assert.ok(await get('.fx-reroute.fx-shared').count()>=1,'the shared point is marked');
  assert.equal(await get('.fx-reroute:not(.fx-shared)').count(),0,'no unshared reroute remains');
  assert.ok(await page.evaluate(()=>[...document.querySelectorAll('.fx-arc[data-from=n2][data-to=n3] .fx-knot')]
    .every(el=>el.closest('.fx-reroute')?.classList.contains('fx-shared'))),'each handle sits in a shared wrap');
  // The coincident handles overlap exactly: hit testing picks the truly
  // reachable top handle instead of trusting DOM order.
  const topHandle=async ()=>{
    const rows=await page.evaluate(()=>{
      const found=[];
      for (const arc of document.querySelectorAll('.fx-arc[data-from=n2][data-to=n3]')) {
        const el=arc.querySelector('.fx-knot');
        if (!el) continue;
        const r=el.getBoundingClientRect();
        const x=r.x+r.width/2,y=r.y+r.height/2;
        const hit=document.elementFromPoint(x,y);
        found.push({port:arc.dataset.port,x,y,reachable:!!hit&&hit.closest('.fx-knot')===el});
      }
      return found;
    });
    assert.equal(rows.length,2,'both arcs carry a handle at the shared point');
    const reached=rows.filter(r=>r.reachable);
    assert.equal(reached.length,1,'exactly one shared handle is truly reachable');
    return reached[0];
  };
  // One drag of the shared handle moves both arcs and their hit lines in the
  // same gesture; a single undo entry moves the pair back and the redo lifts
  // it together again.
  const top=await topHandle();
  const board=await boardBox(page);
  const inside=(x,y)=>x>board.left+4&&y>board.top+4&&
    x<board.left+board.width*board.scale-4&&y<board.top+board.height*board.scale-4;
  let target={x:top.x+90,y:top.y+70};
  if (!inside(target.x,target.y)) target={x:top.x-90,y:top.y-70};
  assert.ok(inside(target.x,target.y),'no free lane for the shared point drag');
  const middle={x:(top.x+target.x)/2,y:(top.y+target.y)/2};
  const landed=async at=>{
    const w=await worldAt(page,at.x,at.y);
    return [Math.round(w[0]),Math.round(w[1])];
  };
  await page.mouse.move(top.x,top.y);
  await page.mouse.down();
  await page.mouse.move(middle.x,middle.y,{steps:4});
  assert.ok(!(await wiring()),'a shared point drag is not a cable drag');
  const mid=await landed(middle);
  await geometry(original,mid);
  await geometry(branch,mid);
  await page.mouse.up();
  const moved=await landed(target);
  assert.notDeepEqual(moved,bend,'the shared point actually moved');
  await geometry(original,moved);
  await geometry(branch,moved);
  await undo();
  await geometry(original);
  await geometry(branch);
  await redo();
  await geometry(original,moved);
  await geometry(branch,moved);
  await undo();
  await geometry(original);
  await geometry(branch);
  // The shared input socket re-sources both targets only after an explicit
  // confirmation; dropping it on the wire source opens the menu first.
  const sharedDrag=async to=>{
    const grab=await topHandle();
    await page.mouse.move(grab.x,grab.y);
    const sockets=[];
    for (const arc of [original,branch]) {
      const socket=arc.locator('.fx-socket[data-socket=input]');
      if (await socket.evaluate(el=>Number(getComputedStyle(el).opacity)>0)) sockets.push(socket);
    }
    assert.equal(sockets.length,1,'the shared point reveals one reachable input socket');
    const socket=sockets[0];
    const start=await center(socket);
    assert.ok(start.x<grab.x,'the input socket sits left of the shared point');
    await page.mouse.move(start.x,start.y,{steps:3});
    assert.ok(await socket.evaluate(el=>el.matches(':hover')),'can reach the input socket in the card gap');
    await page.mouse.down();
    await page.mouse.move(to.x,to.y,{steps:6});
    const ghost=await get('.fx-ghost').getAttribute('d');
    assert.ok(ghost.endsWith(' '+bend.join(',')),'preview anchors at the shared bend');
    assert.deepEqual(await edges(page),shared,'no speculative graph edits');
  };
  assert.ok(await get('[data-action="redo"]').isEnabled(),'the undone move stays redoable');
  await sharedDrag(out);
  await page.mouse.up();
  assert.equal(await get('.fx-ghost').count(),0,'the drop releases the preview');
  assert.ok(!(await wiring()),'the menu does not leave a cable drag armed');
  const confirmMenu=get('.patch-menu [data-patch="confirm-reroute"]');
  await confirmMenu.waitFor({timeout:5000});
  assert.deepEqual(await edges(page),shared,'opening the menu does not edit the graph');
  assert.deepEqual(await position(original.locator('.fx-knot')),bend);
  assert.deepEqual(await position(branch.locator('.fx-knot')),bend);
  await key('Escape');
  assert.equal(await get('.patch-menu').count(),0,'Esc dismisses the confirmation');
  assert.deepEqual(await edges(page),shared,'Esc leaves the graph untouched');
  assert.deepEqual(await position(original.locator('.fx-knot')),bend);
  assert.deepEqual(await position(branch.locator('.fx-knot')),bend);
  assert.ok(await get('[data-action="redo"]').isEnabled(),'the cancelled confirmation wrote no history');
  await sharedDrag(out);
  await page.mouse.up();
  await confirmMenu.waitFor({timeout:5000});
  await confirmMenu.click();
  assert.equal(await get('.patch-menu').count(),0,'confirming closes the menu');
  const scope=before[0][0];
  const resourced=before
    .map(e=>e[1]==='n2'&&e[2]==='n3'&&e[3]==='0'?[e[0],'n1','n3','0']:e)
    .concat([[scope,'n1','n3','1']])
    .sort();
  const confirmedA=get('.fx-arc[data-from=n1][data-to=n3][data-port="0"]');
  const confirmedB=get('.fx-arc[data-from=n1][data-to=n3][data-port="1"]');
  assert.equal(await original.count(),0,'both targets left the old source together');
  assert.equal(await branch.count(),0);
  assert.equal(await confirmedA.count(),1);
  assert.equal(await confirmedB.count(),1);
  assert.deepEqual(await edges(page),resourced,'confirm re-sources both targets at once');
  await geometry(confirmedA);
  await geometry(confirmedB);
  await undo();
  assert.deepEqual(await edges(page),shared,'one undo reverts the whole group');
  await geometry(original);
  await geometry(branch);
  await redo();
  assert.deepEqual(await edges(page),resourced,'one redo re-applies the whole group');
  await geometry(confirmedA);
  await geometry(confirmedB);
  await undo();
  assert.deepEqual(await edges(page),shared);
  // Undoing the branch ends the sharing: the lone arc carries no shared mark.
  await undo();
  assert.equal(await branch.count(),0);
  assert.equal(await get('.fx-reroute.fx-shared').count(),0,'a lone arc carries no shared mark');
  await geometry(original);
  // The empty drop still offers the wire source through the search menu.
  await drag('output',await emptyPoint(page));
  await get('.patch-menu [data-patch=gain]').click();
  await geometry(get('.fx-arc[data-from=n2][data-to=n4]'));
  await undo();
  assert.deepEqual(await edges(page),before);
  await geometry(original);
  await undo();
  assert.ok(await get('[data-action=undo]').isDisabled());
}

// Gate 5 · Real browser zoom and viewport geometry on the synthetic host.
// Ctrl+wheel must zoom anchored under the pointer, a plain wheel must only pan
// in standard navigation, the tool buttons must step by ten percent and fit
// must keep the board inside the client area across real viewport resizes.
export async function zoomGeometryChecks(page) {
  const { get, key } = await baseline(page);
  await get('[data-action="fit"]').first().click();
  await get('[data-canvas-settings]').click();
  await get('[data-canvas-mode="standard"] input').check();
  await key('Escape');
  assert.equal(await get('.viewport').getAttribute('data-navigation'), 'standard');
  const zoomText = () => get('#zoom').evaluate(el => parseInt(el.textContent, 10));
  const actualSize = () => page.waitForFunction(() =>
    document.querySelector('#zoom').textContent === '100%', undefined, { timeout: 5000 });
  await get('#zoom').click();
  await actualSize();
  // Real Ctrl+wheel zoom stays anchored under the pointed world pixel. Anchor
  // inside the viewport client area; at actual size the board may overflow it.
  const view = await get('.viewport').boundingBox();
  const anchor = { x: view.x + view.width / 2, y: view.y + view.height / 2 };
  const world0 = await worldAt(page, anchor.x, anchor.y);
  await page.mouse.move(anchor.x, anchor.y);
  await page.keyboard.down('Control');
  await page.mouse.wheel(0, -240);
  await page.keyboard.up('Control');
  await page.waitForFunction(() => parseInt(document.querySelector('#zoom').textContent, 10) > 100,
    undefined, { timeout: 5000 });
  const zoomed = await boardBox(page);
  assert.ok(Math.abs(await zoomText() - zoomed.scale * 100) <= 1.5, 'the zoom label tracks the board scale');
  const world1 = await worldAt(page, anchor.x, anchor.y);
  assert.ok(Math.hypot(world1[0] - world0[0], world1[1] - world0[1]) <= 2.5,
    'the wheel zoom keeps the pointed world pixel');
  // A plain wheel scrolls without touching the zoom in standard mode.
  const label = await zoomText();
  const s0 = await get('.viewport').evaluate(el => [el.scrollLeft, el.scrollTop]);
  await page.mouse.wheel(0, 160);
  await page.waitForFunction(([x, y]) => {
    const el = document.querySelector('.viewport');
    return el.scrollLeft !== x || el.scrollTop !== y;
  }, s0, { timeout: 5000 });
  assert.equal(await zoomText(), label, 'the plain wheel only pans');
  // The tool buttons step by ten percent and #zoom restores actual size.
  await get('[data-action="in"]').first().click();
  await page.waitForFunction(n => parseInt(document.querySelector('#zoom').textContent, 10) >= n + 9,
    label, { timeout: 5000 });
  const stepped = await zoomText();
  await get('[data-action="out"]').first().click();
  await page.waitForFunction(n => parseInt(document.querySelector('#zoom').textContent, 10) <= n - 9,
    stepped, { timeout: 5000 });
  await get('#zoom').click();
  await actualSize();
  // Fit and real viewport resizes keep the whole board inside the client area.
  const fits = async () => {
    await get('[data-action="fit"]').first().click();
    await page.waitForFunction(() => {
      const view = document.querySelector('.viewport'), board = document.querySelector('.board');
      const r = board.getBoundingClientRect();
      return r.width > 0 && r.width <= view.clientWidth + 1 && r.height <= view.clientHeight + 1;
    }, undefined, { timeout: 5000 });
    const scale = (await boardBox(page)).scale;
    assert.ok(Math.abs(await zoomText() - scale * 100) <= 1.5, 'fit keeps label and scale together');
  };
  await fits();
  await page.setViewportSize({ width: 1024, height: 640 });
  await fits();
  await page.setViewportSize({ width: 1280, height: 760 });
  await fits();
  await page.setViewportSize({ width: 1440, height: 900 });
  await fits();
  await key('Escape');
}

// The staged runner entry. Manual card positions stay local and survive scene
// recalls, so gates cannot share one page: every exported gate runs on its own
// fresh page from the runner's create() factory - browser.mjs create() opens a
// fresh browser context, so each gate gets isolated storage - and the context
// closes in finally even when a gate fails. No page may touch the host action
// channel: saving and recalling scenes stays inside localStorage.
export async function comfyNextChecks(create) {
  for (const gate of [mixedSelectionChecks, equalGapChecks, historyChecks, rerouteChecks, rerouteSocketChecks, zoomGeometryChecks]) {
    const page = await create();
    try {
      await gate(page);
      const traffic = await page.evaluate(() =>
        window.traffic.filter(e => ['mix', 'start', 'record'].includes(e.action)).length);
      assert.equal(traffic, 0, gate.name + ': the canvas acceptance must not touch the host action channel');
    } finally {
      await page.context().close();
    }
  }
}
