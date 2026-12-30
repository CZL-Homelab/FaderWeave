// SPDX-License-Identifier: AGPL-3.0-only
// Synthetic world rectangles only. The pinned solver is the differential
// reference for unobstructed spacing, not for Studio's edge tie breaks.
import assert from 'node:assert/strict';
import test from 'node:test';
import { smartSnap, startSmartSnap, startGuideDrag } from '../apps/studio/canvas-guides.mjs';
import { buildSnapIndex, snapMove, thresholdAt } from '../third_party/comfyui/snapSolver.js';

const box=(x,y=20,w=80,h=60)=>({x,y,w,h});
const visual=({x,y,w,h})=>({x,y,width:w,height:h,titleHeight:0});
const swap=({x,y,w,h})=>box(y,x,h,w);
const gaps=result=>result.guides.filter(g=>g.kind==='gap');
const row=[box(120),box(240,20,110)];

test('equal gaps use facing edges on both axes, including a half-pixel center',()=>{
  for (const flip of [false,true]) {
    const orient=b=>flip?swap(b):b;
    const out=smartSnap(orient(box(201,32,83,36)),[box(80),box(320)].map(orient),1);
    assert.equal(flip?out.dy:out.dx,-2.5);
    assert.deepEqual(gaps(out),[[160,198.5],[281.5,320]].map(([from,to])=>
      ({kind:'gap',axis:flip?'y':'x',from,to,cross:50})));
    for (const [x,w,dx] of [[44,40,-4],[386,70,4]]) {
      const result=smartSnap(orient(box(x,30,w,44)),row.map(orient),1);
      assert.equal(flip?result.dy:result.dx,dx);
      assert.deepEqual(gaps(result).map(g=>g.to-g.from),[40,40]);
    }
  }
});

test('spacing outranks a closer edge and retains the original alignment on the other axis',()=>{
  const result=smartSnap(box(395,23),[...row,box(395,210)],1);
  assert.deepEqual([result.dx,result.dy],[-5,-3]);
  assert.deepEqual(gaps(result).map(g=>g.cross),[50,50]);
  assert.deepEqual(result.guides.filter(g=>g.axis==='y'),[{axis:'y',at:20,from:120,to:470}]);
});

test('unobstructed drag traces agree with the pinned solver through capture, hold and release',()=>{
  for (const orient of [b=>b,swap]) {
    const targets=[box(80),box(320)].map(orient);
    const index=buildSnapIndex(targets.map(visual),{spacing:true,edges:false,wires:false,gap:0});
    const {snap}=startSmartSnap(targets);
    let attachment={};
    for (const zoom of [0.5,1,1.25,2,4]) {
      for (const distance of [7,6,9,11,11.25,-5,-10,-12]) {
        const rect=orient(box(200+distance/zoom,20));
        const reference=snapMove(index,visual(rect),{attachment,threshold:thresholdAt(zoom,6)});
        attachment=reference.attachment;
        const actual=snap(rect,zoom);
        assert.deepEqual([actual.dx,actual.dy],[reference.box.x-rect.x,reference.box.y-rect.y]);
        assert.deepEqual(gaps(actual),reference.guides);
      }
    }
  }
});

test('two simultaneous measurements span the final snapped selection and no stale lane survives',()=>{
  const around=[box(20,180),box(340,180),box(180,20),box(180,340)];
  const both=smartSnap(box(183,177),around,1);
  assert.deepEqual([both.dx,both.dy],[-3,3]);
  assert.deepEqual(gaps(both).map(g=>[g.axis,g.to-g.from,g.cross]),
    [['x',80,210],['x',80,210],['y',100,220],['y',100,220]]);
  // Edge alignment on Y takes this proposed repeat just outside the row.
  const moved=smartSnap(box(386,78),row,1);
  assert.deepEqual([moved.dx,moved.dy,gaps(moved)],[0,2,[]]);
});

test('a grid override, invalid input or the end of a gesture releases the held distance',()=>{
  const {snap}=startSmartSnap(row);
  assert.equal(snap(box(384),1).dx,6);
  assert.equal(snap(box(395),2).dx,-5);
  assert.equal(snap(box(396),2).dx,0);
  assert.equal(snap(box(390),1).dx,0);
  assert.equal(snap(box(380),1).dx,10);
  assert.deepEqual(snap(box(380),1,true),{dx:0,dy:0,guides:[]});
  assert.deepEqual(gaps(snap(box(380),1)),[]);
  assert.equal(snap(box(385),1).dx,5);
  assert.deepEqual(snap(box(NaN),1),{dx:0,dy:0,guides:[]});
  assert.equal(snap(box(380),1).dx,0);
  assert.equal(snap(box(385),1).dx,5);
  assert.equal(startSmartSnap(row).snap(box(380),1).dx,0);
});

test('positive space and cross-axis overlap are required, including on repeated gaps',()=>{
  for (const [targets,rect] of [
    [[box(120),box(200)],box(281)],
    [[box(120),box(190)],box(261)],
    [row,box(200,20,40)],
    [row,box(389,81)],
    [[row[0],box(240,100,110)],box(389,100)],
    [[...row,box(362,26,12,42)],box(389)],
    [[...row,{...box(362,26,12,42),frame:true,pinned:true}],box(389)],
    [[...row,{...box(190,20,70,60),frame:true,pinned:true}],box(389)],
    [[...row,box(390)],box(389)],
  ]) assert.deepEqual(gaps(smartSnap(rect,targets,1)),[],JSON.stringify({targets,rect}));
  const surround={...box(50,0,550,150),frame:true};
  assert.equal(gaps(smartSnap(box(389),[...row,surround],1)).length,2);
});

test('dragging a mixed selection uses one frozen union, with pinned items and stationary frames as targets',()=>{
  const a=box(500), channel=box(620,25,100,48), pin=Object.freeze({...row[0],pinned:true});
  const fixed=Object.freeze({...row[1],pinned:true});
  const group=box(485,10,140,95), child=box(490,15,110,70);
  const cards=new Map([['a',a],['@c',channel],['pin',pin]]);
  const frame={group}, carry={primary:[frame],moved:[frame,{id:'@c'},{group:child},{pos:[730,66]}]};
  const scene=startGuideDrag(cards,[fixed,group,child],g=>g,['a'],carry);
  const move=scene();
  assert.deepEqual(move.rect,box(485,10,245,95));
  assert.equal(move.snap({...move.rect,x:393},1).dx,-3);
  a.x=900;
  group.x=850;
  assert.equal(scene(),move);
  const only=scene(true);
  assert.deepEqual(only.rect,box(485,10,140,95));
  assert.equal(only.snap({...only.rect,x:399},1).dx,0);
  assert.deepEqual(scene().rect,move.rect);
  assert.deepEqual(pin,{...row[0],pinned:true});
  assert.deepEqual(fixed,{...row[1],pinned:true});
});

test('a bounded dense board still measures both gaps, and an empty movable set has no drag',()=>{
  const cards=new Map(Array.from({length:253},(_,i)=>[i,box(1000+(i%16)*110,1000+Math.floor(i/16)*100)]));
  cards.set('first',row[0]).set('last',row[1]).set('drag',box(460));
  const scene=startGuideDrag(cards,[],null,['drag'])();
  assert.equal(gaps(scene.snap(box(394),1)).length,2);
  assert.equal(startGuideDrag(cards,[],null,[])(),undefined);
});
