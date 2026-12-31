// SPDX-License-Identifier: AGPL-3.0-only
import assert from 'node:assert/strict';
import test from 'node:test';
import { canvasFrames, canvasLayout } from '../apps/studio/canvas-frames.mjs';
import { canvasHistory } from '../apps/studio/canvas-history.mjs';
import { toolbarPosition } from '../apps/studio/canvas-toolbox.mjs';

const rect=(left,top,width,height)=>({left,top,right:left+width,bottom:top+height});

test('screen placement respects scrollbars, edges, occupied corners and offscreen selections',()=>{
  const area=rect(17,61,320,220),place=(a,avoid)=>toolbarPosition(area,a,160,36,avoid);
  assert.deepEqual(place(rect(90,130,140,60)),rect(80,94,160,36));
  assert.deepEqual(place(rect(-100,50,200,90)),rect(17,140,160,36));
  assert.deepEqual(place(rect(222,40,130,262)),rect(62,153,160,36));
  assert.deepEqual(place(rect(-30,0,450,360),[rect(0,61,350,30),rect(200,180,150,110)]),rect(17,245,160,36));
  assert.deepEqual(place(rect(90,130,140,60),[rect(90,94,140,36)]),rect(80,190,160,36));
  assert.equal(place(rect(340,80,10,100)),undefined);
  assert.equal(toolbarPosition(area,area,321,36),undefined);
  for (const width of [80,146,217,320]) {
    const view=rect(8,11,width,135);
    const box=toolbarPosition(view,rect(12,20,198,46),Math.min(185,width),36);
    assert.ok(box.left>=view.left && box.right<=view.right && box.top>=view.top && box.bottom<=view.bottom);
  }
});

// Only model the controls used by canvasFrames. Supply explicit layout boxes
// rather than approximating CSS or running a browser in the Node suite.
function fire(target,type,fields={}) {
  const e=Object.assign(new Event(type,{cancelable:true}),fields);
  Object.defineProperty(e,'target',{value:target});
  if (type==='focusin' || type==='pointerdown') target.ownerDocument.dispatchEvent(e);
  for (let el=target;el && !e.cancelBubble;el=el.parentElement) el.dispatchEvent(e);
  return e;
}
const key=(el,key,fields)=>fire(el,'keydown',{key,...fields});
class Element extends EventTarget {
  dataset={};
  attributes=new Map();
  children=[];
  className='';
  style={
    setProperty(k,v) { this[k]=v; },
    getPropertyValue(k) { return this[k]; },
    removeProperty(k) { delete this[k]; }
  };
  hidden=false;
  disabled=false;
  clientTop=0;
  clientLeft=0;
  isConnected=true;
  classList={
    contains:k=>this.className.split(' ').includes(k),
    add:k=>this.classList.toggle(k,true),
    toggle:(k,on)=>{
      const names=new Set(this.className.split(' '));
      if (on) names.add(k); else names.delete(k);
      this.className=[...names].join(' ');
    }
  };
  constructor(doc,tag) { super();this.ownerDocument=doc;this.tag=tag; }
  append(...children) { for (const child of children) child.parentElement=this;this.children.push(...children); }
  prepend(child) { this.append(child);this.children.unshift(this.children.pop()); }
  replaceChildren() { this.children=[]; }
  contains(child) { return child===this || !!child?.parentElement && this.contains(child.parentElement); }
  remove() { this.isConnected=false;this.parentElement.children=this.parentElement.children.filter(c=>c!==this); }
  after(el) { this.parentElement.append(el); }
  select() {}
  setAttribute(k,v) { this.attributes.set(k,String(v)); }
  hasAttribute(k) { return this.attributes.has(k); }
  getAttribute(k) { return this.attributes.get(k) ?? null; }
  removeAttribute(k) { this.attributes.delete(k); }
  toggleAttribute(k,on) { if (on) this.setAttribute(k,''); else this.removeAttribute(k); }
  matches(s) {
    return s.split(',').some(part=>{
      if (part==='section.fx-card[data-fx-key]') return !!this.dataset.fxKey;
      if (part==='.node[data-node]') return !!this.dataset.node;
      if (part==='[contenteditable]') return this.attributes.has('contenteditable');
      if (part.startsWith('[role=')) return this.getAttribute('role')===part.slice(6,-1);
      return part===this.tag || part.startsWith('.') && part.slice(1).split('.').every(k=>this.classList.contains(k));
    });
  }
  closest(s) { return this.matches(s)?this:this.parentElement?.closest(s); }
  querySelectorAll(s) { return this.children.flatMap(c=>[...(c.matches(s)?[c]:[]),...c.querySelectorAll(s)]); }
  querySelector(s) { return this.querySelectorAll(s)[0]; }
  focus() {
    if (this.ownerDocument.activeElement) fire(this.ownerDocument.activeElement,'focusout',{relatedTarget:this});
    this.ownerDocument.activeElement=this;
    fire(this,'focusin');
  }
  getBoundingClientRect() {
    const width=this.offsetWidth || 0,height=this.offsetHeight || 0;
    return this.rect ?? {width,height,...rect(parseFloat(this.style.left)||0,parseFloat(this.style.top)||0,width,height)};
  }
  getClientRects() { return [this.getBoundingClientRect()]; }
}

const ids=['path/a','path/b','path/c'];
function mount(t,zh=false) {
  const doc=Object.assign(new EventTarget(),{defaultView:new EventTarget(),
    createElement:tag=>new Element(doc,tag),createDocumentFragment:()=>new Element(doc,'fragment')});
  const original={document:globalThis.document,window:globalThis.window};
  Object.assign(globalThis,{document:doc,window:doc.defaultView});
  let frames;
  t.after(()=>{
    frames?.dispose();
    for (const [k,v] of Object.entries(original)) {
      if (v===undefined) delete globalThis[k]; else globalThis[k]=v;
    }
  });
  function add(parent,cls,tag='div') {
    const el=doc.createElement(tag);
    el.className=cls;
    parent?.append(el);
    return el;
  }
  const host=add(null,'graph-workspace'),viewport=add(host,'viewport'),board=add(viewport,'board');
  Object.assign(viewport,{clientWidth:1000,clientHeight:460,scrollBy(){}});
  Object.assign(board,{offsetWidth:1000,offsetHeight:460});
  const cards=ids.map((id,i)=>{
    const el=add(board,'fx-card','section');
    Object.assign(el.dataset,{fxKey:id,kind:i===2?'note':'gain'});
    Object.assign(el,{offsetLeft:235+i*240,offsetTop:100+i*40,offsetWidth:212,offsetHeight:108});
    el.style.setProperty('--fx-base-height','108px');
    return el;
  });
  const channel=add(board,'node');
  channel.dataset.node='in1';
  const link=add(board,'wire fx-arc','g'),knot=add(link,'fx-knot','circle'),send=add(board,'wire','g');
  link.rect=send.rect=rect(450,205,30,0);
  knot.rect=rect(459,199,12,12);
  Object.assign(link.dataset,{scope:'path',from:'a',to:'b',port:'0'});
  const visual={bends:new Map([['bend',[{x:465,y:205}]]])};
  const log=[],past=[],future=[],history=canvasHistory(),layout=canvasLayout('');
  frames=canvasFrames({
    board,viewport,zh,layout,visual,editable:()=>!board.locked && viewport.isConnected,
    focus(){},grow(){},change(){},action:(...args)=>log.push(args),
    channelHandles:()=>[{id:'@in1',el:channel,width:210,height:96,boundingRect:[10,120,210,96],update(){}}],
    reroutes:()=>[{key:'bend',el:knot,index:0}],
    recordLayout:(layout,before,after)=>{
      const entry={};
      history.markLayout(entry,layout,before,after);
      past.push(entry);
    }
  });
  frames.refresh();
  const root=host.querySelector('.fx-toolbox'),row=root.querySelector('.fx-toolbox-row');
  const panel=root.querySelector('.fx-toolbox-panel');
  Object.assign(root,{offsetWidth:300,offsetHeight:36});
  Object.assign(panel,{offsetWidth:344,offsetHeight:44});
  panel.children[0].scrollHeight=30;
  const tools=row.querySelectorAll('button');
  const tool=k=>tools.find(b=>b.dataset.selectionAction===k);
  const options=panel.querySelectorAll('button');
  const option=k=>options.find(b=>b.dataset.arrange===k);
  const visible=()=>tools.filter(b=>!b.hidden).map(b=>b.dataset.selectionAction);
  const travel=(from,to)=>history.travelLayout(from,to,true,(_,rows)=>{
    if (!rows.changes) frames.refresh(rows);
  });
  return {doc,root,row,panel,tools,options,tool,option,visible,board,viewport,cards,frames,
    add,layout,link,knot,send,log,visual,past,undo:()=>travel(past,future),redo:()=>travel(future,past)};
}

test('the toolbar projects mixed membership and never routes device controls through card commands',t=>{
  const {frames,root,log,tool,visible,row,knot,send,board,cards}=mount(t);
  assert.ok(root.hidden);
  frames.select(['@in1']);
  assert.deepEqual(visible(),['fit','rename','style','clear']);
  frames.select([ids[0],ids[2],'@in1',knot,send]);
  assert.equal(row.children[0].textContent,'5');
  assert.deepEqual(visible(),['fit','style','align','group','copy','clear']);
  tool('copy').onclick();
  tool('delete').onclick();
  tool('pin').onclick();
  assert.deepEqual(log,[['copy',[ids[0],ids[2]]]]);
  assert.deepEqual(frames.allSelected(),[ids[0],ids[2],'@in1']);
  board.locked=true;
  tool('group').onclick();
  tool('copy').onclick();
  assert.equal(log.length,1);
  board.locked=false;
  cards[2].dataset.pinned=cards[2].dataset.collapsed='true';
  frames.select(ids[2]);
  assert.deepEqual(visible(),['fit','rename','style','copy','pin','collapse','delete','clear']);
  assert.match(tool('pin').title,/Unpin/);
  assert.match(tool('collapse').title,/Expand/);
  for (const cmd of ['pin','collapse','delete']) tool(cmd).onclick();
  assert.deepEqual(log.slice(1),['pin','collapse','delete'].map(cmd=>[cmd,[ids[2]]]));
  tool('clear').onclick();
  assert.ok(root.hidden);
});

test('FX links and bends use existing scoped removal, device sends and ambiguous sets do not',t=>{
  const {frames,link,send,knot,visible,tool,log,visual,undo,redo}=mount(t);
  for (const selection of [[send],[link,send],[knot,link]]) {
    frames.select(selection);
    assert.deepEqual(visible(),['clear']);
    tool('delete').onclick();
  }
  assert.equal(log.length,0);
  frames.select(link);
  assert.match(tool('delete').title,/FX links/);
  tool('delete').onclick();
  assert.deepEqual(log,[['delete',[],{frames:[],knots:[],links:[{scope:'path',from:'a',to:'b',port:0}]}]]);
  link.getClientRects=()=>[];
  frames.select(link);
  assert.deepEqual(visible(),['clear']);
  tool('delete').onclick();
  frames.select(knot);
  assert.match(tool('delete').title,/reroutes/);
  tool('delete').onclick();
  assert.equal(visual.bends.size,0);
  assert.ok(undo());
  assert.deepEqual(visual.bends.get('bend'),[{x:465,y:205}]);
  assert.ok(redo());
  assert.equal(visual.bends.size,0);
  assert.equal(log.length,1);
});

test('one group exposes frame actions without applying commands to its members',t=>{
  const {frames,layout,tool,visible,log,undo,root,board}=mount(t,true);
  frames.select(ids.slice(0,2));
  tool('group').onclick();
  const [frame]=layout.groups.values();
  assert.ok(frame);
  frames.select([frame]);
  assert.deepEqual(visible(),['rename','style','ungroup','pin','clear']);
  assert.equal(tool('rename').title,'重命名分组');
  const top=parseFloat(root.style.top);
  assert.ok(top+root.offsetHeight<=frame.y || top>=frame.y+36);
  board.querySelector('.fx-frame-head').focus();
  assert.deepEqual(frames.selected(),ids.slice(0,2));
  assert.deepEqual(visible(),['rename','style','ungroup','pin','clear']);
  tool('ungroup').onclick();
  assert.equal(layout.groups.size,0);
  assert.equal(log.length,0);
  assert.ok(undo());
  assert.equal(layout.groups.size,1);
});

test('arrangement reuses geometry planning and records one reversible layout edit',t=>{
  const {frames,tool,option,options,cards,past,undo,redo,log,viewport,doc}=mount(t);
  frames.select(ids);
  const start=frames.positions(ids);
  const menu=tool('align');
  assert.equal(options.filter(b=>!b.disabled).length,10);
  menu.onclick();
  option('top').onclick();
  assert.equal(doc.activeElement,viewport);
  assert.deepEqual(frames.positions(ids).map(p=>p.y),[100,100,100]);
  assert.equal(past.length,1);
  assert.ok(undo());
  assert.deepEqual(frames.positions(ids),start);
  assert.ok(redo());
  assert.deepEqual(frames.positions(ids).map(p=>p.y),[100,100,100]);
  cards[0].dataset.pinned='true';
  cards[1].dataset.collapsed='true';
  frames.select(ids);
  menu.onclick();
  for (const op of ['distributeX','distributeY','matchWidth','matchHeight']) {
    assert.ok(option(op).disabled);
    option(op).onclick();
  }
  assert.equal(past.length,1);
  frames.select(ids.slice(0,2));
  assert.ok(menu.disabled);
  assert.equal(menu.getAttribute('aria-expanded'),'false');
  assert.deepEqual(log,[]);
});

test('toolbar and alignment dialog have one tab stop each, arrows wrap and Escape steps out',t=>{
  const {frames,viewport,doc,tools,tool,options,option,row,panel}=mount(t,true);
  const tabStop=list=>list.filter(b=>b.tabIndex===0);
  const press=k=>key(doc.activeElement,k);
  const menu=tool('align');
  viewport.focus();
  frames.select(ids.slice(0,2));
  assert.equal(doc.activeElement,viewport);
  assert.equal(row.getAttribute('role'),'toolbar');
  assert.match(viewport.getAttribute('aria-description'),/Alt\+F10/);
  assert.equal(row.getAttribute('aria-keyshortcuts'),'Alt+F10');
  assert.match(row.getAttribute('aria-label'),/选区工具栏.*2/);
  assert.equal(menu.getAttribute('aria-controls'),panel.id);
  assert.equal(panel.getAttribute('role'),'dialog');
  for (const b of [...tools,...options]) {
    assert.ok(b.title);
    assert.equal(b.getAttribute('aria-label'),b.title);
    assert.match(b.title,/\p{Script=Han}/u);
  }
  assert.ok(key(viewport,'F10',{altKey:true}).defaultPrevented);
  assert.equal(doc.activeElement,tool('fit'));
  assert.ok(press('ArrowLeft').defaultPrevented);
  assert.equal(doc.activeElement,tool('clear'));
  press('Home');
  press('ArrowRight');
  press('ArrowRight');
  assert.equal(doc.activeElement,menu);
  assert.deepEqual(tabStop(tools),[menu]);
  press('ArrowDown');
  assert.equal(menu.getAttribute('aria-expanded'),'true');
  assert.equal(doc.activeElement,option('left'));
  press('End');
  press('ArrowLeft');
  press('ArrowLeft');
  assert.equal(doc.activeElement,option('bottom'),'skips both unavailable distributions');
  assert.deepEqual(tabStop(options),[option('bottom')]);
  assert.ok(press('Escape').defaultPrevented);
  assert.ok(panel.hidden);
  assert.equal(doc.activeElement,menu);
  press('ArrowUp');
  assert.equal(doc.activeElement,option('matchHeight'));
  assert.equal(press('Tab').defaultPrevented,false);
  assert.ok(panel.hidden);
  assert.equal(doc.activeElement,menu);
  press('Escape');
  assert.equal(doc.activeElement,viewport);
  assert.deepEqual(frames.allSelected(),ids.slice(0,2));
  press('Escape');
  assert.deepEqual(frames.allSelected(),[]);
});

test('editors, IME, repeats, F8, normal Tab and graph history keep their keyboard ownership',t=>{
  const {add,frames,viewport,doc,board,tool,panel}=mount(t);
  frames.select(ids);
  for (const tag of ['input','select','textarea','button','a','contenteditable','slider','textbox']) {
    const field=add(board,'',tag);
    if (tag==='contenteditable') field.setAttribute(tag,'true');
    if (['slider','textbox'].includes(tag)) field.setAttribute('role',tag);
    const target=add(field,'','span');
    target.focus();
    assert.equal(key(target,'F10',{altKey:true}).defaultPrevented,false);
    assert.equal(doc.activeElement,target);
  }
  viewport.focus();
  for (const fields of [{},{altKey:true,isComposing:true},{altKey:true,keyCode:229},
    {altKey:true,repeat:true},{altKey:true,ctrlKey:true},{altKey:true,shiftKey:true}]) {
    assert.equal(key(viewport,'F10',fields).defaultPrevented,false);
  }
  assert.equal(key(viewport,'Tab').defaultPrevented,false);
  assert.equal(doc.activeElement,viewport);
  assert.equal(key(viewport,'Escape',{keyCode:229}).defaultPrevented,false);
  tool('align').onclick();
  const first=doc.activeElement;
  for (const [k,fields] of [['ArrowDown',{isComposing:true}],['Escape',{keyCode:229}],['F8'],['Enter'],[' ']]) {
    const e=key(first,k,fields);
    assert.ok(!e.defaultPrevented && !e.cancelBubble);
    assert.equal(doc.activeElement,first);
  }
  assert.ok(key(first,'Enter',{repeat:true}).defaultPrevented);
  const history=key(first,'z',{ctrlKey:true});
  assert.ok(!history.defaultPrevented && !history.cancelBubble);
  assert.ok(panel.hidden);
  assert.equal(doc.activeElement,viewport);
});

test('viewport changes, blur, outside presses, replacement and disposal retire stale actions',t=>{
  const {frames,viewport,doc,board,root,tool,option,panel,past}=mount(t);
  const windowListeners=t.mock.method(doc.defaultView,'addEventListener');
  const menu=tool('align');
  frames.select(ids);
  const initial=root.style.left;
  menu.onclick();
  const blur=windowListeners.mock.calls.find(call=>call.arguments[0]==='blur');
  assert.ok(blur && !blur.arguments[2]?.capture,'window blur must not capture focus transfers between buttons');
  fire(viewport,'pointerdown',{button:2});
  assert.ok(panel.hidden);
  menu.onclick();
  doc.defaultView.dispatchEvent(new Event('blur'));
  assert.ok(panel.hidden);
  menu.onclick();
  viewport.focus();
  assert.ok(panel.hidden);
  menu.onclick();
  frames.refresh();
  assert.ok(!panel.hidden,'a fresh set with the same membership keeps the dialog open');
  frames.select(ids.slice(0,2));
  assert.ok(panel.hidden);
  option('top').onclick();
  assert.equal(past.length,0);
  frames.select(ids);
  board.rect={width:500,...rect(0,0,500,230)};
  frames.reproject();
  assert.notEqual(root.style.left,initial);
  board.rect={width:500,...rect(-1000,0,500,230)};
  frames.reproject();
  assert.ok(root.hidden);
  board.rect=null;
  frames.reproject();
  assert.ok(!root.hidden);
  board.classList.add('fx-wiring');
  assert.equal(key(viewport,'F10',{altKey:true}).defaultPrevented,false);
  board.classList.toggle('fx-wiring',false);
  menu.onclick();
  frames.dispose();
  assert.equal(viewport.getAttribute('aria-description'),null);
  assert.ok(!root.isConnected && panel.hidden);
  option('top').onclick();
  assert.equal(past.length,0);
  assert.equal(key(viewport,'F10',{altKey:true}).defaultPrevented,false);
});

test('crowded selections collapse to an entry point and clamp the dialog in a short viewport',t=>{
  const {frames,viewport,root,row,panel,doc,tool,option,board}=mount(t);
  viewport.clientWidth=200;
  viewport.clientHeight=125;
  board.rect={width:1000,...rect(53,-92,1000,460)};
  root.offsetWidth=panel.offsetWidth=192;
  panel.offsetHeight=48;
  panel.children[0].scrollHeight=104;
  const reveal=root.querySelector('.fx-toolbox-reveal');
  frames.select(['@in1',ids[0]]);
  assert.ok(!reveal.hidden && row.classList.contains('compact'));
  assert.ok(!reveal.classList.contains('focus-only'));
  assert.equal(row.style.maxWidth,'192px');
  reveal.focus();
  reveal.onclick();
  assert.ok(reveal.hidden && !row.classList.contains('compact'));
  assert.equal(doc.activeElement,tool('fit'));
  tool('align').onclick();
  assert.equal(doc.activeElement,option('left'));
  const x=parseFloat(root.style.left)+parseFloat(panel.style.left);
  const y=parseFloat(root.style.top)+parseFloat(panel.style.top);
  assert.ok(x>=4 && x+panel.offsetWidth<=196);
  assert.ok(y>=4 && y+panel.offsetHeight<=121);
  key(doc.activeElement,'Escape');
  assert.equal(doc.activeElement,tool('align'));
  key(doc.activeElement,'Escape');
  assert.equal(doc.activeElement,viewport);
  assert.ok(!reveal.hidden);
  board.rect={width:1000,...rect(0,-92,1000,460)};
  frames.reproject();
  assert.ok(reveal.classList.contains('focus-only'),'leave a completely occupied view pointer-transparent');
  assert.ok(key(viewport,'F10',{altKey:true}).defaultPrevented);
  assert.ok(reveal.hidden && row.contains(doc.activeElement));
  assert.deepEqual(frames.allSelected(),['@in1',ids[0]]);
});

test('empty and hidden selections skip projection reads and recover on the next visible update',t=>{
  const {frames,viewport,doc,root,board}=mount(t);
  let reads=0;
  const read=board.getBoundingClientRect.bind(board);
  board.getBoundingClientRect=()=>{ ++reads;return read(); };
  frames.reproject();
  assert.equal(reads,0);
  frames.select(ids);
  const left=root.style.left;
  assert.equal(reads,1);
  doc.hidden=true;
  board.rect={width:500,...rect(10,0,500,230)};
  frames.reproject();
  assert.equal(root.style.left,left);
  assert.equal(reads,1);
  assert.equal(key(viewport,'F10',{altKey:true}).defaultPrevented,false);
  doc.hidden=false;
  frames.reproject();
  assert.notEqual(root.style.left,left);
  assert.equal(reads,2);
  frames.clear();
  frames.reproject();
  assert.equal(reads,2);
});
