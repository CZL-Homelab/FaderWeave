// SPDX-License-Identifier: AGPL-3.0-only
import assert from 'node:assert/strict';
import test from 'node:test';
import { patchMenu } from '../apps/studio/patch-menu.mjs';
import { createDom, fire } from './canvas-dom-shim.mjs';

// The caller passes two localized lines: target ports first, affected outputs
// second. The second line doubles as a markup and entity injection probe.
const REVIEW=[
  '目标端口：A1 → n3 · n4（共 3 条链路）',
  '受影响输出：A2 &amp; Main <img src=x onerror="boom()"> <script>alert(1)</script>'
];
const TITLE='确认批量改线 · Confirm batch rewiring';
const rows=log=>[
  ['confirm','确认 · Confirm',()=>log.push('confirm'),'cable'],
  ['cancel','取消 · Cancel',()=>log.push('cancel'),'close']
];

function scene(t,count=1) {
  const dom=createDom();
  Object.assign(globalThis,{innerWidth:1280,innerHeight:800});
  t.after(()=>{
    dom.uninstall();
    delete globalThis.innerWidth;
    delete globalThis.innerHeight;
  });
  const canvases=[];
  for (let i=0;i<count;i++) {
    const canvas=dom.doc.createElement('div');
    canvas.className='canvas';
    dom.body.append(canvas);
    canvases.push(canvas);
  }
  return {dom,canvases,menus:canvases.map(canvas=>patchMenu(canvas,false))};
}
const openMenu=(s,index,log,options={},insert=null)=>{
  const event=fire(s.canvases[index],'contextmenu',{clientX:40,clientY:50});
  s.menus[index].open(event,TITLE,rows(log),insert,false,options);
};
const boxOf=s=>s.dom.body.querySelector('.patch-menu');

test('the review list is optional and plain menus keep their shape',t=>{
  const s=scene(t), log=[];
  openMenu(s,0,log);
  const menu=boxOf(s);
  assert.ok(menu,'the menu opened');
  assert.deepEqual([...menu.querySelectorAll('button')].map(b=>b.dataset.patch),['confirm','cancel']);
  assert.ok(!menu.querySelector('[data-patch-review]'),'no list without options');
  for (const b of menu.querySelectorAll('button')) assert.equal(b.getAttribute('aria-describedby'),null);
  s.menus[0].close();
  assert.ok(!boxOf(s),'close removes the menu');

  openMenu(s,0,log,{review:[]});
  assert.ok(!boxOf(s).querySelector('[data-patch-review]'),'an empty list renders nothing');
  openMenu(s,0,log,{review:['目标端口：A1',42,null,'受影响输出：A2']});
  const list=boxOf(s).querySelector('[data-patch-review]');
  assert.deepEqual(list.children.map(child=>child.textContent),['目标端口：A1','受影响输出：A2'],
    'only real strings render, verbatim');
  fire(boxOf(s),'keydown',{key:'F8'});
  assert.ok(!boxOf(s),'F8 closes the menu as before');
});

test('review lines are written verbatim between the title and the buttons',t=>{
  const s=scene(t);
  openMenu(s,0,[],{review:REVIEW});
  const menu=boxOf(s);
  const list=menu.querySelector('[data-patch-review]');
  assert.ok(list);
  const kids=menu.children;
  assert.equal(kids[0].tagName.toLowerCase(),'strong','the title stays first');
  assert.ok(kids[1]===list,'the list sits between title and buttons');
  assert.equal(kids[2].dataset.patch,'confirm');
  assert.equal(kids[3].dataset.patch,'cancel');
  assert.equal(list.children.length,2);
  // textContent keeps the raw text: no HTML parsing, no entity decoding.
  assert.equal(list.children[0].textContent,REVIEW[0]);
  assert.equal(list.children[1].textContent,REVIEW[1]);
  assert.equal(list.querySelectorAll('img,script,iframe').length,0,'injected markup stays text');
  for (const line of list.children) {
    assert.equal(line.tagName.toLowerCase(),'p');
    assert.equal(line.childNodes.length,1);
    assert.equal(line.childNodes[0].nodeType,3);
  }
});

test('the first confirmation button describes the list with a page-unique id',t=>{
  const s=scene(t,2), log=[];
  openMenu(s,0,log,{review:REVIEW});
  openMenu(s,1,log,{review:REVIEW});
  const menus=[...s.dom.body.querySelectorAll('.patch-menu')];
  // This isolated fixture omits document capture to exercise simultaneous IDs.
  assert.equal(menus.length,2,'the fixture holds both ID sets for comparison');
  const [firstMenu,secondMenu]=menus;
  const ids=[];
  for (const menu of menus) {
    const list=menu.querySelector('[data-patch-review]');
    assert.ok(list);
    ids.push(list.id);
    assert.match(list.id,/^patch-review-\d+$/);
    assert.equal(menu.querySelector('[data-patch=confirm]').getAttribute('aria-describedby'),list.id);
    assert.equal(menu.querySelector('[data-patch=cancel]').getAttribute('aria-describedby'),null);
  }
  assert.notEqual(ids[0],ids[1],'ids stay unique while two menus stay open');
  // Replacing a menu never reuses the old list id.
  const prior=firstMenu.querySelector('[data-patch-review]').id;
  openMenu(s,0,log,{review:REVIEW});
  assert.equal(firstMenu.isConnected,false,'the replaced menu leaves the page');
  const remaining=[...s.dom.body.querySelectorAll('.patch-menu')];
  assert.equal(remaining.length,2);
  const freshBox=remaining.find(m=>m!==secondMenu);
  assert.ok(freshBox);
  const fresh=freshBox.querySelector('[data-patch-review]');
  assert.notEqual(fresh.id,prior);
  assert.equal(freshBox.querySelector('[data-patch=confirm]').getAttribute('aria-describedby'),fresh.id);
});

test('layer switches keep the list on the home layer and Esc cleans up',t=>{
  const s=scene(t), log=[];
  openMenu(s,0,log,{review:REVIEW},()=>{});
  const menu=boxOf(s);
  const firstList=menu.querySelector('[data-patch-review]');
  assert.ok(firstList);
  // The add button opens the search layer, which never shows the review list.
  fire(menu.querySelector('[data-patch=add]'),'click');
  assert.ok(!menu.querySelector('[data-patch-review]'),'the search layer stays unchanged');
  assert.ok(menu.querySelector('input'),'search input present');
  // Esc steps back to the home layer and rebuilds the same list id.
  fire(menu,'keydown',{key:'Escape'});
  const back=menu.querySelector('[data-patch-review]');
  assert.ok(back,'the list returns on the home layer');
  assert.equal(back.id,firstList.id,'the id is stable across layer switches');
  assert.equal(back.children.length,2);
  assert.equal(menu.querySelector('[data-patch=confirm]').getAttribute('aria-describedby'),back.id);
  // A second Esc exits, removes the menu and restores focus to the canvas.
  fire(menu,'keydown',{key:'Escape'});
  assert.ok(!boxOf(s),'the menu leaves the page');
  assert.equal(back.isConnected,false);
  assert.ok(s.dom.doc.activeElement===s.canvases[0],'focus returns to the canvas');
  assert.deepEqual(log,[]);
});

test('arrow navigation skips the review and Cancel only runs the cancel action',t=>{
  const s=scene(t), log=[];
  openMenu(s,0,log,{review:REVIEW});
  const menu=boxOf(s);
  const confirm=menu.querySelector('[data-patch=confirm]');
  const cancel=menu.querySelector('[data-patch=cancel]');
  assert.ok(confirm && cancel && s.dom.doc.activeElement===confirm);
  fire(confirm,'keydown',{key:'ArrowDown'});
  assert.ok(s.dom.doc.activeElement===cancel);
  fire(cancel,'click');
  assert.deepEqual(log,['cancel']);
  assert.ok(!boxOf(s) && s.dom.doc.activeElement===s.canvases[0]);
});

function openLibrary(t) {
  const s=scene(t), log=[];
  openMenu(s,0,log,{filter:kind=>['gain','pan','width'].includes(kind)},kind=>log.push(kind));
  const menu=boxOf(s);
  fire(menu.querySelector('[data-patch=add]'),'click');
  const input=menu.querySelector('input');
  // The shim has no native button activation.
  for (const b of menu.querySelectorAll('.patch-results button')) b.click=()=>fire(b,'click');
  const {doc}=s.dom;
  const press=key=>fire(doc.activeElement,'keydown',{key});
  const selected=()=>[...menu.querySelectorAll('[aria-selected=true]')].map(b=>b.dataset.patch);
  return {doc,menu,input,log,press,selected};
}

// fire() omits pointerType, so dispatch the pointer event directly.
const move=(target,clientY,init={})=>target.dispatchEvent({
  type:'pointermove',pointerType:'mouse',buttons:0,clientX:50,clientY,...init
});

test('moving over a library option updates the search selection confirmed by Enter',t=>{
  const {doc,menu,input,log,press,selected}=openLibrary(t);
  const pan=menu.querySelector('[data-patch=pan]');
  pan.scrollIntoView=()=>assert.fail('hover must not scroll the list');
  press('ArrowDown');
  move(pan.querySelector('svg'),100);
  assert.ok(doc.activeElement===input);
  assert.deepEqual(selected(),['pan']);
  assert.equal(input.getAttribute('aria-activedescendant'),pan.id);
  press('Enter');
  assert.deepEqual(log,['pan']);
  assert.equal(menu.isConnected,false);
  const afterClose=selected();
  move(menu.querySelector('[data-patch=width]'),140);
  assert.deepEqual(selected(),afterClose);
});

test('arrows continue from hover among matches until typing clears the selection',t=>{
  const {menu,input,press,selected}=openLibrary(t);
  const pan=menu.querySelector('[data-patch=pan]');
  input.value='stereo';
  fire(input,'input');
  move(pan,100);
  press('ArrowDown');
  assert.deepEqual(selected(),['width']);
  fire(pan,'pointerover');
  move(pan,100); // Scrolling can change the target under a stationary pointer.
  move(pan,110,{pointerType:'touch'});
  move(pan,120,{buttons:1});
  move(menu.querySelector('[data-patch=gain]'),60);
  assert.deepEqual(selected(),['width']);
  move(pan,105);
  assert.deepEqual(selected(),['pan']);
  input.value='pan';
  fire(input,'input');
  move(pan,105);
  assert.deepEqual(selected(),[]);
  assert.equal(input.getAttribute('aria-activedescendant'),null);
});

test('focus follows the pointer only within the current library results',t=>{
  const {doc,menu,press,selected}=openLibrary(t);
  const pan=menu.querySelector('[data-patch=pan]');
  press('Tab');
  assert.equal(doc.activeElement.dataset.patch,'gain');
  move(pan,100);
  assert.ok(doc.activeElement===pan);
  assert.deepEqual(selected(),['pan']);
  press('ArrowDown');
  assert.equal(doc.activeElement.dataset.patch,'width');
  fire(doc.activeElement,'focusin'); // The shim only sets activeElement on focus().
  assert.deepEqual(selected(),['width']);
  press('Tab');
  move(pan,110);
  assert.equal(doc.activeElement.dataset.patch,'back');
  press('Escape');
  fire(menu.querySelector('[data-patch=add]'),'click');
  move(pan,120);
  assert.deepEqual(selected(),[]);
  assert.ok(doc.activeElement===menu.querySelector('input'));
});

test('library arrows keep search focused and Enter inserts the selected result',t=>{
  const {doc,menu,input,log,press,selected}=openLibrary(t);
  press('ArrowDown');
  assert.equal(doc.activeElement.type,'search','typing must still reach search');
  assert.deepEqual(selected(),['gain']);
  press('ArrowDown');
  assert.deepEqual(selected(),['pan']);
  assert.equal(input.getAttribute('aria-controls'),menu.querySelector('.patch-results').id);
  assert.equal(input.getAttribute('aria-activedescendant'),menu.querySelector('[data-patch=pan]').id);
  press('Enter');
  assert.deepEqual(log,['pan']);
  assert.equal(menu.isConnected,false);
});

test('library arrows stop at visible bounds and typing clears the selection',t=>{
  const {doc,input,log,press,selected}=openLibrary(t);
  input.value='stereo';
  fire(input,'input');
  press('ArrowUp');
  assert.equal(doc.activeElement.type,'search','Up must skip Back');
  assert.deepEqual(selected(),['width']);
  press('ArrowDown');
  assert.deepEqual(selected(),['width']);
  press('ArrowUp');
  press('ArrowUp');
  assert.deepEqual(selected(),['pan'],'skip hidden gain');
  assert.equal(doc.activeElement.type,'search');
  input.value='宽度';
  fire(input,'input');
  assert.deepEqual(selected(),[]);
  assert.equal(input.getAttribute('aria-activedescendant'),null);
  press('Enter');
  assert.deepEqual(log,['width']);
});

test('empty library search keeps focus until Tab and Escape still goes back',t=>{
  const {doc,input,log,press,selected}=openLibrary(t);
  press('ArrowDown');
  input.value='no-such-node';
  fire(input,'input');
  for (const key of ['ArrowUp','ArrowDown','Enter']) {
    press(key);
    assert.equal(doc.activeElement.type,'search');
  }
  assert.deepEqual(selected(),[]);
  assert.deepEqual(log,[]);
  press('Tab');
  assert.equal(doc.activeElement.dataset.patch,'back');
  press('Escape');
  assert.equal(doc.activeElement.dataset.patch,'add');
});

test('confirming runs the action once and leaves nothing behind',t=>{
  const s=scene(t), log=[];
  openMenu(s,0,log,{review:REVIEW});
  fire(boxOf(s).querySelector('[data-patch=confirm]'),'click');
  assert.deepEqual(log,['confirm']);
  assert.ok(!boxOf(s),'the menu closes before the action runs');
  assert.ok(s.dom.doc.activeElement===s.canvases[0]);
  s.menus[0].close();
  assert.ok(!boxOf(s),'a second close is harmless');
});

for (const type of ['scroll','resize','blur']) {
  test(type+' returns keyboard control to the canvas when dismissing a focused search',t=>{
    const s=scene(t),log=[],canvas=s.canvases[0];
    const events=new EventTarget();
    s.dom.win.addEventListener=events.addEventListener.bind(events);
    openMenu(s,0,log,{},kind=>log.push(kind));
    const menu=boxOf(s);
    fire(menu.querySelector('[data-patch=add]'),'click');
    assert.ok(s.dom.doc.activeElement===menu.querySelector('input'));
    if (type==='scroll') fire(canvas,type);
    else events.dispatchEvent(new Event(type));
    assert.equal(menu.isConnected,false);
    assert.ok(s.dom.doc.activeElement===canvas,'the canvas can handle the next Tab');
    assert.deepEqual(log,[]);
  });
}

test('moving outside dismisses the old menu without reclaiming focus',t=>{
  const s=scene(t,2),log=[];
  const {body,doc}=s.dom;
  // Delegate document capture through the shim's event tree.
  doc.addEventListener=body.addEventListener.bind(body);
  const target=s.canvases[1];
  for (const type of ['focusin','pointerdown','scroll']) {
    openMenu(s,0,log);
    const first=boxOf(s);
    target.focus();
    fire(type==='scroll'?s.canvases[0]:target,type);
    assert.equal(first.isConnected,false);
    assert.ok(doc.activeElement===target);
    openMenu(s,1,log);
    assert.equal(body.querySelectorAll('.patch-menu').length,1);
    s.menus[1].close();
  }
  assert.deepEqual(log,[]);
});
