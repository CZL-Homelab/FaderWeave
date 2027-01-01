// SPDX-License-Identifier: AGPL-3.0-only
import assert from 'node:assert/strict';
import test from 'node:test';
import { getAllNestedItems, orderGroups } from '../third_party/litegraph/groups.js';
import { canvasFrames, canvasLayout } from '../apps/studio/canvas-frames.mjs';
import { createDom, fire } from './canvas-dom-shim.mjs';

test('enclosures paint behind their children, equal and crossing peers stay independent',()=>{
  const box=(...boundingRect)=>({boundingRect});
  const child=box(40,50,130,120),equal=box(40,50,130,120),cross=box(110,20,200,170);
  const parent=box(40,40,200,160),outer=box(0,0,400,300);
  const input=Object.freeze([child,cross,equal,parent,outer]);
  assert.deepEqual(orderGroups(input),[outer,parent,child,cross,equal]);
  const stack=Array.from({length:128},(_,i)=>box(0,0,200+i,200+i));
  assert.deepEqual(orderGroups(stack),[...stack].reverse());
});

test('a shared item is visited once, even with a cycle and a pinned branch',()=>{
  const leaf={},pin={pinned:true,children:new Set([{}])};
  const inner={children:new Set([leaf,pin])};
  const outer={children:new Set([leaf,inner])};
  inner.children.add(outer);
  assert.deepEqual(getAllNestedItems(new Set([leaf,inner,outer])),new Set([leaf,inner,outer]));
});

// Exercise the production pointer handlers and undo journal with synthetic
// geometry. The right bend lies exactly on the outer frame's excluded edge.
function mount(t,{guides=false,mode}={}) {
  const dom=createDom();
  const create=dom.doc.createElement;
  dom.doc.createElement=tag=>Object.assign(create(tag),{
    toggleAttribute(key,on) { if (on) this.setAttribute(key,''); else this.removeAttribute(key); }
  });
  const layout=canvasLayout(),history=[],commands=[],channels=new Map();
  const bends=new Map([['wire',[{x:355,y:205},{x:750,y:186}]]]);
  let frames;
  t.after(()=>{try { frames?.dispose(); } finally { dom.uninstall(); }});
  function add(parent,cls,x=0,y=0,w=1200,h=700,tag='div') {
    const el=dom.doc.createElement(tag);
    el.className=cls;
    Object.assign(el.style,{left:x+'px',top:y+'px',width:w+'px',height:h+'px'});
    parent.append(el);
    return el;
  }
  const viewport=add(dom.body,'viewport'),board=add(viewport,'board');
  const card=(key,x,y,kind='gain',pin=false)=>{
    const el=add(board,'fx-card',x,y,100,60,'section');
    Object.assign(el.dataset,{fxKey:'rack/'+key,kind,pinned:String(pin),collapsed:'true'});
    return el;
  };
  const a=card('a',270,166),b=card('b',350,235,'gain',true);
  const c=card('c',640,250,'note'),d=card('d',1040,601);
  const channel=add(board,'node',400,210,80,48);
  channel.dataset.node='in1';
  const channelHandles=()=>{
    const {x=400,y=210}=channels.get('in1') || {};
    return [{id:'@in1',el:channel,width:80,height:48,boundingRect:[x,y,80,48],
      update(nx,ny) {
        if (nx===400 && ny===210) channels.delete('in1');
        else channels.set('in1',{x:nx,y:ny});
      }}];
  };
  const knots=[add(board,'fx-knot'),add(board,'fx-knot')],writes=[0,0];
  const reroutes=()=>bends.get('wire').map(({x,y},i)=>({el:knots[i],pos:[x,y],
    move(dx,dy) {
      writes[i]++;
      bends.get('wire')[i]={x:x+dx,y:y+dy};
    }}));
  const group=(id,x,y,w,h)=>layout.groups.set(id,{id,x,y,w,h,ids:[]});
  group(1,300,100,300,230);
  group(2,200,100,550,300);
  group(3,510,140,300,310);
  const head=id=>board.querySelector('[data-frame-id="'+id+'"] .fx-frame-head');
  frames=canvasFrames({viewport,board,layout,channelHandles,channelPositions:channels,reroutes,
    visual:{bends},navigation:{guides,mode},editable:()=>true,change:()=>{},focus:()=>{},
    action:(...args)=>commands.push(args),recordLayout:(...args)=>history.push(args)});
  frames.refresh();
  const send=(target,type,x=0,y=0,mods={})=>{
    fire(target,type,{clientX:550+x,clientY:250+y,...mods});
    dom.pumpFrames();
  };
  const positions=()=>[
    ...[1,2,3].map(id=>layout.groups.get(id)),
    ...frames.positions([a,b,c,d].map(el=>el.dataset.fxKey)),
    channels.get('in1') || {x:400,y:210},...bends.get('wire')
  ].map(({x,y})=>[x,y]);
  const start=positions();
  const delta=()=>positions().map(([x,y],i)=>[x-start[i][0],y-start[i][1]]);
  return {frames,layout,history,commands,viewport,head,send,a,d,knots,writes,channels,delta};
}

const still=[0,0];
test('dragging the outer frame carries nested members once and excludes a crossing frame and pin',t=>{
  const {layout,history,commands,head,send,writes,delta,channels}=mount(t);
  const step=[27,19];
  send(head(2),'pointerdown');
  send(head(2),'pointerup',...step);
  assert.deepEqual(delta(),[step,step,still,step,still,step,still,step,step,still]);
  assert.deepEqual(writes,[1,0]);
  assert.deepEqual(commands,[]);
  assert.equal(history.length,1);
  const [[owner,before,after]]=history;
  owner.restore(before);
  assert.equal(layout.groups.get(1).x,300);
  assert.equal(layout.points.size,0);
  assert.equal(channels.size,0);
  owner.restore(after);
  assert.equal(layout.groups.get(1).x,327);
  assert.deepEqual(channels.get('in1'),{x:427,y:229});
  assert.equal(layout.points.size,2);
});

test('releasing primary while holding secondary finishes a frame and its members once',t=>{
  const {frames,head,send,viewport,delta,history,writes}=mount(t);
  const target=head(2),step=[27,19];
  send(target,'pointerdown');
  send(target,'pointermove',...step,{buttons:3});
  send(target,'pointermove',60,28,{button:0,buttons:2,ctrlKey:true});
  assert.equal(frames.busy(),false);
  assert.equal(target.hasPointerCapture(1),false);
  send(viewport,'pointerup',60,28,{button:2,buttons:0});
  assert.deepEqual(delta(),[step,step,still,step,still,step,still,step,step,still]);
  assert.deepEqual(writes,[1,0]);
  assert.equal(history.length,1);
});

test('a pinned inner frame stays put under an outer drag and during cancellation',t=>{
  const {layout,head,send,history,delta}=mount(t);
  layout.groups.get(1).pinned=true;
  const step=[31,21];
  send(head(2),'pointerdown');
  send(head(2),'pointermove',...step);
  assert.deepEqual(delta(),[still,step,still,step,still,step,still,step,step,still]);
  send(head(2),'lostpointercapture');
  assert.deepEqual(delta(),Array(10).fill(still));
  assert.equal(history.length,0);
});

for (const guides of [false,true]) test('mixed frames clamp at the furthest right and bottom edges, guides '+guides,t=>{
  const {frames,head,send,d,a,knots,writes,history,delta}=mount(t,{guides});
  frames.select([a.dataset.fxKey,d.dataset.fxKey]);
  const shift={shiftKey:true};
  send(head(1),'pointerdown',0,0,shift);
  send(head(2),'pointerdown',0,0,shift);
  send(knots[0],'pointerdown',0,0,{ctrlKey:true});
  send(head(1),'pointerdown');
  send(head(1),'pointermove',160,140);
  const edge=[60,39];
  assert.deepEqual(delta(),[edge,edge,still,edge,still,edge,edge,edge,edge,still]);
  assert.deepEqual(writes,[1,0]);
  send(head(1),'pointercancel');
  assert.deepEqual(delta(),Array(10).fill(still));
  assert.equal(history.length,0);
  assert.deepEqual(frames.selected(),['rack/a','rack/d']);
});

test('Shift extends a header selection and Ctrl or Meta keeps only explicitly selected items moving',t=>{
  const {head,send,d,knots,delta,history}=mount(t);
  send(head(2),'pointerdown');
  send(head(2),'pointerup');
  send(d,'pointerdown',0,0,{shiftKey:true});
  send(d,'pointerup',0,0,{shiftKey:true});
  send(knots[0],'pointerdown',0,0,{ctrlKey:true});
  const step=[26,17];
  send(d,'pointerdown');
  send(d,'pointermove',...step);
  assert.deepEqual(delta(),[step,step,still,step,still,step,step,step,step,still]);
  for (const mod of ['ctrlKey','metaKey']) {
    send(d,'pointermove',...step,{[mod]:true});
    assert.deepEqual(delta(),[still,step,still,still,still,still,step,still,step,still]);
  }
  send(d,'pointerup',...step);
  assert.deepEqual(delta(),[step,step,still,step,still,step,step,step,step,still]);
  assert.equal(history.length,1);
});

test('a modified title click toggles only the frame, including when pinned',t=>{
  const {frames,layout,head,send,d,viewport,history,commands}=mount(t);
  frames.select(d.dataset.fxKey);
  for (const pinned of [false,true]) {
    layout.groups.get(1).pinned=pinned;
    frames.refresh();
    for (const mod of ['ctrlKey','metaKey','shiftKey']) {
      for (const selected of [true,false]) {
        send(head(1),'pointerdown',0,0,{[mod]:true});
        send(head(1),'pointerup',1,1,{[mod]:true});
        if (selected) {
          send(viewport,'pointerdown',-500,-200,{[mod]:true});
          send(viewport,'pointerup',-500,-200,{[mod]:true});
        }
        assert.equal(head(1).closest('.fx-frame').classList.contains('canvas-selected'),selected);
        assert.deepEqual(frames.allSelected(),[d.dataset.fxKey],'explicit card selection stays intact');
      }
    }
  }
  assert.equal(history.length,0);
  assert.deepEqual(commands,[]);
});

test('Ctrl title drag still moves the frame alone and cancellation restores the prior card',t=>{
  const {frames,head,send,d,history,delta}=mount(t);
  const ctrl={ctrlKey:true};
  frames.select(d.dataset.fxKey);
  send(head(1),'pointerdown',0,0,ctrl);
  send(head(1),'pointermove',32,20,ctrl);
  send(head(1),'pointercancel',32,20,ctrl);
  assert.deepEqual(frames.allSelected(),[d.dataset.fxKey]);
  assert.ok(delta().every(([x,y])=>!x && !y));
  send(head(1),'pointerdown',0,0,ctrl);
  send(head(1),'pointerup',32,20,ctrl);
  assert.deepEqual(delta()[0],[32,20]);
  assert.ok(delta().slice(1).every(([x,y])=>!x && !y));
  assert.equal(history.length,1);
});

test('cancelling restores header identity and ungroup targets the exact frame with shared members',t=>{
  const {head,send,layout,frames,viewport,history,commands}=mount(t);
  layout.groups.get(2).w=410;
  frames.refresh();
  assert.deepEqual(layout.groups.get(2).ids,layout.groups.get(1).ids);
  send(head(1),'pointerdown');
  send(head(1),'pointerup');
  send(head(2),'pointerdown');
  send(head(2),'pointermove',40,30);
  send(viewport,'keydown',0,0,{key:'Escape'});
  assert.equal(history.length,0);
  send(viewport,'keydown',0,0,{key:'g',ctrlKey:true,shiftKey:true});
  assert.deepEqual([...layout.groups.keys()],[2,3]);
  assert.deepEqual(commands,[]);
  assert.equal(history.length,1);
});

test('cancelling a Drag-mode card marquee restores the selected frame',t=>{
  const {frames,send,a,head,viewport,delta,history}=mount(t,{mode:'drag'});
  frames.select([1]);
  const previous=frames.selected();
  const selected=()=>head(1).closest('.fx-frame').classList.contains('canvas-selected');
  assert.ok(selected());
  send(a,'pointerdown',-250,-72,{ctrlKey:true});
  send(viewport,'pointermove',-226,-56,{ctrlKey:true});
  assert.equal(viewport.querySelector('.fx-marquee').hidden,false);
  assert.equal(selected(),false);
  assert.deepEqual(frames.selected(),[a.dataset.fxKey]);
  send(viewport,'pointercancel');
  assert.ok(selected());
  assert.deepEqual(frames.selected(),previous);
  assert.deepEqual(delta(),Array(10).fill(still));
  assert.equal(history.length,0);
});
