// SPDX-License-Identifier: AGPL-3.0-only
// Anchored reroute drafts from wire segments: synthetic page only, no
// device access. Anchoring on an existing wire segment (its source node
// becomes the anchor), dragging a free end and releasing must never
// touch an existing wire, a mute, recording traffic or a saved scene.
// Only a gated release on a legal free input port creates a real wire,
// through the host's validated command('link') path, and one undo then
// removes exactly that wire.
import assert from 'node:assert/strict';

export async function anchoredDraftChecks(page) {
  const get = s => page.locator(s);
  const action = a => get('[data-action="' + a + '"]').first().click();
  const button = get('.fx-anchored-draft-button');
  const cardSel = id => '.fx-card[data-fx-key$="/' + id + '"]';
  const portCenter = async (id, port) => {
    const box = await get(cardSel(id) + ' .fx-port[data-port="' + port + '"]').first().boundingBox();
    assert.ok(box, id + ' ' + port + ' port has a bounding box');
    return { x: box.x + box.width / 2, y: box.y + box.height / 2 };
  };
  const wirePoint = async selector => page.locator(selector).first().evaluate(el => {
    for (const t of [.5, .7, .3, .85, .15, .9, .25]) {
      const p = el.getPointAtLength(el.getTotalLength() * t).matrixTransform(el.getScreenCTM());
      if (document.elementFromPoint(p.x, p.y) === el) return { x: p.x, y: p.y };
    }
    throw new Error('No visible wire segment for ' + selector);
  });
  const edges = () => get('.fx-arc').evaluateAll(rows =>
    rows.map(r => [r.dataset.scope, r.dataset.from, r.dataset.to, r.dataset.port]).sort());
  const state = () => page.evaluate(() => ({
    cards: document.querySelectorAll('.fx-card').length,
    arcs: document.querySelectorAll('.fx-arc').length,
    ports: document.querySelectorAll('.fx-port').length,
    muted: document.querySelectorAll('.fx-card[data-muted="true"]').length,
    taps: document.querySelectorAll('.fx-tap').length,
    traffic: window.traffic.length,
  }));
  const dragTo = async (from, to) => {
    await page.mouse.move(from.x, from.y);
    await page.mouse.down();
    await page.mouse.move(to.x, to.y, { steps: 6 });
    await page.mouse.up();
  };
  const arm = async () => {
    await button.click();
    assert.equal(await button.getAttribute('aria-pressed'), 'true');
  };
  // A refused release leaves the draft dangling with a reason; Escape
  // then discards it and every observable must return to `before`.
  const refused = async (before, reason) => {
    await get('.fw-anchored-draft-handle').waitFor();
    assert.equal(await get('.fw-anchored-draft-handle').getAttribute('data-dangling'), 'true');
    assert.match(await get('.fw-anchored-draft-status').first().innerText(), reason);
    await page.keyboard.press('Escape');
    await page.waitForFunction(() => !document.querySelector('.fw-anchored-draft-handle'));
    assert.equal(await button.getAttribute('aria-pressed'), 'false');
    assert.deepEqual(await edges(), before.edges);
    assert.deepEqual(await state(), before.state);
  };

  await action('graph');
  if (await get('#graph-link').getAttribute('aria-pressed') === 'false') await get('#graph-link').click();
  await button.waitFor();
  assert.ok(await button.isVisible());
  assert.match(await button.innerText(), /锚定草稿/);
  assert.equal(await button.getAttribute('aria-pressed'), 'false');

  // Fixture: the workflow chain src>n1>n2>n3(mix)>out, with n3's B input
  // free. Real wires are the segment-anchoring fixture.
  for (const kind of ['gain', 'gain', 'mix']) {
    await get('.graph-route [data-action="workflow"]').click();
    await get('.patch-menu [data-patch="' + kind + '"]').click();
  }
  await action('fit');
  assert.equal(await get(cardSel('n3')).getAttribute('data-kind'), 'mix');
  const chain = await edges();
  assert.equal(chain.length, 4, 'fixture chain has four wires');
  assert.ok(chain.some(e => e[1] === 'n1' && e[2] === 'n2' && e[3] === '0'));
  assert.ok(chain.some(e => e[1] === 'n3' && e[2] === 'out' && e[3] === '0'));
  const before = { edges: chain, state: await state() };

  // NEGATIVE 1 — wrong side: segment n1>n2 released on an output port.
  await arm();
  await dragTo(await wirePoint('.fx-arc[data-from="n1"][data-to="n2"] .hit'),
    await portCenter('n2', 'out'));
  await refused(before, /端口类型不匹配/);

  // NEGATIVE 2 — full destination: segment n1>n2 released on n2's
  // occupied A input.
  await arm();
  await dragTo(await wirePoint('.fx-arc[data-from="n1"][data-to="n2"] .hit'),
    await portCenter('n2', 'in'));
  await refused(before, /已被占用/);

  // NEGATIVE 3 — loop: segment n3>out (source n3) released on n3's own
  // free B input, feeding the anchor's source back into itself.
  await arm();
  await dragTo(await wirePoint('.fx-arc[data-from="n3"][data-to="out"] .hit'),
    await portCenter('n3', 'b'));
  await refused(before, /反馈环路/);

  // NEGATIVE 4 — Escape mid-drag: press on the segment, move, cancel
  // before any release; the draft and the original wire are untouched.
  await arm();
  const segStart = await wirePoint('.fx-arc[data-from="n1"][data-to="n2"] .hit');
  await page.mouse.move(segStart.x, segStart.y);
  await page.mouse.down();
  await page.mouse.move(segStart.x + 140, segStart.y + 90, { steps: 4 });
  await get('.fw-anchored-draft-preview').waitFor({ state: 'attached' });
  assert.match(await get('.fw-anchored-draft-preview').getAttribute('d'), /^M\d/);
  await page.keyboard.press('Escape');
  await page.mouse.up();
  await page.waitForFunction(() => !document.querySelector('.fw-anchored-draft-handle'));
  assert.equal(await button.getAttribute('aria-pressed'), 'false');
  assert.deepEqual(await edges(), before.edges);
  assert.deepEqual(await state(), before.state);

  // POSITIVE — segment n1>n2 to the legal free n3 B input: a real new
  // wire appears, the original wire remains, the draft is gone.
  await arm();
  await dragTo(await wirePoint('.fx-arc[data-from="n1"][data-to="n2"] .hit'),
    await portCenter('n3', 'b'));
  assert.equal(await get('.fw-anchored-draft-handle').count(), 0);
  assert.equal(await button.getAttribute('aria-pressed'), 'false');
  assert.equal(await get('.fx-arc[data-from="n1"][data-to="n3"][data-port="1"]').count(), 1,
    'segment-anchored commit creates n1>n3:1');
  assert.equal(await get('.fx-arc[data-from="n1"][data-to="n2"][data-port="0"]').count(), 1,
    'original wire n1>n2 remains');
  const newEdge = await get('.fx-arc[data-from="n1"][data-to="n3"][data-port="1"]').first()
    .evaluate(el => [el.dataset.scope, el.dataset.from, el.dataset.to, el.dataset.port]);
  assert.deepEqual(await edges(), [...before.edges, newEdge].sort());
  assert.deepEqual(await state(), { ...before.state, arcs: before.state.arcs + 1 });

  // UNDO — one undo removes exactly the new wire, original intact.
  await get('.viewport').focus();
  await page.keyboard.press('Control+z');
  assert.equal(await get('.fx-arc[data-from="n1"][data-to="n3"][data-port="1"]').count(), 0);
  assert.equal(await get('.fx-arc[data-from="n1"][data-to="n2"][data-port="0"]').count(), 1);
  assert.deepEqual(await edges(), before.edges);
  assert.deepEqual(await state(), before.state);

  // Port anchoring is unchanged: anchor on an output port, drag free,
  // Escape leaves everything as it was.
  await arm();
  const outStart = await portCenter('n1', 'out');
  await page.mouse.move(outStart.x, outStart.y);
  await page.mouse.down();
  await page.mouse.move(outStart.x + 120, outStart.y + 80, { steps: 4 });
  await get('.fw-anchored-draft-preview').waitFor({ state: 'attached' });
  await page.mouse.up();
  assert.ok(await get('.fw-anchored-draft-handle').isVisible());
  await page.keyboard.press('Escape');
  await page.waitForFunction(() => !document.querySelector('.fw-anchored-draft-handle'));
  assert.deepEqual(await edges(), before.edges);
  assert.deepEqual(await state(), before.state);

  // Narrow viewport: the control stays in flow and uncovered.
  await page.setViewportSize({ width: 360, height: 640 });
  await button.waitFor();
  assert.ok(await button.isVisible());
  const box360 = await button.boundingBox();
  assert.ok(box360 && box360.x + box360.width <= 361 && box360.x >= -1, 'button stays inside the window');
  const hit = await page.evaluate(() => {
    const b = document.querySelector('.fx-anchored-draft-button');
    const r = b.getBoundingClientRect();
    const el = document.elementFromPoint(r.left + r.width / 2, r.top + r.height / 2);
    return el === b || b.contains(el);
  });
  assert.equal(hit, true, 'nothing covers the anchored-draft button');
  await page.setViewportSize({ width: 1440, height: 900 });
  await page.close();
}
