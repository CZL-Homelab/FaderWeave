// SPDX-License-Identifier: AGPL-3.0-only
import assert from 'node:assert/strict';

// The caller supplies an editable canvas with at least two visible processors.
export async function frameChecks(page) {
  const view=page.locator('.viewport');
  const cards=view.locator('section.fx-card[data-fx-key]:visible');
  const selected=view.locator('.fx-card.fx-selected');
  const count=await cards.count();
  assert.ok(count>=2);
  await view.focus();
  await page.keyboard.press('Control+a');
  assert.equal(await selected.count(),count);
  await page.keyboard.press('Control+g');
  const box=view.locator('.fx-frame-active').first();
  const name=box.locator('.fx-frame-name');
  const input=box.locator('.fx-frame-rename');
  assert.ok(await input.isVisible());
  await input.fill('Demo FX');
  await input.press('Control+a');
  await input.press('Delete');
  assert.equal(await cards.count(),count);
  await input.fill('Demo FX');
  await input.press('Enter');
  assert.equal(await name.textContent(),'Demo FX');
  await name.dblclick();
  await input.fill('Cancel');
  await input.press('Escape');
  assert.equal(await name.textContent(),'Demo FX');
  assert.equal(await selected.count(),count);
  await box.locator('[data-frame-action="menu"]').click();
  await page.locator('.patch-menu [data-patch="ungroup"]').click();
  assert.equal(await view.locator('.fx-frame-active').count(),0);
  await view.focus();
  await page.keyboard.press('Escape');
  assert.equal(await selected.count(),0);
  assert.equal(await cards.count(),count);
}
