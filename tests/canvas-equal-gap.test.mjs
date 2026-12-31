// SPDX-License-Identifier: AGPL-3.0-only
// Synthetic world rectangles only. The pinned solver is the differential
// reference for unobstructed spacing, not for Studio's edge tie breaks.
import assert from 'node:assert/strict';
import test from 'node:test';
import { canvasFrames, canvasLayout } from '../apps/studio/canvas-frames.mjs';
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

// Exercise the real capture, guide layer and layout journal without a browser.
// Only the geometry and event surface used by canvasFrames are simulated.
function canvas(t,{x=584,group=false,zoom=1,enabled=true,width=1200,channel=false}={}) {
  const noOp=()=>{}, events={}, history=[];
  let pending,frames;
  const rect=()=>({left:0,top:0,right:width,bottom:600,width:width*zoom,height:600*zoom});
  function element() {
    return {
      style:{setProperty:noOp,removeProperty:noOp,getPropertyValue:()=>'60px'},dataset:{},childNodes:[],
      classList:{toggle:noOp,add:noOp,contains:()=>false},setAttribute:noOp,toggleAttribute:noOp,
      // Attribute and matching surface read by the selection toolbox.
      hasAttribute:()=>false,getAttribute:()=>null,removeAttribute:noOp,matches:()=>false,
      clientLeft:0,clientTop:0,isConnected:true,getClientRects:()=>[],offsetWidth:0,offsetHeight:0,
      getBoundingClientRect:rect,focus:noOp,remove:noOp,querySelector:()=>null,closest:()=>null,
      contains(el){return this.childNodes.includes(el);},
      append(...els){for (const el of els) this.childNodes.push(...(el.fragment?el.childNodes:[el]));},
      prepend(el){this.childNodes.unshift(el);},replaceChildren(){this.childNodes=[];},
      set innerHTML(html) {
        if (html.includes('data-align-menu')) {
          this.firstElementChild=element();
          this.lastElementChild={firstElementChild:element()};
        }
      },
      setPointerCapture(id){this.pointer=id;},hasPointerCapture(id){return id===this.pointer;},
      releasePointerCapture(){this.pointer=null;},
      addEventListener(type,fn){events[type]=fn;}
    };
  }
  // The toolbox reads viewport.ownerDocument, so the document stub carries
  // the visibility, focus and listener surface it touches.
  const doc=Object.assign({hidden:false,activeElement:null,addEventListener:noOp,
    defaultView:{addEventListener:noOp}},{createElement:element,
    createDocumentFragment:()=>({...element(),fragment:true})});
  const globals={
    document:doc,
    window:element(),requestAnimationFrame:fn=>{pending=fn;return 1;},cancelAnimationFrame:()=>{pending=null;}
  };
  const previous=Object.keys(globals).map(name=>[name,Object.getOwnPropertyDescriptor(globalThis,name)]);
  t.after(()=>{
    try { frames?.dispose(); }
    finally {
      for (const [name,old] of previous) {
        if (old) Object.defineProperty(globalThis,name,old);
        else delete globalThis[name];
      }
    }
  });
  Object.assign(globalThis,globals);
  const viewport=Object.assign(element(),{parentElement:element(),ownerDocument:doc,clientWidth:1200,clientHeight:600});
  const cards=[80,332,x+(group?20:0)].map((left,i)=>Object.assign(element(),{
    offsetLeft:left,offsetTop:group && i===2?40:20,offsetWidth:212,offsetHeight:60,
    dataset:{fxKey:'rack/n'+i,collapsed:'true',pinned:String(i===0)}
  }));
  const board=Object.assign(element(),{offsetWidth:width,offsetHeight:600,
    querySelectorAll:selector=>selector.startsWith('section')?cards:[]});
  const layout=canvasLayout();
  if (group) layout.groups.set(1,{id:1,ids:['rack/n2'],...box(x,20,252,100)});
  const channels=channel?[{id:'@in1',boundingRect:[836,20,212,60],width:212,height:60,el:element()}]:[];
  frames=canvasFrames({board,viewport,layout,navigation:{guides:enabled},editable:()=>true,
    channelHandles:()=>channels,channelPositions:new Map(),visual:{bends:new Map()},reroutes:()=>[],
    focus:noOp,change:noOp,recordLayout:(...args)=>history.push(args)});
  frames.refresh();
  if (!group) frames.select(['rack/n0','rack/n2']);
  const layer=board.childNodes.find(el=>el.className==='fx-guides');
  const target=group?element():cards[2];
  target.closest=s=>group ? s==='.fx-frame-head'?target:s==='.fx-frame'?{dataset:{frameId:'1'}}:null
    : s==='.fx-title' || s.startsWith('section')?target:null;
  function send(type,dx=0,mods={}) {
    events[type]({target,clientX:600+dx*zoom,clientY:200,pointerId:1,button:0,
      preventDefault:noOp,stopImmediatePropagation:noOp,...mods});
    if (pending) { const draw=pending;pending=null;draw(); }
  }
  return {frames,layout,history,send,layer,x:()=>frames.positions(['rack/n2'])[0].x,
    labels:()=>layer.childNodes.filter(el=>el.className==='fx-guide fx-gap').map(el=>el.childNodes[0])};
}

test('captured selection holds a pinned reference, draws fixed-size labels and releases on Shift',t=>{
  const view=canvas(t,{zoom:2});
  view.send('pointerdown');
  view.send('pointermove',3);
  assert.equal(view.x(),584);
  assert.deepEqual(view.labels().map(el=>[el.textContent,el.style.font]),[['40','5px var(--mono)'],['40','5px var(--mono)']]);
  view.send('pointermove',5);
  assert.equal(view.x(),584);
  view.send('pointermove',5,{shiftKey:true});
  assert.equal(view.x(),592);
  assert.equal(view.layer.hidden,true);
  view.send('pointermove',5);
  assert.equal(view.x(),589);
  view.send('keydown',0,{key:'Escape'});
  assert.equal(view.x(),584);
  assert.equal(view.history.length,0);
  assert.equal(view.layer.childNodes.length,0);
  assert.deepEqual(view.frames.positions(['rack/n0']),[{x:80,y:20}]);
});

test('returning a group to its automatic position creates no layout entry',t=>{
  const view=canvas(t,{group:true});
  view.send('pointerdown');
  view.send('pointermove',32);
  assert.equal(view.x(),636);
  view.send('pointermove',4);
  assert.equal(view.labels().length,2);
  view.send('pointerup',4);
  assert.equal(view.layout.groups.get(1).x,584);
  assert.equal(view.x(),604);
  assert.equal(view.layout.points.size,0);
  assert.equal(view.history.length,0);
  assert.equal(view.layer.hidden,true);
});

test('cancel, blur and capture loss restore the frame, a later snapped move commits once and is reversible',t=>{
  const view=canvas(t,{group:true,x:650});
  for (const type of ['pointercancel','blur','lostpointercapture']) {
    view.send('pointerdown');
    view.send('pointermove',-61);
    assert.equal(view.layout.groups.get(1).x,584);
    assert.equal(view.x(),604);
    assert.equal(view.labels().length,2);
    view.send(type);
    assert.equal(view.frames.busy(),false);
    assert.equal(view.layer.hidden,true);
    assert.equal(view.layout.groups.get(1).x,650);
    assert.equal(view.x(),670);
    assert.equal(view.history.length,0);
  }
  view.send('pointerdown');
  view.send('pointerup',-61);
  assert.equal(view.history.length,1);
  const [[layout,before,after]]=view.history;
  layout.restore(before);
  assert.equal(layout.groups.get(1).x,650);
  assert.equal(layout.points.size,0);
  layout.restore(after);
  assert.equal(layout.groups.get(1).x,584);
  assert.deepEqual(layout.points.get('rack/n2'),{x:604,y:40});
});

test('disabled guides leave pointer and channel movement alone',t=>{
  const view=canvas(t,{enabled:false});
  view.send('pointerdown');
  view.send('pointermove',5);
  assert.equal(view.x(),589);
  assert.equal(view.labels().length,0);
  assert.equal(view.frames.channelSnap('in1'),undefined);
  view.send('pointercancel');
  assert.equal(view.x(),584);
  assert.equal(view.history.length,0);
});

test('fractional pointer movement uses screen pixels before world-coordinate rounding',t=>{
  const view=canvas(t,{zoom:4});
  view.send('pointerdown');
  view.send('pointermove',1.5);
  assert.equal(view.x(),584);
  assert.equal(view.labels().length,2);
  view.send('pointermove',2.75);
  assert.equal(view.x(),584);
  view.send('pointermove',3);
  assert.equal(view.x(),587);
  view.send('pointermove',1.75);
  assert.equal(view.labels().length,0);
  view.send('pointercancel');
  assert.equal(view.history.length,0);
});

test('a clipped snap cannot show or retain an unreachable gap',t=>{
  const view=canvas(t,{width:792,x:500});
  view.send('pointerdown');
  view.send('pointermove',80);
  assert.equal(view.x(),580);
  assert.equal(view.layer.hidden,true);
  view.send('pointermove',75);
  assert.equal(view.x(),575);
  view.send('pointercancel');
  assert.equal(view.x(),500);
});

test('Ctrl drags the frame alone without storing automatic positions for stationary members',t=>{
  const view=canvas(t,{group:true});
  view.send('pointerdown');
  view.send('pointermove',30);
  assert.equal(view.x(),634);
  view.send('pointermove',5,{ctrlKey:true});
  assert.equal(view.labels().length,2);
  assert.equal(view.x(),604);
  view.send('pointerup',16,{ctrlKey:true});
  assert.equal(view.layout.groups.get(1).x,604); // The stationary child's left edge is a target.
  assert.equal(view.x(),604);
  assert.equal(view.layout.points.size,0);
  assert.equal(view.history.length,1);
});

test('the channel drag hook excludes itself and clears its measurement when bypassed',t=>{
  const view=canvas(t,{channel:true});
  const snap=view.frames.channelSnap('in1');
  const point=x=>box(x,20,212,60);
  assert.equal(snap(point(831),1).x,836);
  assert.equal(view.labels().length,2);
  assert.equal(snap(point(826),1).x,836);
  assert.equal(snap(point(826),1,true).x,826);
  assert.equal(view.layer.hidden,true);
  assert.equal(snap(point(826),1).x,826);
  assert.equal(view.history.length,0);
});

test('a pinned frame stays stationary and creates no drag session',t=>{
  const view=canvas(t,{group:true});
  const frame=view.layout.groups.get(1);
  frame.pinned=true;
  view.send('pointerdown');
  view.send('pointermove',40);
  assert.equal(view.frames.busy(),false);
  assert.equal(frame.x,584);
  assert.equal(view.x(),604);
  assert.equal(view.history.length,0);
});
