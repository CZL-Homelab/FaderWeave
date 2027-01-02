// SPDX-License-Identifier: AGPL-3.0-only
// Global link-render modes: synthetic stopped Studio only, no device
// access and no audio traffic. The toolbar button cycles
// spline -> straight -> linear -> spline, repainting wire geometry
// only: the rendered `d` changes shape per mode, knot insertion and
// drags land on the rendered path in every mode, and selection, focus
// and card positions stay put. The choice is a local view preference.
import assert from 'node:assert/strict';

export async function linkRenderModesChecks(page) {
  const get = s => page.locator(s);
  const action = a => get('[data-action="' + a + '"]').first().click();
  const button = get('.fx-link-render-mode-button');
  const card = n => get('.fx-card[data-fx-key$="/n' + n + '"]');
  const title = n => card(n).locator('.fx-title strong');
  const mode = () => button.getAttribute('data-link-render-mode');
  const stored = () => page.evaluate(() => JSON.parse(localStorage.getItem('fw.studio.link-render-mode.v1'))?.mode);
  const wireD = (from, to) => page.evaluate(([f, t]) => {
    const el = document.querySelector('.fx-arc[data-from="' + f + '"][data-to="' + t + '"] .line');
    return el?.getAttribute('d') ?? null;
  }, [from, to]);
  const coords = d => [...d.matchAll(/(-?\d+(?:\.\d+)?),(-?\d+(?:\.\d+)?)/g)]
    .map(m => [+m[1], +m[2]]);
  const assertSpline = async (from, to) => {
    const d = await wireD(from, to);
    assert.ok(d && d.includes(' C'), from + '>' + to + ' is a spline: ' + d);
    assert.ok(!d.includes(' L'), from + '>' + to + ' spline has no straight legs: ' + d);
  };
  // `diagonal` wires (non-collinear endpoints) must show the mode's
  // distinguishing geometry: a diagonal straight leg, or a linear
  // box route with both a vertical and a horizontal leg. Collinear
  // wires are horizontal in every mode, so only the command set is
  // checked for those.
  const assertStraight = async (from, to, diagonal = false) => {
    const d = await wireD(from, to);
    assert.ok(d && !d.includes(' C') && d.includes(' L'), from + '>' + to + ' is straight: ' + d);
    if (diagonal) {
      const pts = coords(d);
      assert.ok(pts.some((p, i) => i && p[0] !== pts[i - 1][0] && p[1] !== pts[i - 1][1]),
        from + '>' + to + ' straight has a diagonal leg: ' + d);
    }
  };
  const assertLinear = async (from, to, diagonal = false) => {
    const d = await wireD(from, to);
    assert.ok(d && !d.includes(' C') && d.includes(' L'), from + '>' + to + ' is linear: ' + d);
    const pts = coords(d);
    assert.ok(pts.length >= 3, from + '>' + to + ' linear has at least one elbow: ' + d);
    for (let i = 1; i < pts.length; i++)
      assert.ok(pts[i][0] === pts[i - 1][0] || pts[i][1] === pts[i - 1][1],
        from + '>' + to + ' linear leg ' + i + ' is axis-aligned: ' + d);
    if (diagonal) {
      assert.ok(pts.length >= 4, from + '>' + to + ' linear has elbows: ' + d);
      assert.ok(pts.some((p, i) => i && p[0] === pts[i - 1][0] && p[1] !== pts[i - 1][1]),
        from + '>' + to + ' linear has a vertical leg: ' + d);
      assert.ok(pts.some((p, i) => i && p[0] !== pts[i - 1][0] && p[1] === pts[i - 1][1]),
        from + '>' + to + ' linear has a horizontal leg: ' + d);
    }
  };
  const cycleTo = async target => {
    for (let i = 0; i < 3 && await mode() !== target; i++) await button.click();
    assert.equal(await mode(), target, 'button cycles to ' + target);
  };
  const noAudioTraffic = async () => assert.equal(await page.evaluate(() =>
    window.traffic.filter(e => ['start', 'mix', 'record'].includes(e.action)).length), 0);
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
  const pointOnWire = (from, to) => get('.fx-arc[data-from=' + from + '][data-to=' + to + '] .hit').evaluate((line, ratios) => {
    for (const t of ratios) {
      const p = line.getPointAtLength(line.getTotalLength() * t).matrixTransform(line.getScreenCTM());
      if (document.elementFromPoint(p.x, p.y) === line) return { x: p.x, y: p.y };
    }
    throw new Error('No visible wire segment for ' + from + '>' + to);
  }, [.5, .7, .3, .85, .15]);
  const knotOf = (from, to) => get('.fx-arc[data-from=' + from + '][data-to=' + to + '] .fx-knot');
  const insertKnot = async (from, to) => {
    assert.equal(await knotOf(from, to).count(), 0, from + '>' + to + ' starts without a knot');
    const at = await pointOnWire(from, to);
    await page.keyboard.down('Alt');
    await page.mouse.click(at.x, at.y);
    await page.keyboard.up('Alt');
    assert.equal(await knotOf(from, to).count(), 1, 'Alt-click inserts a knot on ' + from + '>' + to);
  };
  const dragKnot = async (from, to, dy) => {
    const knot = knotOf(from, to);
    const before = await knot.evaluate(el => [+el.getAttribute('cx'), +el.getAttribute('cy')]);
    const box = await knot.boundingBox();
    assert.ok(box, 'knot is on screen for ' + from + '>' + to);
    await page.mouse.move(box.x + box.width / 2, box.y + box.height / 2);
    await page.mouse.down();
    await page.mouse.move(box.x + box.width / 2, box.y + box.height / 2 + dy, { steps: 6 });
    await page.mouse.up();
    const after = await knot.evaluate(el => [+el.getAttribute('cx'), +el.getAttribute('cy')]);
    assert.ok(after[1] > before[1] + 15, 'knot drags down on ' + from + '>' + to + ': ' + before + ' -> ' + after);
    return after;
  };

  await action('graph');
  if (await get('#graph-link').getAttribute('aria-pressed') === 'false') await get('#graph-link').click();
  await button.waitFor();
  assert.ok(await button.isVisible());
  assert.equal(await mode(), 'spline', 'spline is the default render mode');
  assert.match(await button.innerText(), /曲线连线/);

  // Fixture: the workflow chain src>n1>n2>n3>out (four wires).
  for (let i = 0; i < 3; i++) {
    await get('.graph-route [data-action=workflow]').click();
    await get('.patch-menu [data-patch=gain]').click();
  }
  await action('fit');
  assert.equal(await get('.fx-card').count(), 3);
  assert.equal(await get('.fx-arc').count(), 4);
  // Break the fitted row so n1>n2 and n2>n3 are diagonal wires; a
  // horizontal wire renders identically in straight and linear.
  const center = async el => { const r = await el.boundingBox(); return { x: r.x + r.width / 2, y: r.y + r.height / 2 }; };
  const drag = async (a, b) => {
    await page.mouse.move(a.x, a.y);
    await page.mouse.down();
    await page.mouse.move(b.x, b.y, { steps: 6 });
    await page.mouse.up();
  };
  const topBefore = await card(2).evaluate(e => e.offsetTop);
  const n2Start = await center(title(2));
  await drag(n2Start, { x: n2Start.x, y: n2Start.y + 80 });
  assert.ok((await card(2).evaluate(e => e.offsetTop)) > topBefore + 40, 'n2 card drags down');
  await assertSpline('n1', 'n2');

  // A full cycle repaints every wire in the new geometry.
  await cycleTo('straight');
  assert.equal(await stored(), 'straight');
  await assertStraight('src', 'n1');
  await assertStraight('n1', 'n2', true);
  await assertStraight('n2', 'n3', true);
  await assertStraight('n3', 'out');
  await cycleTo('linear');
  assert.equal(await stored(), 'linear');
  await assertLinear('src', 'n1');
  await assertLinear('n1', 'n2', true);
  await assertLinear('n2', 'n3', true);
  await assertLinear('n3', 'out');
  await cycleTo('spline');
  await assertSpline('n1', 'n2');
  await assertSpline('n3', 'out');

  // English label, then back to Chinese: the mode survives a remount.
  await action('lang');
  await button.waitFor();
  assert.match(await button.innerText(), /Spline links/);
  assert.equal(await mode(), 'spline');
  await action('lang');
  await button.waitFor();
  assert.match(await button.innerText(), /曲线连线/);
  assert.equal(await get('.fx-card').count(), 3);

  // Cycling never touches selection, viewport focus or card positions.
  await title(1).click();
  assert.equal(await selectedCount(), 1);
  await get('.viewport').focus();
  assert.equal(await focusedIsViewport(), true);
  const before = { snapshot: await snapshot(), positions: await positions() };
  await cycleTo('straight');
  assert.equal(await selectedCount(), 1);
  assert.equal(await focusedIsViewport(), true);
  await cycleTo('linear');
  assert.equal(await selectedCount(), 1);
  assert.equal(await focusedIsViewport(), true);
  await cycleTo('spline');
  assert.equal(await selectedCount(), 1);
  assert.equal(await focusedIsViewport(), true);
  assert.deepEqual(await positions(), before.positions);
  assert.deepEqual(await snapshot(), before.snapshot);
  await noAudioTraffic();

  // Knot insertion and drags land on the rendered path in each mode.
  await insertKnot('n1', 'n2');
  let knot = await dragKnot('n1', 'n2', 40);
  assert.ok((await wireD('n1', 'n2')).includes(knot[0] + ',' + knot[1]), 'spline path carries the dragged knot');
  await assertSpline('n1', 'n2');

  await cycleTo('straight');
  await insertKnot('n2', 'n3');
  knot = await dragKnot('n2', 'n3', 40);
  await assertStraight('n2', 'n3', true);
  assert.ok((await wireD('n2', 'n3')).includes(knot[0] + ',' + knot[1]), 'straight path carries the dragged knot');

  await cycleTo('linear');
  await insertKnot('n3', 'out');
  knot = await dragKnot('n3', 'out', 40);
  await assertLinear('n3', 'out');
  assert.ok((await wireD('n3', 'out')).includes(knot[0] + ',' + knot[1]), 'linear path carries the dragged knot');
  await cycleTo('spline');
  await assertSpline('n2', 'n3');
  await assertSpline('n3', 'out');
  await noAudioTraffic();

  // Anchored draft preview follows the current mode and repaints on a
  // cycle without committing a wire or losing its anchor.
  const anchored = get('.fx-anchored-draft-button');
  await anchored.click();
  assert.equal(await anchored.getAttribute('aria-pressed'), 'true');
  const outBox = await get('.fx-card[data-fx-key$="/n1"] .fx-port[data-port="out"]').first().boundingBox();
  assert.ok(outBox, 'n1 output port has a bounding box');
  const port = { x: outBox.x + outBox.width / 2, y: outBox.y + outBox.height / 2 };
  const free = await page.evaluate(port => {
    const view = document.querySelector('.viewport').getBoundingClientRect();
    const board = document.querySelector('.board').getBoundingClientRect();
    const left = Math.max(view.left, board.left) + 24;
    const right = Math.min(view.right, board.right) - 24;
    const top = Math.max(view.top, board.top) + 24;
    const bottom = Math.min(view.bottom, board.bottom) - 24;
    for (let y = top; y <= bottom; y += 24)
      for (let x = left; x <= right; x += 24) {
        if (Math.abs(x - port.x) < 40 || Math.abs(y - port.y) < 40) continue;
        const el = document.elementFromPoint(x, y);
        if (el && el.closest('.viewport') &&
            !el.closest('.fx-card,.fx-port,.fx-arc,.fx-sum,.fx-anchored-draft-layer,button,input,textarea,select'))
          return { x, y };
      }
    return null;
  }, port);
  assert.ok(free, 'empty viewport point exists for a dangling draft');
  await page.mouse.move(port.x, port.y);
  await page.mouse.down();
  await page.mouse.move(free.x, free.y, { steps: 6 });
  await page.mouse.up();
  const draftHandle = get('.fw-anchored-draft-handle');
  await draftHandle.waitFor();
  assert.ok(await draftHandle.isVisible());
  const draftId = await draftHandle.getAttribute('data-draft-id');
  const draftD = () => get('.fw-anchored-draft-preview').getAttribute('d');
  const assertDraft = async kind => {
    const d = await draftD();
    assert.ok(d, 'anchored draft preview has a path');
    const pts = coords(d);
    if (kind === 'spline') {
      assert.ok(d.includes(' C') && !d.includes(' L'), 'anchored spline preview: ' + d);
    } else if (kind === 'straight') {
      assert.ok(!d.includes(' C') && d.includes(' L'), 'anchored straight preview: ' + d);
      assert.equal(pts.length, 2, 'anchored straight preview is one segment: ' + d);
      assert.ok(pts[0][0] !== pts[1][0] && pts[0][1] !== pts[1][1],
        'anchored straight preview is diagonal: ' + d);
    } else {
      assert.ok(!d.includes(' C') && d.includes(' L'), 'anchored linear preview: ' + d);
      assert.equal(pts.length, 4, 'anchored linear preview is a box route: ' + d);
      for (let i = 1; i < pts.length; i++)
        assert.ok(pts[i][0] === pts[i - 1][0] || pts[i][1] === pts[i - 1][1],
          'anchored linear leg ' + i + ' is axis-aligned: ' + d);
    }
  };
  const arcsBeforeDraft = await get('.fx-arc').count();
  await assertDraft('spline');
  await cycleTo('straight');
  await assertDraft('straight');
  assert.equal(await draftHandle.getAttribute('data-draft-id'), draftId, 'draft survives straight cycle');
  assert.equal(await get('.fx-anchored-draft-anchor').getAttribute('data-from'), 'n1');
  assert.equal(await get('.fx-arc').count(), arcsBeforeDraft, 'mode cycle adds no wire');
  await cycleTo('linear');
  await assertDraft('linear');
  assert.equal(await draftHandle.getAttribute('data-draft-id'), draftId, 'draft survives linear cycle');
  assert.equal(await get('.fx-arc').count(), arcsBeforeDraft, 'mode cycle adds no wire');
  await cycleTo('spline');
  await assertDraft('spline');
  await page.keyboard.press('Escape');
  await page.waitForFunction(() => !document.querySelector('.fw-anchored-draft-handle'));
  assert.equal(await anchored.getAttribute('aria-pressed'), 'false');
  await noAudioTraffic();

  // Narrow viewport: the control stays in flow, inside and uncovered.
  await page.setViewportSize({ width: 360, height: 640 });
  await button.waitFor();
  assert.ok(await button.isVisible());
  const box = await button.boundingBox();
  assert.ok(box && box.x >= -1 && box.x + box.width <= 361, 'button inside 360px window');
  assert.equal(await page.evaluate(() => {
    const b = document.querySelector('.fx-link-render-mode-button');
    const r = b.getBoundingClientRect();
    const el = document.elementFromPoint(r.left + r.width / 2, r.top + r.height / 2);
    return el === b || b.contains(el);
  }), true, 'nothing covers the link-render-mode button');
  await cycleTo('straight');
  await assertStraight('n1', 'n2', true);
  await cycleTo('spline');
  await page.setViewportSize({ width: 1440, height: 900 });

  // The choice is a local view preference: it survives a reload.
  await cycleTo('linear');
  assert.equal(await stored(), 'linear');
  await page.reload();
  await page.waitForSelector('[data-action="probe"]');
  await action('graph');
  if (await get('#graph-link').getAttribute('aria-pressed') === 'false') await get('#graph-link').click();
  await button.waitFor();
  assert.equal(await mode(), 'linear', 'persisted mode restored after reload');
  assert.match(await button.innerText(), /直角连线/);
  await noAudioTraffic();
  await page.close();
}
