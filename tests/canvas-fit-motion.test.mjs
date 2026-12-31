// SPDX-License-Identifier: AGPL-3.0-only
import assert from 'node:assert/strict';
import { getEventListeners } from 'node:events';
import test from 'node:test';
import { canvasCamera } from '../apps/studio/canvas-camera.mjs';
import { createBounds, DragAndScale } from '../third_party/litegraph/navigation.js';

const close=(a,b)=>assert.ok(Math.abs(a-b)<1e-8,a+' vs '+b);
const pair=(a,b)=>{ close(a[0],b[0]);close(a[1],b[1]); };
const element={getBoundingClientRect:()=>({width:1600,height:900,x:0,y:0})};

test('framing uses padded item bounds, minimum dimensions and the unobscured CSS viewport',()=>{
  assert.equal(createBounds([]),null);
  assert.equal(createBounds([{boundingRect:[0,0,NaN,4]}]),null);
  const box=createBounds([{boundingRect:[-100,100,250,200]},{boundingRect:[300,90,100,80]}]);
  assert.deepEqual(box,[-110,80,520,230]);
  const ds=new DragAndScale(element);
  const saved=ds.offset;
  ds.fitToBounds(box,{viewport:[400,30,600,700]});
  assert.equal(saved,ds.offset);
  close(ds.scale,.75*600/520);
  pair(ds.convertOffsetToCanvas([150,195]),[700,380]);
  ds.fitToBounds([0,0,80,75]);
  close(ds.scale,2.25);
  ds.max_scale=1.2;
  ds.fitToBounds([0,0,80,75]);
  close(ds.scale,1.2);
  ds.fitToBounds(box,{zoom:0});
  close(ds.scale,1.2);
  pair(ds.convertOffsetToCanvas([150,195]),[800,450]);
  ds.fitToBounds([0,0,40,40],{viewport:[0,0,0,500]});
  pair(ds.convertOffsetToCanvas([150,195]),[800,450]);
});

test('350 ms framing eases the world center quadratically and scale geometrically',t=>{
  t.mock.method(performance,'now',()=>100);
  const ds=new DragAndScale(element);
  const target=[1000,2000,300,300],options={zoom:1,viewport:[50,25,1200,1200]};
  let paints=0;
  assert.throws(()=>ds.animateToBounds(target,()=>{},{duration:0}),RangeError);
  ds.animateToBounds(target,()=>paints++,options);
  for (const [elapsed,fraction] of [[87.5,.125],[175,.5],[262.5,.875],[350,1]]) {
    ds.advanceAnimation(100+elapsed);
    close(ds.scale,4**fraction);
    pair(ds.convertCanvasToOffset([650,625]),[650+500*fraction,625+1525*fraction]);
  }
  ds.advanceAnimation(9999);
  assert.equal(paints,4);
  assert.equal(ds.animating,false);
  const instant=new DragAndScale(element);
  instant.fitToBounds(target,options);
  assert.equal(ds.scale,instant.scale);
  assert.deepEqual(ds.offset,instant.offset);
});

test('an external change or newer fit takes the camera away from an animation',t=>{
  t.mock.method(performance,'now',()=>0);
  for (const interrupt of [
    ds=>ds.offset[1]++,ds=>ds.offset=[10,20],ds=>ds.changeScale(2,[250,100]),ds=>ds.stopAnimation(),
    ds=>ds.fitToBounds([25,50,100,100]),
    ds=>ds.animateToBounds([0,0,1,1],assert.fail,{viewport:[20,0,500,0]})
  ]) {
    const ds=new DragAndScale(element);
    ds.animateToBounds([400,800,40,120],assert.fail);
    interrupt(ds);
    const offset=[...ds.offset],scale=ds.scale;
    ds.advanceAnimation(500);
    assert.equal(ds.animating,false);
    assert.deepEqual(ds.offset,offset);
    assert.equal(ds.scale,scale);
  }
});

// Quantize native scrolling separately from the projection, as at 125% DPI.
function fixture(t) {
  const doc=new EventTarget(),win=new EventTarget(),reduced={matches:false};
  doc.defaultView=win;
  win.matchMedia=()=>reduced;
  const viewport={...element,isConnected:true,ownerDocument:doc,offsetWidth:966,offsetHeight:440,
    scrollLeft:0,scrollTop:0,scrollTo(x,y){this.scrollLeft=Math.round(x*1.25)/1.25;this.scrollTop=Math.round(y*1.25)/1.25;}};
  const board={style:{},parentElement:{style:{}}},state={},paints=[];
  const camera=canvasCamera({board,viewport,state,navigation:{mode:'drag'},changed:s=>paints.push(s)});
  camera.present(1764,740,.5,true);
  const frames=new Map();
  let id=0,clock=0;
  t.mock.method(performance,'now',()=>clock);
  globalThis.requestAnimationFrame=fn=>{ frames.set(++id,fn);return id; };
  globalThis.cancelAnimationFrame=id=>frames.delete(id);
  t.after(()=>{
    camera.dispose();
    delete globalThis.requestAnimationFrame;
    delete globalThis.cancelAnimationFrame;
  });
  function advance(ms) {
    clock+=ms;
    assert.ok(frames.size<=1);
    for (const [key,fn] of [...frames]) { frames.delete(key);fn(clock); }
  }
  const pose=()=>[state.camera.tx-viewport.scrollLeft,state.camera.ty-viewport.scrollTop,state.camera.scale];
  function idle() {
    assert.equal(frames.size,0);
    for (const event of ['visibilitychange','pointerdown','wheel','keydown']) assert.equal(getEventListeners(doc,event).length,0);
    assert.equal(getEventListeners(win,'blur').length,0);
  }
  return {camera,state,viewport,doc,win,reduced,paints,pose,advance,idle};
}

test('the host cancels on takeover, native scroll, resize, hidden, disconnect and disposal',t=>{
  const f=fixture(t),{camera,viewport,doc,win,pose,advance,idle}=f;
  const key=new Event('keydown');
  key.key='Escape';
  for (const interrupt of [
    ()=>doc.dispatchEvent(new Event('pointerdown')),()=>win.dispatchEvent(new Event('blur')),
    ()=>doc.dispatchEvent(key),()=>doc.dispatchEvent(new Event('wheel')),
    ()=>camera.panBy(22.25,-10.5),()=>camera.zoom(.75),()=>camera.present(1764,740,.5,true),
    ()=>camera.grow(1840,750),()=>viewport.scrollLeft+=.8,()=>viewport.offsetWidth++,()=>f.state.camera.tx++,
    ()=>{doc.hidden=true;doc.dispatchEvent(new Event('visibilitychange'));},
    ()=>{viewport.isConnected=false;},()=>camera.dispose()
  ]) {
    camera.fit([1300,420,120,110]);
    advance(50);
    interrupt();
    const before=pose(),count=f.paints.length;
    advance(500);
    assert.deepEqual(pose(),before);
    assert.equal(f.paints.length,count);
    idle();
    doc.hidden=false;
    viewport.isConnected=true;
  }
});

test('reduced motion, replacement and recovery converge without a residual frame or drift',t=>{
  const {camera,doc,reduced,paints,pose,advance,idle}=fixture(t);
  const box=[1280,410,100,100];
  doc.hidden=true;
  camera.fit(box);
  idle();
  assert.equal(paints.length,0);
  doc.hidden=false;
  reduced.matches=true;
  camera.fit(box);
  idle();
  assert.equal(paints.length,1);
  const [x,y,s]=pose();
  pair([x+s*1330,y+s*460],[483,220]);
  camera.panBy(1600.5,600.25);
  pair(pose(),[x+1600.5,y+600.25]);
  camera.panBy(-1600.5,-600.25);
  pair(pose(),[x,y]);
  reduced.matches=false;
  camera.fit([10,20,500,600]);
  advance(50);
  camera.fit(box);
  advance(175);
  advance(175);
  idle();
  assert.deepEqual(pose(),[x,y,s]);
  camera.fit([0,0,300,300]);
  reduced.matches=true;
  advance(10);
  idle();
  pair(pose(),[483-s*150,220-s*150]);
});
