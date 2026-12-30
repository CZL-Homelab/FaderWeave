// SPDX-License-Identifier: AGPL-3.0-only
// Combined A/B regression: equal-gap guides (A) under the selection toolbar
// (B). Synthetic geometry and events only; no browser, audio or hardware.
import assert from 'node:assert/strict';
import test from 'node:test';
import { canvasFrames, canvasLayout } from '../apps/studio/canvas-frames.mjs';
import { canvasHistory } from '../apps/studio/canvas-history.mjs';

const box=(x,y=20,w=212,h=60)=>({x,y,w,h});

// The same simulated world as the equal-gap suite, extended with the per
// element listener lists, history journal and toolbar projection the merged
// canvasFrames now owns.
function mount(t,{x=584,group=false,zoom=1,enabled=true,width=1200}={}) {
  const noOp=()=>{}, history=canvasHistory(), past=[], future=[], log=[];
  let pending,frames;
  const rect=()=>({left:0,top:0,right:width,bottom:600,width:width*zoom,height:600*zoom});
  function element() {
    const listeners={};
    return {
      style:{setProperty:noOp,removeProperty:noOp,getPropertyValue:()=>'60px'},dataset:{},childNodes:[],
      classList:{toggle:noOp,add:noOp,contains:()=>false},setAttribute:noOp,toggleAttribute:noOp,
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
      addEventListener(type,fn){(listeners[type]??=[]).push(fn);},
      dispatch(type,event){for (const fn of [...(listeners[type]??[])]) fn(event);}
    };
  }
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
  const host=element();
  const viewport=Object.assign(element(),{parentElement:host,ownerDocument:doc,clientWidth:1200,clientHeight:600});
  const cards=[80,332,x+(group?20:0)].map((left,i)=>Object.assign(element(),{
    offsetLeft:left,offsetTop:group && i===2?40:20,offsetWidth:212,offsetHeight:60,
    dataset:{fxKey:'rack/n'+i,collapsed:'true',pinned:String(i===0)}
  }));
  const board=Object.assign(element(),{offsetWidth:width,offsetHeight:600,
    querySelectorAll:selector=>selector.startsWith('section')?cards:[]});
  const layout=canvasLayout();
  if (group) layout.groups.set(1,{id:1,ids:['rack/n2'],...box(x,20,252,100)});
  frames=canvasFrames({board,viewport,zh:false,layout,navigation:{guides:enabled},editable:()=>true,
    action:(...args)=>log.push(args),channelHandles:()=>[],channelPositions:new Map(),
    visual:{bends:new Map()},reroutes:()=>[],focus:noOp,change:noOp,
    recordLayout:(l,before,after)=>{const entry={};history.markLayout(entry,l,before,after);past.push(entry);}});
  frames.refresh();
  const target=group?element():cards[2];
  target.closest=s=>group ? s==='.fx-frame-head'?target:s==='.fx-frame'?{dataset:{frameId:'1'}}:null
    : s==='.fx-title' || s.startsWith('section')?target:null;
  const layer=board.childNodes.find(el=>el.className==='fx-guides');
  const root=host.childNodes.find(el=>el.className==='fx-toolbox');
  Object.assign(root,{offsetWidth:300,offsetHeight:36});
  const row=root.childNodes.find(el=>el.className==='fx-toolbox-row');
  const tool=k=>row.childNodes.find(b=>b.dataset.selectionAction===k);
  const travel=(from,to)=>history.travelLayout(from,to,true,(_,rows)=>{
    if (!rows.changes) frames.refresh(rows);
  });
  function send(type,dx=0,mods={}) {
    viewport.dispatch(type,{target,clientX:600+dx*zoom,clientY:200,pointerId:1,button:0,
      preventDefault:noOp,stopImmediatePropagation:noOp,...mods});
    if (pending) { const draw=pending;pending=null;draw(); }
  }
  const key=(k,mods={})=>viewport.dispatch('keydown',{key:k,target,
    preventDefault:noOp,stopImmediatePropagation:noOp,...mods});
  return {frames,layout,log,past,future,undo:()=>travel(past,future),redo:()=>travel(future,past),
    send,key,layer,root,row,tool,
    x:()=>frames.positions(['rack/n2'])[0].x,
    labels:()=>layer.childNodes.filter(el=>el.className==='fx-guide fx-gap').map(el=>el.childNodes[0].textContent)};
}

test('equal-gap snapping runs while the toolbar projects a mixed selection and returns after the drag',t=>{
  const view=mount(t,{zoom:2});
  view.frames.select(['rack/n0','rack/n2']);
  assert.equal(view.root.hidden,false);
  assert.equal(view.row.childNodes.find(el=>el.className==='fx-toolbox-count').textContent,'2');
  view.send('pointerdown');
  assert.equal(view.frames.busy(),true);
  assert.equal(view.root.hidden,true); // The drag retires the toolbar.
  view.send('pointermove',3);
  assert.equal(view.x(),584);
  assert.deepEqual(view.labels(),['40','40']);
  view.send('pointerup',3);
  assert.equal(view.x(),584);
  assert.equal(view.layer.hidden,true);
  assert.equal(view.root.hidden,false); // The toolbar returns with the selection.
  assert.equal(view.past.length,0); // A snapped no-op still writes no history.
});

test('cancel keeps the projected selection and a committed grid move undoes reversibly',t=>{
  const view=mount(t,{zoom:2});
  view.frames.select(['rack/n0','rack/n2']);
  view.send('pointerdown');
  view.send('pointermove',3);
  assert.equal(view.x(),584);
  view.key('Escape');
  assert.equal(view.x(),584);
  assert.equal(view.frames.busy(),false);
  assert.equal(view.past.length,0);
  assert.equal(view.root.hidden,false); // Cancel leaves the selection projected.
  view.send('pointerdown');
  view.send('pointermove',8,{shiftKey:true});
  assert.equal(view.x(),592);
  view.send('pointerup',8,{shiftKey:true});
  assert.equal(view.past.length,1);
  assert.equal(view.undo(),true);
  assert.equal(view.x(),584);
  assert.equal(view.redo(),true);
  assert.equal(view.x(),592);
  assert.equal(view.root.hidden,false);
});

test('Shift holds the 16px grid with the toolbar projected and releases cleanly',t=>{
  const view=mount(t,{zoom:2});
  view.frames.select(['rack/n0','rack/n2']);
  view.send('pointerdown');
  assert.equal(view.root.hidden,true);
  view.send('pointermove',3);
  assert.equal(view.x(),584);
  assert.deepEqual(view.labels(),['40','40']);
  view.send('pointermove',5,{shiftKey:true});
  assert.equal(view.x(),592);
  assert.equal(view.layer.hidden,true); // The grid override releases the gap.
  view.send('pointermove',5);
  assert.equal(view.x(),589);
  view.key('Escape');
  assert.equal(view.x(),584);
  assert.equal(view.past.length,0);
  assert.equal(view.root.hidden,false);
});

test('a pinned frame refuses drags under a projected selection and snaps again once released',t=>{
  const view=mount(t,{group:true});
  view.frames.select(['rack/n0','rack/n2']);
  assert.equal(view.root.hidden,false);
  const frame=view.layout.groups.get(1);
  frame.pinned=true;
  view.send('pointerdown');
  view.send('pointermove',40);
  assert.equal(view.frames.busy(),false);
  assert.equal(frame.x,584);
  assert.equal(view.x(),604);
  assert.equal(view.past.length,0);
  assert.equal(view.root.hidden,false); // The refused drag keeps the selection.
  frame.pinned=false;
  view.send('pointerdown');
  view.send('pointermove',32);
  assert.equal(view.x(),636);
  view.send('pointermove',4);
  assert.equal(view.labels().length,2);
  view.send('pointercancel');
  assert.equal(view.x(),604);
  assert.equal(frame.x,584);
  assert.equal(view.past.length,0);
  assert.equal(view.root.hidden,false);
});

test('composition, IME repeats and Alt+F10 cannot disturb a running equal-gap drag',t=>{
  const view=mount(t,{zoom:2});
  view.frames.select(['rack/n0','rack/n2']);
  view.send('pointerdown');
  view.send('pointermove',3);
  assert.equal(view.x(),584);
  assert.deepEqual(view.labels(),['40','40']);
  view.key('Control',{keyCode:229,isComposing:true});
  assert.equal(view.frames.busy(),true);
  assert.deepEqual(view.labels(),['40','40']);
  view.key('Escape',{isComposing:true});
  assert.equal(view.frames.busy(),true); // A composing Escape stays with the editor.
  view.key('F10',{altKey:true});
  assert.equal(view.frames.busy(),true); // The toolbar cannot open mid-drag.
  view.send('pointermove',5);
  assert.equal(view.x(),584);
  view.key('Escape');
  assert.equal(view.x(),584);
  assert.equal(view.frames.busy(),false);
  assert.equal(view.past.length,0);
  assert.equal(view.root.hidden,false);
});

test('toolbar commands reach the host through one action channel and dragging still snaps',t=>{
  const view=mount(t,{zoom:2});
  view.frames.select(['rack/n0','rack/n2']);
  assert.equal(view.tool('pin').title,'Pin positions'); // The pinned member is projected.
  view.tool('pin').onclick();
  assert.deepEqual(view.log,[['pin',['rack/n0','rack/n2']]]);
  assert.equal(view.root.hidden,false);
  view.send('pointerdown');
  view.send('pointermove',3);
  assert.equal(view.x(),584);
  assert.deepEqual(view.labels(),['40','40']);
  view.send('pointercancel');
  assert.equal(view.past.length,0);
});
