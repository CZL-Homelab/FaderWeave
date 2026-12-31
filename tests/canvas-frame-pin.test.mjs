// SPDX-License-Identifier: AGPL-3.0-only
import assert from 'node:assert/strict';
import test from 'node:test';
import { canvasFrames, canvasLayout } from '../apps/studio/canvas-frames.mjs';
import { canvasHistory } from '../apps/studio/canvas-history.mjs';
import { appearance } from '../apps/studio/canvas-wires.mjs';
import { studioMix } from '../packages/routes/studio.mjs';
import { mixSnapshot } from '../packages/routes/workflow.mjs';
import { createDom, fire } from './canvas-dom-shim.mjs';

const slot='fw.canvas.v1.pin-test';
const geometry=({x,y,w,h})=>[x,y,w,h];
const pressed=button=>button.getAttribute('aria-pressed');

test('only a literal true pins a local frame, old member lists and malformed fields stay usable',t=>{
  const dom=createDom();
  t.after(dom.uninstall);
  const groups=[undefined,false,1,'true','false',null,{},[],true].map((pinned,i)=>({
    id:i+1,ids:['rack/a'],pinned,muted:true,flags:{pin:true}
  }));
  localStorage.setItem(slot,JSON.stringify({groups}));
  const layout=canvasLayout('pin-test');
  assert.equal(layout.groups.size,groups.length);
  layout.save();
  const stored=JSON.parse(localStorage.getItem(slot));
  assert.deepEqual(stored.groups.filter(g=>g.pinned).map(g=>g.id),[9]);
  assert.ok(stored.groups.every(g=>!('muted' in g || 'flags' in g)));
  assert.equal(canvasLayout('pin-test').groups.get(9).pinned,true);
  assert.equal(canvasLayout('other').groups.size,0);
});

// Use the actual pointer handlers, card flags and visual history. Only the
// layout boxes, renderer remount and synthetic stopped mix live in the fixture.
function mount(t,zh=false) {
  const dom=createDom(),create=dom.doc.createElement;
  dom.doc.createElement=tag=>Object.assign(create(tag),{
    toggleAttribute(k,on) { if (on) this.setAttribute(k,''); else this.removeAttribute(k); },
    after(el) { this.parentElement.append(el); },select() {}
  });
  let frames,menu,locked=false;
  t.after(()=>{try { frames?.dispose(); } finally { dom.uninstall(); }});
  function add(parent,cls,tag='div',x=0,y=0,w=1000,h=640) {
    const el=dom.doc.createElement(tag);
    el.className=cls;
    Object.assign(el.style,{left:x+'px',top:y+'px',width:w+'px',height:h+'px'});
    parent.append(el);
    return el;
  }
  const viewport=add(dom.body,'viewport'),board=add(viewport,'board');
  const layout=canvasLayout('pin-test');
  const nodes=['a','b','c','d'].map(id=>({id,kind:'gain'}));
  const visual=appearance({},new Map([['rack',{nodes}]]));
  visual.toggle(['rack/b'],'pin');
  const cards=nodes.map(({id},i)=>{
    const el=add(board,'fx-card','section',[170,290,470,760][i],180,100,60);
    Object.assign(el.dataset,{fxKey:'rack/'+id,kind:'gain',collapsed:'true'});
    return el;
  });
  const group=(id,x,y,w,h)=>layout.groups.set(id,{id,ids:[],x,y,w,h,name:'Group '+id});
  group(1,150,100,280,185);
  group(2,100,60,535,300);
  group(3,800,400,172,110);
  const mix=studioMix(2,2,true),past=[],future=[],history=canvasHistory(),actions=[];
  const renderSelection=ids=>{
    for (const el of cards) el.dataset.pinned=String(!!visual.get(el.dataset.fxKey).pin);
    frames.refresh();
    frames.select(ids);
    viewport.focus();
  };
  const travel=(from,to)=>history.travelLayout(from,to,true,(_,rows)=>renderSelection(rows.ids));
  frames=canvasFrames({viewport,board,layout,visual,zh,navigation:{guides:false},renderSelection,
    channelHandles:()=>[],channelPositions:new Map(),reroutes:()=>[],editable:()=>!locked,
    change(){},focus(){},action:(...args)=>actions.push(args),menu:(_,rows)=>{ menu=rows.filter(Boolean); },
    grow(w,h){ board.style.width=w+'px';board.style.height=h+'px'; },
    recordLayout(owner,before,after){
      const entry=mixSnapshot(mix);
      history.markLayout(entry,owner,before,after);
      past.push(entry);
      future.length=0;
    }});
  renderSelection([]);
  const box=(id=1)=>board.querySelector('[data-frame-id="'+id+'"]');
  const head=id=>box(id).querySelector('.fx-frame-head');
  const pin=id=>box(id).querySelector('[data-frame-pin]');
  const tool=dom.body.querySelector('[data-selection-action=pin]');
  const key=(key='p',target=viewport,mods={})=>{
    const event={type:'keydown',key,...mods};
    target.dispatchEvent(event);
    return event.defaultPrevented;
  };
  const context=id=>{
    fire(head(id),'contextmenu');
    return Object.fromEntries(menu.map(([key,text,run])=>[key,{text,run}]));
  };
  function drag(el,mods={}) {
    fire(el,'pointerdown',{clientX:200,clientY:100,...mods});
    fire(el,'pointerup',{clientX:222,clientY:119,...mods});
  }
  return {dom,viewport,board,layout,visual,mix,past,actions,frames,cards,box,head,pin,tool,key,context,drag,
    lock:value=>{locked=value;},undo:()=>travel(past,future),redo:()=>travel(future,past)};
}

test('header pin leaves the member pins and audio alone, blocks movement, grips, wrap and Arrange',t=>{
  const {frames,box,head,pin,tool,layout,visual,context,drag,cards,past,actions,board}=mount(t);
  const original=geometry(layout.groups.get(1)),other=head(2),flags=structuredClone(visual.flags);
  const ids=['rack/a','rack/b'],start=frames.positions(ids);
  const grip=box().querySelector('.fx-frame-resize'),wrap=context().wrap;
  assert.equal(pressed(pin()),'false');
  assert.equal(pin().getAttribute('aria-label'),'Pin this group');
  assert.ok(pin().querySelector('svg'));
  fire(pin(),'click');
  assert.equal(pressed(pin()),'true');
  assert.equal(pressed(tool),'true');
  assert.equal(head(2),other);
  assert.equal(box().dataset.pinned,'true');
  assert.equal(box().querySelectorAll('.group-handle').length,0);
  assert.equal(context().wrap,undefined);
  wrap.run();
  drag(head());
  drag(head(),{ctrlKey:true});
  box().append(grip); // Even an obsolete resize hit must fail closed.
  drag(grip);
  assert.equal(frames.busy(),false);
  assert.deepEqual(frames.positions(ids),start);
  assert.deepEqual(visual.flags,flags);
  assert.equal(past.length,1);
  assert.deepEqual(actions,[]);
  assert.equal(canvasLayout('pin-test').groups.get(1).pinned,true);
  frames.reset();
  assert.deepEqual(geometry(layout.groups.get(1)),original);
  drag(cards[0]);
  drag(cards[1]);
  assert.deepEqual(frames.positions(ids),[{x:192,y:199},start[1]]);
  assert.deepEqual(geometry(layout.groups.get(1)),original);
  fire(pin(3),'click');
  board.style.width='640px';
  frames.refresh();
  assert.equal(box(3).offsetLeft,800);
  assert.equal(pressed(pin(3)),'true');
  context().pin.run();
  assert.equal(pressed(pin()),'false');
  assert.equal(box().querySelectorAll('.group-handle').length,4);
  assert.ok(context().wrap);
  assert.equal(canvasLayout('pin-test').groups.get(1).pinned,undefined);
  drag(box().querySelector('.fx-frame-resize'));
  assert.deepEqual(geometry(layout.groups.get(1)),[150,100,302,204]);
  drag(head());
  assert.deepEqual(geometry(layout.groups.get(1)),[172,119,302,204]);
});

test('P consumes only a group selection, keeps keyboard controls independent and survives layout undo',t=>{
  const {dom,frames,box,head,pin,tool,key,context,past,mix,undo,redo,actions,lock,viewport}=mount(t,true);
  let reachedHost=0;
  viewport.addEventListener('keydown',e=>{ if (e.key==='p') reachedHost++; });
  frames.select(1);
  assert.equal(tool.hidden,false);
  assert.equal(tool.title,'固定分组');
  assert.equal(key('p',head()),true);
  assert.equal(reachedHost,0);
  assert.equal(pin().getAttribute('aria-label'),'取消固定此分组');
  assert.equal(context().pin.text,'取消固定此分组 · P');
  assert.equal(pressed(tool),'true');
  assert.equal(key('p',viewport,{repeat:true}),true);
  for (const mods of [{isComposing:true},{keyCode:229},{ctrlKey:true},{altKey:true},{shiftKey:true}])
    assert.equal(key('p',viewport,mods),false);
  assert.equal(key('p',pin()),false);
  assert.equal(key('F8'),false);
  lock(true);
  fire(pin(),'click');
  key();
  lock(false);
  assert.equal(past.length,1);
  past.push(mixSnapshot(mix));
  mix.inputs[0].mute=true;
  assert.ok(undo());
  assert.equal(pressed(pin()),'false');
  assert.equal(mix.inputs[0].mute,true);
  assert.ok(redo());
  assert.equal(pressed(pin()),'true');
  assert.equal(mix.inputs[0].mute,true);
  assert.ok(box().classList.contains('canvas-selected'));
  fire(tool,'click');
  assert.equal(pressed(pin()),'false');
  pin().focus();
  fire(pin(),'click',{detail:0});
  assert.equal(dom.doc.activeElement,pin());
  assert.equal(pressed(pin()),'true');
  assert.equal(key('Enter',pin(),{repeat:true}),true);
  key('F2',head());
  const input=box().querySelector('.fx-frame-rename');
  assert.equal(key('p',input),false);
  input.value='新组名';
  key('Enter',input);
  assert.equal(box().querySelector('.fx-frame-name').textContent,'新组名');
  assert.equal(head().getAttribute('aria-label'),'新组名');
  assert.equal(pressed(pin()),'true');
  for (const cmd of ['toggle-mute','toggle-bypass']) fire(box().querySelector('[data-frame-action="'+cmd+'"]'),'click');
  assert.deepEqual(actions,[['toggle-mute',['rack/a','rack/b']],['toggle-bypass',['rack/a','rack/b']]]);
  frames.select(1);
  key('Delete');
  assert.equal(box(),null);
  assert.equal(viewport.querySelectorAll('.fx-card').length,4);
  assert.ok(undo());
  assert.equal(pressed(pin()),'true');
  frames.select('rack/a');
  assert.equal(key(),false);
});

test('refreshing in Hand mode preserves the control, and active gestures cannot pin mid-drag',t=>{
  const {frames,board,head,pin,lock,key,viewport,past}=mount(t);
  frames.select(1);
  viewport.dataset.tool='hand';
  lock(true);
  frames.refresh();
  key();
  fire(pin(),'click');
  assert.equal(pressed(pin()),'false');
  viewport.dataset.tool='select';
  lock(false);
  frames.syncSelection();
  fire(head(),'pointerdown');
  assert.ok(frames.busy());
  key();
  fire(pin(),'click');
  fire(head(),'pointercancel');
  board.classList.add('fx-wiring');
  key();
  assert.equal(past.length,0);
  board.classList.remove('fx-wiring');
  fire(pin(),'click');
  assert.equal(pressed(pin()),'true');
  assert.equal(past.length,1);
});

test('a pinned child stays behind while an enclosing group or an explicit neighbour moves',t=>{
  const {frames,box,head,pin,drag,cards,layout,undo}=mount(t);
  fire(pin(),'click');
  drag(head(2));
  assert.deepEqual(geometry(layout.groups.get(1)),[150,100,280,185]);
  assert.deepEqual(geometry(layout.groups.get(2)),[122,79,535,300]);
  assert.deepEqual(frames.positions(['rack/a','rack/b','rack/c']),[{x:192,y:199},{x:290,y:180},{x:492,y:199}]);
  assert.ok(undo());
  frames.select('rack/d');
  fire(head(),'pointerdown',{shiftKey:true});
  drag(head());
  assert.deepEqual(frames.selected(),['rack/d']);
  assert.deepEqual(frames.positions(['rack/d']),[{x:760,y:180}]);
  drag(cards[3]);
  assert.deepEqual(frames.positions(['rack/a','rack/d']),[{x:170,y:180},{x:782,y:199}]);
  assert.ok(undo());
  assert.ok(box().classList.contains('canvas-selected'));
  assert.deepEqual(frames.selected(),['rack/d']);
});

test('a mixed P flips only explicit groups and cards once and undoes as a single visual edit',t=>{
  const {frames,tool,box,pin,key,cards,visual,layout,actions,past,undo,redo}=mount(t);
  const flags=structuredClone(visual.flags);
  frames.select([1,3,'rack/b','rack/d']);
  assert.equal(pressed(tool),'mixed');
  assert.equal(key(),true);
  assert.equal(past.length,1);
  assert.deepEqual([1,2,3].map(i=>pressed(pin(i))),['true','false','true']);
  assert.deepEqual(cards.map(el=>el.dataset.pinned),['false','false','false','true']);
  assert.deepEqual([...layout.points.keys()],['rack/b','rack/d']);
  assert.deepEqual(actions,[]);
  assert.ok(undo());
  assert.deepEqual(visual.flags,flags);
  assert.equal(layout.points.size,0);
  assert.equal(pressed(pin()),'false');
  assert.ok(redo());
  assert.ok(box().classList.contains('canvas-selected'));
  assert.deepEqual(frames.selected(),['rack/b','rack/d']);
  fire(tool,'click');
  assert.deepEqual(cards.map(el=>el.dataset.pinned),['false','true','false','false']);
  assert.equal(pressed(pin(3)),'false');
  frames.select([1,3]);
  key();
  assert.equal(pressed(tool),'true');
  assert.deepEqual(actions,[]);
});

test('group resize cancels without saving and a completed resize is one undo step',t=>{
  const {box,dom,layout,frames,viewport,past,actions,key,undo,redo}=mount(t);
  const bounds=()=>geometry(layout.groups.get(1));
  const initial=bounds(),stored=dom.localStorage.getItem(slot);
  const end={clientX:470,clientY:315};
  const resize=()=>{
    const grip=box().querySelector('.fx-frame-resize');
    fire(grip,'pointerdown',{clientX:430,clientY:285});
    fire(viewport,'pointermove',end);
    dom.pumpFrames();
    assert.deepEqual(bounds(),[150,100,320,215]);
    assert.equal(past.length,0);
    return grip;
  };
  for (const interruption of ['Escape','pointercancel']) {
    const grip=resize();
    if (interruption==='Escape') key('Escape');
    else fire(viewport,interruption);
    fire(viewport,'pointerup',{...end,buttons:0});
    assert.equal(grip.classList.contains('active'),false);
    assert.equal(frames.busy(),false);
    assert.deepEqual(bounds(),initial);
    assert.equal(dom.localStorage.getItem(slot),stored);
    assert.equal(past.length,0);
  }
  resize();
  fire(viewport,'pointerup',{...end,buttons:0});
  assert.equal(past.length,1);
  assert.equal(undo(),true);
  assert.deepEqual(bounds(),initial);
  assert.equal(redo(),true);
  assert.deepEqual(bounds(),[150,100,320,215]);
  assert.deepEqual(actions,[]);
});
