// SPDX-License-Identifier: AGPL-3.0-only
import test from 'node:test';
import assert from 'node:assert/strict';
import { beginVisual, restoreVisual } from '../apps/studio/canvas-journal.mjs';
import { hitWire, marqueeHits, selectMarquee, toggleItem } from '../apps/studio/canvas-marquee.mjs';
import { findFreeSlot } from '../third_party/litegraph/slots.js';

test('partial cards, enclosed frames, reroute points and additive or subtractive rectangles',()=>{
  const frame={x:5,y:5,w:8,h:8}, knot={};
  const graph=marqueeHits(new Map([['a',{x:11,y:11,w:20,h:20}]]),new Map([[frame,1]]),
    g=>g,()=>[{el:knot,pos:[4,5]}]);
  const select=(w,mods={})=>selectMarquee(graph,[0,0,w,w],['b',knot],mods).ids;
  assert.deepEqual(select(12),['a',knot]);
  assert.deepEqual(select(14),['a',frame,knot]);
  assert.deepEqual(select(14,{shiftKey:true}),['b',knot,'a',frame]);
  assert.deepEqual(select(14,{altKey:true}),['b']);
  assert.deepEqual(toggleItem([knot,'a'],knot,{ctrlKey:true}),['a']);
});

test('cable marquee checks the curve and skips non-intersecting bounds',()=>{
  let samples=0;
  const path={
    getBBox:()=>({x:0,y:0,width:100,height:100}),
    getTotalLength:()=>Math.SQRT2*100,
    getPointAtLength:t=>{ samples++;return {x:t/Math.SQRT2,y:t/Math.SQRT2}; }
  };
  const hit=(x,y)=>hitWire(path,{x,y,width:3,height:3});
  assert.equal(hit(120,0),false);
  assert.equal(samples,0);
  assert.equal(hit(0,50),false);
  assert.equal(hit(50,50),true);
});

test('free slot lookup skips connected and excluded types and returns the first compatible input',()=>{
  const slots=[{type:'audio',taken:true},{type:'control'},{type:'audio'}];
  const connected=slot=>slot.taken;
  const options={typesNotAccepted:['control']};
  assert.equal(findFreeSlot(slots,connected,options),2);
  assert.equal(findFreeSlot(slots,connected,{...options,returnObj:true}),slots[2]);
  slots[2].taken=true;
  assert.equal(findFreeSlot(slots,connected,options),-1);
});

test('a visual history step is reversible, keeps unrelated edits and does not retain mutable state',()=>{
  const groups=new Map([[1,{ids:['a']}]]), names=new Map([['a','A']]);
  const end=beginVisual({},[groups,names],['a']);
  groups.get(1).ids.push('b');
  names.delete('a');
  let from,to;
  end((layout,before,after)=>{ from=before;to=after; });
  names.set('c','C');
  restoreVisual(from);
  assert.deepEqual(groups.get(1).ids,['a']);
  assert.equal(names.get('a'),'A');
  groups.get(1).ids.length=0;
  restoreVisual(to);
  assert.equal(names.has('a'),false);
  assert.deepEqual(groups.get(1).ids,['a','b']);
  restoreVisual(from);
  assert.deepEqual(groups.get(1).ids,['a']);
  assert.equal(names.get('c'),'C');
  beginVisual({},[groups,names])(()=>assert.fail('unchanged edit'));
});
