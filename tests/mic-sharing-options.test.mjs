// SPDX-License-Identifier: AGPL-3.0-only
// Independent analytic oracle for the 27 option combinations; not derived from the module loop.
import test from 'node:test';
import assert from 'node:assert/strict';
import { micSharingTrial } from '../apps/studio/mic-sharing.mjs';
const FLOORS=[0,.25,.5], RETAINS=[0,.5,.875], TRIMS=[-12,0,6];
const IDS=['solo','overlap','quiet','pause','muted','reopen'], TOL=1e-9;
const near=(a,e)=>Number.isFinite(a)&&Math.abs(a-e)<TOL;

// Closed forms: overlap feeds 0.2t; quiet holds max(.02,.2R)t; the muted block
// resets mic 1 and holds max(.08,cR^2)t; reopen pairs a fresh 0.03 with
// max(.035,hR)t. With both lines live, power share is clamped to [F^2,1-F^2].
function oracle(floor,retain,trim){
  const t=10**(trim/20), f2=floor*floor, c=Math.max(.02,.2*retain);
  const h=Math.max(.08,c*retain*retain), r=Math.max(.035,h*retain);
  const before=[[.2,0],[.2,.2*t],[.4,.02*t],[0,0],[0,.08*t],[.03,.035*t]];
  const det=[[.2,0],[.2,.2*t],[.4,c*t],[.4*retain,c*t*retain],[0,h*t],[.03,r*t]];
  return before.map((pair,i)=>{
    const [x,y]=det[i];
    if (!(x>0&&y>0)) return {id:IDS[i],before:pair,after:[...pair]};
    const s=Math.min(1-f2,Math.max(f2,x*x/(x*x+y*y)));
    return {id:IDS[i],before:pair,after:[pair[0]*Math.sqrt(s),pair[1]*Math.sqrt(1-s)]};
  });
}

test('All 27 option combinations match independent closed-form expectations',()=>{
  for (const floor of FLOORS) for (const retain of RETAINS) for (const trim of TRIMS){
    const tag=`floor=${floor} retain=${retain} trim=${trim}`;
    const rows=micSharingTrial({floor,retain,trim}), want=oracle(floor,retain,trim);
    assert.deepEqual(rows.map(row=>row.id),IDS,tag);
    for (const [i,row] of rows.entries()){
      assert.deepEqual(Object.keys(row).sort(),['after','before','id'],tag);
      for (const field of ['before','after']) for (const mic of [0,1]){
        const actual=row[field][mic], expect=want[i][field][mic];
        assert.ok(near(actual,expect),`${tag} ${IDS[i]} ${field}[${mic}]: want ${expect}, got ${actual}`);
      }
    }
    for (const i of [1,2,5]){ // both talkers live: squared linear gains sum to one
      const a=rows[i].after[0]/rows[i].before[0], b=rows[i].after[1]/rows[i].before[1];
      assert.ok(near(a*a+b*b,1),`${tag} ${IDS[i]} squared gains ${a*a+b*b}`);
      assert.ok(a>=floor-TOL&&b>=floor-TOL,`${tag} ${IDS[i]} gain below floor ${floor}`);
    }
    // Hard mute clears one side without touching its partner; mic 1 restarts fresh.
    assert.equal(rows[4].before[0],0,tag); assert.equal(rows[4].after[0],0,tag);
    assert.ok(near(rows[4].after[1]/rows[4].before[1],1),`${tag} muted block damped partner`);
    assert.ok(near(rows[5].before[0],.03,tag)&&rows[5].after[0]/rows[5].before[0]>=floor-TOL,tag);
  }
});

test('Defaults match the original trial and each field defaults independently',()=>{
  const base=micSharingTrial();
  for (const options of [{}, {floor:.25}, {retain:.5}, {trim:0}, {floor:.25,retain:.5,trim:0}])
    assert.deepEqual(micSharingTrial(options),base,JSON.stringify(options));
  const [,overlap,quiet,,muted,reopen]=base;
  assert.ok(near(overlap.after[0],.2/Math.SQRT2)&&near(overlap.after[1],.2/Math.SQRT2));
  assert.ok(near(quiet.after[0],.4*Math.sqrt(15/16))&&near(quiet.after[1],.02/4));
  assert.ok(near(muted.after[1],.08)&&near(reopen.after[0],.018)&&near(reopen.after[1],.028));
});

test('Extreme floor, retention and trim change only their own stage',()=>{
  const t6=10**(6/20), hard=micSharingTrial({floor:.5,retain:.5,trim:6})[1]; // reserve binds
  assert.ok(near(hard.before[1],.2*t6)&&near(hard.after[0],.2*.5)&&near(hard.after[1],.2*t6*Math.sqrt(3/4)));
  const tm=10**(-12/20), open=micSharingTrial({floor:0,retain:.5,trim:-12})[1]; // no reserve
  assert.ok(near(open.after[0],.2*Math.sqrt(1/(1+tm*tm)))&&near(open.after[1],.2*tm*tm/Math.sqrt(1+tm*tm)));
  const fresh=micSharingTrial({retain:0})[5]; // history gone: 0.03:0.035 = 6:7:sqrt(85)
  assert.ok(near(fresh.after[0],.03*6/Math.sqrt(85))&&near(fresh.after[1],.035*7/Math.sqrt(85)));
  const long=micSharingTrial({retain:.875})[5]; // held 2401/20480 pins mic 1 at the 0.25 floor
  assert.ok(near(long.before[1],.035)&&near(long.after[0],.03*.25)&&near(long.after[1],.035*Math.sqrt(15/16)));
});

test('Rejected option values throw before producing rows',()=>{
  const bad=[null,[],{gain:1},{floor:-0.25},{floor:0.1},{floor:0.3},{floor:1},{floor:'0.25'},{floor:NaN},
    {retain:-0.5},{retain:0.25},{retain:0.9},{retain:1},{retain:'0.5'},
    {trim:-6},{trim:3},{trim:12},{trim:'0'},{trim:Infinity}];
  for (const options of bad)
    assert.throws(()=>micSharingTrial(options),RangeError,`should reject ${JSON.stringify(options)}`);
});

test('Calls own their detector history and block snapshots',()=>{
  const a=micSharingTrial({floor:.5,retain:.875,trim:6}), snapshot=structuredClone(a);
  const b=micSharingTrial({floor:0,retain:0,trim:-12});
  const c=micSharingTrial({floor:.5,retain:.875,trim:6});
  assert.deepEqual(a,snapshot); assert.deepEqual(c,snapshot);
  assert.deepEqual(b,micSharingTrial({floor:0,retain:0,trim:-12}));
  assert.notEqual(a,c);
  for (const [i,row] of a.entries()){
    assert.notEqual(row,c[i]); assert.notEqual(row.before,c[i].before); assert.notEqual(row.after,c[i].after);
  }
});
