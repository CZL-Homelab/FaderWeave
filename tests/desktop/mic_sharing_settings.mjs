// SPDX-License-Identifier: AGPL-3.0-only
import assert from 'node:assert/strict';

// Mic sharing floor, retain and trim restyle only the synthetic example: floor
// bounds quiet mic 2 near -6 dB, trim moves mic 2's input RMS alone, retain
// feeds the reopened block, hard-muted mic 1 never competes, and a keyboard
// reset restores defaults and focus with the panel left expanded.
export async function micSharingSettings(page, steady) {
  const get = selector => page.locator(selector).first();
  const panel = page.locator('[data-mic-sharing]'), reset = get('button[data-mic-reset]');
  const floor = get('[data-mic-floor]'), retain = get('[data-mic-retain]'), trim = get('[data-mic-trim]');
  const rows = ['solo','overlap','quiet','pause','muted','reopen'];
  const cells = async id => (await panel.locator('[data-mic-block="'+id+'"] td')
    .evaluateAll(tds => tds.map(td => td.innerText))).map(text => text.replace(/[\u2212\u2013]/g,'-'));
  const readings = text => (text.match(/-∞|[+-]?\d+\.\d/g) ?? []).map(value => value === '-∞' ? -Infinity : Number(value));
  const table = async () => Object.fromEntries(await Promise.all(rows.map(async id => [id, await cells(id)])));
  const input = text => readings(text)[0], change = text => readings(text)[2];
  const defaults = async () => assert.deepEqual(await Promise.all(
    [floor.inputValue(), retain.inputValue(), trim.inputValue()]), ['0.25','0.5','0'], 'mic defaults');
  await defaults();
  const base = await table();
  await floor.focus();
  await floor.selectOption('0.5');
  assert.ok(await floor.evaluate(el => el === document.activeElement));
  await steady('mic floor 0.5');
  const quiet = await cells('quiet');
  assert.equal(input(quiet[1]), input(base.quiet[1]), 'floor keeps quiet mic 2 input');
  assert.ok(Math.abs(change(quiet[1]) + 6) <= 0.15, 'floor 0.5 bounds quiet mic 2 near -6.0 dB: '+quiet[1]);
  await floor.selectOption('0.25');
  assert.deepEqual(await cells('quiet'), base.quiet, 'default floor restores the quiet row');
  await trim.selectOption('-12'); await steady('mic trim -12');
  const trimmed = await table();
  for (const id of rows) {
    assert.equal(input(trimmed[id][0]), input(base[id][0]), 'trim keeps mic 1 input in '+id);
    if (Number.isFinite(input(base[id][1])))
      assert.ok(Math.abs(input(trimmed[id][1]) - input(base[id][1]) + 12) <= 0.15, 'trim -12 moves mic 2 input in '+id);
  }
  await trim.selectOption('0'); await retain.selectOption('0.875'); await steady('mic retain 0.875');
  const muted = await cells('muted');
  assert.deepEqual(readings(muted[0]), [-Infinity,-Infinity], 'hard mute keeps mic 1 silent');
  assert.ok(Math.abs(change(muted[1])) <= 0.05, 'hard mute leaves mic 2 at unity: '+muted[1]);
  for (const id of ['solo','overlap','pause','muted'])
    assert.deepEqual(await cells(id), base[id], 'retain leaves the '+id+' block alone');
  assert.notDeepEqual(await cells('reopen'), base.reopen, 'retain carries level into the reopened block');
  await floor.selectOption('0.5'); await trim.selectOption('-12');
  await reset.focus(); await page.keyboard.press('Space');
  assert.ok(await reset.evaluate(el => el === document.activeElement), 'reset keeps keyboard focus');
  await defaults();
  assert.deepEqual(await table(), base, 'reset restores the default table');
  await steady('mic reset');
  assert.equal(await get('[data-action="mic-sharing"]').getAttribute('aria-expanded'),'true','panel stays expanded');
  assert.ok(await panel.isVisible(), 'mic sharing stays visible with defaults');
}
