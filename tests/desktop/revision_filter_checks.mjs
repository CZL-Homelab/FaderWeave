// SPDX-License-Identifier: AGPL-3.0-only
import assert from 'node:assert/strict';

// Revision compare filters rows by section: the group shows only its style,
// the first section shows n1 and the lost wire. Hiding layout fields keeps
// value and wire rows, and another candidate clears both filters.
export async function revisionFilterChecks(page) {
  const get = selector => page.locator(selector).first();
  const text = selector => get(selector).textContent();
  const fields = () => text('[data-template-fields]');
  const wires = () => text('[data-template-wires]');
  const picker = get('[data-template-candidate]');
  const part = get('[data-template-part]'), hide = get('[data-template-hide-layout]');
  assert.equal(await picker.inputValue(), 'new');
  assert.equal(await part.inputValue(), '');
  assert.ok(!await hide.isChecked());
  await page.evaluate(()=>{
    window.revisionChanges=0;
    window.detectRevisionChange=event=>{
      if (event.target.closest('.template-preview')) window.revisionChanges++;
    };
    document.addEventListener('change',window.detectRevisionChange);
  });
  await part.selectOption('0');
  assert.match(await fields(), /#008899/);
  assert.doesNotMatch(await fields(), /n1/);
  assert.doesNotMatch(await wires(), /→/);
  await part.selectOption('1');
  assert.match(await fields(), /n1[^\n]*-6 dB/);
  assert.match(await fields(), /X · /);
  assert.match(await wires(), /→/);
  await hide.focus();
  await page.keyboard.press('Space');
  assert.ok(await hide.evaluate(el => el === document.activeElement));
  assert.ok(await hide.isChecked());
  assert.doesNotMatch(await fields(), /X · /);
  assert.match(await fields(), /n1[^\n]*-6 dB/);
  assert.match(await wires(), /→/);
  await part.selectOption('');
  assert.doesNotMatch(await fields(), /Style ·|样式 ·/);
  assert.match(await fields(), /n1[^\n]*-6 dB/); assert.match(await wires(), /→/);
  await part.selectOption('0');
  assert.match(await fields(),/当前筛选下无结果|No matching changes/);
  assert.match(await text('.template-preview [role=status]'),/0 \/ [1-9].*0 \/ 1/);
  await picker.selectOption('copy');
  assert.equal(await part.inputValue(), '');
  assert.equal(await hide.isChecked(), false);
  assert.doesNotMatch(await fields(), /n1/);
  await picker.selectOption('new');
  assert.equal(await part.inputValue(), '');
  assert.equal(await hide.isChecked(), false);
  assert.match(await fields(), /n1[^\n]*-6 dB/);
  assert.match(await wires(), /→/);
  assert.equal(await page.evaluate(()=>{
    document.removeEventListener('change',window.detectRevisionChange);
    const changes=window.revisionChanges;
    delete window.detectRevisionChange;
    delete window.revisionChanges;
    return changes;
  }),0,'filtering must not commit a pending document edit');
}
