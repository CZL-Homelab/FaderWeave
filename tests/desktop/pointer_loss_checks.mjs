// SPDX-License-Identifier: AGPL-3.0-only
// See ComfyUI_frontend f139c90 LGraphCanvas.gesture.test.ts. Exercise the
// capturing element, its viewport ancestor and the next gesture in Chromium.
import assert from 'node:assert/strict';

const cardSel = id => '.fx-card[data-fx-key$="/' + id + '"]';
const FIXTURE_CHAIN = ['n1>n2:0', 'n2>n3:0', 'n3>out:0', 'src>n1:0'];

const cardRect = (page, sel) => page.locator(sel).evaluate(el =>
  ({ x: el.offsetLeft, y: el.offsetTop, w: el.offsetWidth, h: el.offsetHeight }));

const center = async el => {
  const r = await el.boundingBox();
  assert.ok(r, 'element has no box');
  return { x: r.x + r.width / 2, y: r.y + r.height / 2 };
};

const edges = page => page.locator('.fx-arc').evaluateAll(rows =>
  rows.map(r => [r.dataset.scope, r.dataset.from, r.dataset.to, r.dataset.port]).sort());

// Keep keyboard undo scoped to the canvas even when a toolbar button has focus.
const travel = async (page, get, k) => {
  await get('.viewport').focus();
  await page.keyboard.press(k);
};

// The residue probes every lost gesture must leave behind: no guide element,
// no visible marquee, no active resize handle, no drag state.
const assertNoCanvasResidue = async (page, context) => {
  assert.equal(await page.locator('.fx-guides > *').count(), 0, context + ': no guide element survives');
  assert.equal(await page.locator('.fx-guides[hidden]').count(), 1, context + ': the guide layer is hidden');
  assert.equal(await page.locator('.fx-marquee:not([hidden])').count(), 0, context + ': no marquee survives');
  assert.equal(await page.locator('.fx-size-handle.active').count(), 0, context + ': no resize handle keeps the active class');
};

// Explicit fixture · 真实 fixture 前置: the graph view, the workflow-inserted
// chain and its exact wiring exist before any gate gesture. Every gate gets a
// fresh page (pointerLossChecks creates one per gate), so no scene pin is
// needed; history invariance is asserted relative to the pre-gesture state.
async function browserBaseline(page) {
  const get = s => page.locator(s), key = k => page.keyboard.press(k);
  await get('[data-action="graph"]').first().click();
  if (await get('#graph-link').getAttribute('aria-pressed') === 'false') await get('#graph-link').click();
  await key('Escape');
  for (const kind of ['gain', 'gain', 'mix']) {
    await get('.graph-route [data-action=workflow]').click();
    await get('.patch-menu [data-patch="' + kind + '"]').click();
  }
  await get('[data-action="fit"]').first().click();
  await get('.viewport').focus();
  for (const id of ['n1', 'n2', 'n3']) assert.equal(await get(cardSel(id)).count(), 1, 'the fixture chain carries ' + id + ' exactly once');
  assert.equal(await get(cardSel('n3')).getAttribute('data-kind'), 'mix', 'the fixture chain kinds are exact');
  assert.deepEqual((await edges(page)).map(e => e[1] + '>' + e[2] + ':' + e[3]).sort(), FIXTURE_CHAIN,
    'the fixture chain is wired as inserted');
  return { get, key };
}

// One real captured drag, interrupted mid-gesture, then a stray release and a
// clean committing drag. shared by the three gates below; each passes its own
// interruption.
async function dragThenInterrupt(page, get, interrupt, context) {
  const sel = cardSel('n2');
  const rect = () => cardRect(page, sel);
  const undo = get('[data-action="undo"]');
  const title = get(sel + ' .fx-title strong').first();
  const cursor = locator => locator.evaluate(el => getComputedStyle(el).cursor);
  const start = await center(title);
  const r0 = await rect();
  const undoState = await undo.isDisabled();
  await page.mouse.move(start.x, start.y);
  await page.mouse.down();
  assert.equal(await cursor(title), 'grab');
  await page.mouse.move(start.x + 40, start.y + 12, { steps: 4 });
  // The production toolbox retires during a running drag: this is the live
  // drag signal, independent of any snap the equal-gap guides may apply.
  assert.ok(await get('.fx-toolbox').isHidden(), context + ': the drag is live mid-gesture');
  assert.notDeepEqual(await rect(), r0, context + ': card has moved before interruption');
  assert.equal(await cursor(title), 'grabbing');
  await interrupt(page, sel);
  await page.mouse.up();
  assert.equal(await cursor(title), 'grab');
  assert.deepEqual(await rect(), r0, context + ': the card returns to its pre-gesture position');
  assert.equal(await undo.isDisabled(), undoState, context + ': the interruption records no history');
  await assertNoCanvasResidue(page, context);
  // Resume from the body label, clear of the port and control buttons.
  const body = get(sel + ' .fx-inlet');
  const next = await center(body);
  await page.mouse.move(next.x, next.y);
  await page.mouse.down();
  await page.mouse.move(next.x + 40, next.y + 20, { steps: 5 });
  assert.equal(await cursor(body), 'grabbing');
  await page.mouse.up();
  assert.notEqual(await cursor(body), 'grabbing');
  const moved = await rect();
  assert.ok(moved.x - r0.x > 10 && moved.y - r0.y > 5, context + ': the later move committed');
  assert.ok(await undo.isEnabled(), context + ': the commit is undoable');
  await travel(page, get, 'Control+z');
  assert.deepEqual(await rect(), r0, context + ': undo restores the position');
  await page.keyboard.press('Escape');
  return { r0, undoState };
}

// Gate B1 · real capture loss. The steal is the experiment: another element
// takes the pointer for real, so Chromium fires lostpointercapture on the
// captured title. The assertion is the outcome (restore, no commit), which is
// correct only if that event reaches the viewport listener. The synthetic
// dispatch below separates the two contracts: handler reaction (Node-proven)
// versus real browser propagation (only this gate can answer).
async function pointerLossCaptureChecks(page) {
  const { get } = await browserBaseline(page);
  // Handler-level variant first: a bubbling lostpointercapture at the capture
  // target, exactly what the Node harness dispatches. This sub-check passing
  // while the real steal below fails separates a correct handler from a
  // browser that does not deliver the event to the viewport listener.
  await dragThenInterrupt(page, get, async (p, selector) => {
    await p.evaluate(sel => {
      const el = document.querySelector(sel + ' .fx-title');
      if (!el) throw new Error('the captured title is gone');
      el.dispatchEvent(new PointerEvent('lostpointercapture', { pointerId: 1, bubbles: true }));
    }, selector);
  }, 'capture loss (synthetic dispatch)');
  // Focus stays on the viewport through the whole exchange.
  assert.ok(await page.evaluate(() => !!document.activeElement?.matches?.('.viewport')),
    'capture loss: focus stays on the viewport');
  // The discriminating experiment: a real capture steal. The viewport takes
  // pointer 1 away from the title, so Chromium fires lostpointercapture on
  // the captured title. The restore assertion is correct only if that real
  // event reaches the viewport listener.
  await dragThenInterrupt(page, get, async p => {
    await p.evaluate(() => {
      const el = document.querySelector('.viewport');
      if (!el || typeof el.setPointerCapture !== 'function') throw new Error('no pointer capture API');
      el.setPointerCapture(1);
    });
  }, 'capture loss (real steal)');

  // Release left while middle still holds capture. Subsequent motion and
  // the final mouseup must not extend the move or create another edit.
  const sel = cardSel('n2'), title = get(sel + ' .fx-title strong').first();
  const before = await cardRect(page, sel);
  const start = await center(title);
  await page.mouse.move(start.x, start.y);
  await page.mouse.down();
  await page.mouse.move(start.x + 44, start.y + 15, { steps: 5 });
  await page.evaluate(() => new Promise(resolve => requestAnimationFrame(resolve)));
  assert.equal(await title.evaluate(el => getComputedStyle(el).cursor), 'grabbing');
  const held = await cardRect(page, sel);
  assert.notDeepEqual(held, before);
  await page.mouse.down({ button: 'middle' });
  await page.mouse.up({ button: 'left' });
  await page.mouse.move(start.x + 96, start.y + 32, { steps: 3 });
  await page.mouse.up({ button: 'middle' });
  assert.deepEqual(await cardRect(page, sel), held);
  await assertNoCanvasResidue(page, 'primary release');
  await travel(page, get, 'Control+z');
  assert.deepEqual(await cardRect(page, sel), before);
  assert.deepEqual((await edges(page)).map(e => e[1] + '>' + e[2] + ':' + e[3]).sort(), FIXTURE_CHAIN);
}

// Gate B2 · pointercancel mid-drag. A real cancel bubbles to the viewport
// listener; the stray pointerup afterwards must be inert.
async function pointerLossCancelChecks(page) {
  const { get } = await browserBaseline(page);
  await dragThenInterrupt(page, get, async (p, selector) => {
    await p.evaluate(sel => {
      const el = document.querySelector(sel + ' .fx-title');
      if (!el) throw new Error('the captured title is gone');
      el.dispatchEvent(new PointerEvent('pointercancel', { pointerId: 1, bubbles: true }));
    }, selector);
  }, 'pointercancel');
}

// Gate B3 · window blur mid-drag, dispatched exactly like the reroute gate of
// comfy_next_checks.mjs: a real window switch cancels the captured drag.
async function pointerLossBlurChecks(page) {
  const { get } = await browserBaseline(page);
  await dragThenInterrupt(page, get, async p => {
    await p.evaluate(() => window.dispatchEvent(new Event('blur')));
  }, 'window blur');
}

async function channelCaptureChecks(page) {
  const { get } = await browserBaseline(page);
  const plug = await center(get('.node.src [data-plug]').first());
  const wiring = await edges(page);
  await page.mouse.move(plug.x, plug.y);
  await page.mouse.down();
  await page.mouse.move(plug.x + 62, plug.y + 26, { steps: 4 });
  assert.equal(await get('.patch-line').count(), 1, 'a preview wire is active');
  await page.evaluate(() => window.dispatchEvent(new Event('blur')));
  assert.equal(await get('.patch-line').count(), 0, 'blur removes the preview before release');
  await page.mouse.up();
  assert.deepEqual(await edges(page), wiring);
  assert.equal(await get('.patch-menu').count(), 0);
  for (const [kind, direction] of [['src', 1], ['sink', -1]]) {
    const el = get('.node.' + kind).first();
    const start = await center(el.locator('.node-id'));
    const position = () => el.evaluate(n => n.style.transform);
    const initial = await position();
    const drag = async () => {
      await page.mouse.move(start.x, start.y);
      await page.mouse.down();
      await page.mouse.move(start.x + 72 * direction, start.y + 33, { steps: 5 });
      assert.ok(await el.evaluate(n => n.hasPointerCapture(1)), kind + ' owns the active pointer');
      assert.notEqual(await position(), initial, kind + ' has moved');
    };
    await drag();
    const moved = await position();
    await el.dispatchEvent('lostpointercapture', { pointerId: 2, bubbles: true });
    assert.equal(await position(), moved, 'a foreign capture loss is ignored');
    // Transfer the active pointer. The browser dispatches lostpointercapture
    // on the old owner when it processes the next pointer event.
    await get('.viewport').evaluate(v => v.setPointerCapture(1));
    await page.mouse.move(start.x + 73 * direction, start.y + 34);
    await page.mouse.up();
    assert.equal(await position(), initial, kind + ' capture loss restores the channel');
    await assertNoCanvasResidue(page, kind);
    await drag();
    await page.mouse.up();
    assert.notEqual(await position(), initial, kind + ' normal release still commits');
    await travel(page, get, 'Control+z');
    assert.equal(await position(), initial, kind + ' only needs one undo');
    await page.keyboard.press('Escape');
  }
}

// Fresh page per gate, host silence asserted per gate, contexts always closed.
export async function pointerLossChecks(create) {
  for (const gate of [pointerLossCaptureChecks, pointerLossCancelChecks, pointerLossBlurChecks, channelCaptureChecks]) {
    const page = await create();
    try {
      await gate(page);
      const traffic = await page.evaluate(() =>
        window.traffic.filter(e => ['mix', 'start', 'stop', 'record'].includes(e.action)).length);
      assert.equal(traffic, 0, gate.name + ': the pointer-loss gates must not touch the host action channel');
    } finally {
      await page.context().close();
    }
  }
}
