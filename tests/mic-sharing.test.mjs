// SPDX-License-Identifier: AGPL-3.0-only
import test from 'node:test';
import assert from 'node:assert/strict';
import { micSharingTrial, sharingTable } from '../apps/studio/mic-sharing.mjs';
import { createDom } from './canvas-dom-shim.mjs';

function close(actual,expected,label){
  assert.ok(Number.isFinite(actual) && Math.abs(actual-expected)<1e-7,
    `${label}: expected ${expected}, got ${actual}`);
}

test('Six consecutive 10 ms blocks report linear RMS on both sides of sharing',()=>{
  const blocks = micSharingTrial();
  assert.deepEqual(blocks.map(block=>block.id),['solo','overlap','quiet','pause','muted','reopen']);
  // The 0.6 source is hard-muted before the sharing stage, including its input meter.
  const inputs = [[0.2,0],[0.2,0.2],[0.4,0.02],[0,0],[0,0.08],[0.03,0.035]];
  for (const [i,block] of blocks.entries()){
    assert.deepEqual(Object.keys(block).sort(),['after','before','id']);
    for (const pair of [block.before,block.after]){
      assert.ok(Array.isArray(pair));
      assert.equal(pair.length,2);
      assert.ok(pair.every(value=>Number.isFinite(value) && value>=0));
    }
    for (const mic of [0,1]){
      const expected = inputs[i][mic];
      if (expected===0){
        assert.equal(block.before[mic],0,block.id);
        assert.equal(block.after[mic],0,block.id);
      } else {
        close(block.before[mic],expected,`${block.id} input ${mic+1}`);
      }
    }
  }
  close(blocks[0].after[0],0.2,'solo at unity');
  close(blocks[4].after[1],0.08,'muted mic cannot attenuate its partner');
});

test('Equal talkers split power, the quiet voice keeps a quarter gain, and only mic two retains history',()=>{
  const [,overlap,quiet,,,reopen] = micSharingTrial();
  close(overlap.after[0],0.1414213562373095,'overlap mic 1');
  close(overlap.after[1],0.1414213562373095,'overlap mic 2');
  close(quiet.after[0],0.3872983346207417,'loud voice at 15/16 power');
  close(quiet.after[1],0.005,'quiet voice at 1/16 power');
  // Reopening sees 0.03 against the surviving 0.04 envelope: a 3:4:5 triangle.
  close(reopen.after[0],0.018,'mic 1 starts fresh');
  close(reopen.after[1],0.028,'mic 2 keeps its own release');
  for (const {id,before,after} of [overlap,quiet,reopen]){
    const a = after[0]/before[0];
    const b = after[1]/before[1];
    close(a*a+b*b,1,`${id} squared gains`);
  }
});

test('Each trial starts clean and owns its block and meter snapshots',()=>{
  const first = micSharingTrial();
  const snapshot = structuredClone(first);
  const second = micSharingTrial();
  assert.deepEqual(first,snapshot);
  assert.deepEqual(second,snapshot);
  assert.notEqual(first,second);
  for (const [i,block] of first.entries()){
    assert.notEqual(block,second[i]);
    assert.notEqual(block.before,second[i].before);
    assert.notEqual(block.after,second[i].after);
  }
});

test('Both languages show silence and dB changes computed before rounding',t=>{
  const {body,uninstall}=createDom();
  t.after(uninstall);
  const blocks=micSharingTrial();
  for (const lang of ['zh','en']) {
    body.innerHTML=sharingTable(blocks,lang);
    const rows=body.querySelectorAll('tbody tr');
    assert.deepEqual(Array.from(rows,row=>row.getAttribute('data-mic-block')),blocks.map(block=>block.id));
    const row=id=>body.querySelector(`tr[data-mic-block="${id}"]`);
    const cells=id=>Array.from(row(id).querySelectorAll('td'),cell=>cell.textContent.trim());
    assert.equal(row('overlap').querySelector('th').textContent,lang==='zh'?'同时讲话':'Overlap');
    assert.deepEqual(cells('solo'),['−14.0 → −14.0 (0.0)','−∞ → −∞']);
    assert.deepEqual(cells('overlap'),['−14.0 → −17.0 (−3.0)','−14.0 → −17.0 (−3.0)']);
    assert.deepEqual(cells('quiet'),['−8.0 → −8.2 (−0.3)','−34.0 → −46.0 (−12.0)']);
    assert.deepEqual(cells('pause'),['−∞ → −∞','−∞ → −∞']);
    assert.deepEqual(cells('muted'),['−∞ → −∞','−21.9 → −21.9 (0.0)']);
    assert.deepEqual(cells('reopen'),['−30.5 → −34.9 (−4.4)','−29.1 → −31.1 (−1.9)']);
  }
});
