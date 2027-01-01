// SPDX-License-Identifier: AGPL-3.0-only
import assert from 'node:assert/strict';

// Structural revision comparison in the template dialog: a renumbered
// candidate must not read as node churn. The mix-linked gain is matched by
// directed port topology and reports its -3 to -9 dB change, while two
// isolated duplicate gains on each side are indistinguishable and must be
// flagged as ambiguous instead of being guessed from order or values.
const part = (nodes, links) => ({
  x: 0, y: 0,
  graph: { nodes, links },
  styles: nodes.map(() => ({})),
  sizes: nodes.map(() => null)
});
const gain = (id, value, x = 0) => ({ id, kind: 'gain', x, y: 0, values: [value], bypass: false });
const mix = id => ({ id, kind: 'mix', x: 80, y: 0, values: [-6, -6], bypass: false });
const note = id => ({ id, kind: 'note', x: 0, y: 240, values: [], bypass: false, text: 'Dry' });

const templateEntries = () => [
  { id: 'base', data: { version: 1, name: 'Base', style: {}, parts: [
    part([gain('n1', -3), gain('n2', -6), mix('n3'), note('n4'), gain('n5', -12)],
      [{ from: 'n1', to: 'n3', port: 0 }])
  ] } },
  // Reversed array order, every ID renumbered. Only the mix-linked gain
  // changes; the two isolated gains keep their values but swap places.
  { id: 'candidate', data: { version: 1, name: 'Candidate', style: {}, parts: [
    part([mix('n8'), note('n9'), gain('n6', -12), gain('n7', -6), gain('n10', -9)],
      [{ from: 'n10', to: 'n8', port: 0 }])
  ] } }
];

export async function templateRevisionChecks(page) {
  const get = selector => page.locator(selector).first();
  const text = selector => get(selector).textContent();
  const serialized = JSON.stringify(templateEntries());
  await page.evaluate(text => localStorage.setItem('fw.studio.templates.v1', text), serialized);
  const before = await page.evaluate(() => localStorage.getItem('fw.studio.templates.v1'));
  assert.equal(before, serialized);

  await get('[data-action="graph"]').first().click();
  await get('[data-canvas-templates]').click();
  await get('[data-template-list]').selectOption('base');
  assert.ok(await get('[data-template-compare]').isEnabled());
  await get('[data-template-compare]').click();

  assert.equal(await text('[data-template-base]'), 'Base');
  assert.equal(await get('[data-template-candidate]').inputValue(), 'candidate');

  // 1. Structural matching is the default, and the hint says so. Same-ID
  // matching is opt-in only: the 'Assume same capture' box is shown in
  // structural mode and unchecked by default.
  assert.equal(await get('[data-template-match]').inputValue(), 'structural');
  assert.ok(await get('[data-template-same-capture-box]').isVisible());
  assert.equal(await get('[data-template-same-capture]').isChecked(), false);
  assert.match(await text('[data-template-same-capture-box]'),
    /假设同次捕获|Assume same capture/);
  const hint = await text('[data-template-hint]');
  assert.match(hint, /结构对应|Structural|directed port topology/i);
  assert.match(hint, /端口|port/i);

  // 2. The matched pair reports its change under its renumbered IDs, with
  // no node Added/Removed churn and no wire churn for the pure renumbering.
  const fields = await text('[data-template-fields]');
  assert.match(fields, /n1 → n10/);
  assert.match(fields, /-3 → -9 dB/);
  assert.doesNotMatch(fields, /新增|移除|Added|Removed/);
  assert.doesNotMatch(await text('[data-template-wires]'), /→/);

  // 3. The indistinguishable isolated gains are ambiguous, not attributed.
  assert.ok(await get('[data-template-ambiguous-box]').isVisible());
  const ambiguous = await text('[data-template-ambiguous]');
  assert.match(ambiguous, /n2, n5 ↔ n6, n7/);
  assert.match(ambiguous, /需人工确认|Needs manual confirmation/);
  assert.match(await text('.template-preview [role=status]'),
    /对应不确定\s*1|Uncertain\s*1/);

  // 4. By-ID mode falls back to local IDs: the structural hint and the
  // matched-pair arrow are gone, replaced by node churn.
  await get('[data-template-match]').selectOption('id');
  assert.equal(await get('[data-template-match]').inputValue(), 'id');
  // The opt-in only applies to structural mode, so it is hidden in ID mode.
  assert.equal(await get('[data-template-same-capture-box]').isVisible(), false);
  assert.match(await text('[data-template-hint]'),
    /按分段顺序和段内节点 ID|section order and local node IDs/i);
  const idFields = await text('[data-template-fields]');
  assert.doesNotMatch(idFields, /→/);
  assert.match(idFields, /(?:新增|移除|Added|Removed)\s+n\d/);

  // 5. The preview is read-only: storage is byte-identical afterwards.
  assert.equal(await page.evaluate(() => localStorage.getItem('fw.studio.templates.v1')), before);
  await page.close();
}
