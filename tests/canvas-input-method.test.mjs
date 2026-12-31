// SPDX-License-Identifier: AGPL-3.0-only
import assert from 'node:assert/strict';
import test from 'node:test';
import { canvasWidget } from '../apps/studio/canvas-widget.mjs';
import { patchMenu } from '../apps/studio/patch-menu.mjs';
import { createNode, emptyGraph } from '../packages/routes/workflow.mjs';
import { createDom, fire } from './canvas-dom-shim.mjs';

const composing=[{isComposing:true},{keyCode:229,isComposing:false}];
function press(el,key,init={}) {
  const event={type:'keydown',key,...init};
  el.dispatchEvent(event);
  return event.defaultPrevented;
}

function scene(t) {
  const {body,doc,uninstall}=createDom(), changes=[], host=[];
  t.after(uninstall);
  body.addEventListener('keydown',e=>host.push(e.key));
  function widget(kind) {
    const card=canvasWidget({scope:'test',node:createNode(emptyGraph(),kind,0,0),zh:true,
      change:(...args)=>changes.push(args)});
    body.append(card);
    return card;
  }
  return {body,doc,widget,changes,host};
}

test('IME confirmation and dismissal keep a numeric edit open until an ordinary Enter',t=>{
  const {doc,widget,changes,host}=scene(t), card=widget('gain');
  const input=card.querySelector('.fx-entry'), field=card.querySelector('.fx-value');
  input.select=()=>{}; // The shim has no native text selection.
  press(field,'Enter');
  input.value='-7';
  for (const init of composing) for (const key of ['Enter','Escape']) {
    const prevented=press(input,key,init);
    assert.equal(changes.length,0);
    assert.ok(doc.activeElement===input && !input.hidden);
    assert.equal(input.value,'-7');
    assert.equal(prevented,false);
  }
  assert.equal(press(input,'F8'),false);
  assert.deepEqual(host,['F8']);
  assert.equal(press(input,'Enter'),true);
  assert.deepEqual(changes,[[0,-7]]);
  assert.ok(doc.activeElement===field && input.hidden);
});

test('IME keys leave the note draft alone and ordinary Escape still discards it',t=>{
  const {doc,widget,changes,host}=scene(t), note=widget('note').querySelector('.fx-note');
  note.focus();
  note.value='候选文本';
  for (const init of composing) {
    const prevented=press(note,'Escape',init);
    assert.equal(note.value,'候选文本');
    assert.equal(prevented,false);
    assert.equal(press(note,'Enter',{...init,ctrlKey:true}),false);
    assert.ok(doc.activeElement===note);
    assert.equal(note.value,'候选文本');
  }
  assert.equal(press(note,'F8'),false);
  assert.deepEqual(host,['F8']);
  assert.equal(press(note,'Escape'),true);
  assert.equal(note.value,'');
  assert.ok(doc.activeElement!==note);
  assert.equal(changes.length,0);
});

test('IME search keys neither insert the first visible node nor leave the library',t=>{
  const {body,doc,changes,host}=scene(t);
  Object.assign(globalThis,{innerWidth:1000,innerHeight:600});
  t.after(()=>{ delete globalThis.innerWidth; delete globalThis.innerHeight; });
  const canvas=doc.createElement('div');
  body.append(canvas);
  const menu=patchMenu(canvas,true);
  const open=()=>menu.open(fire(canvas,'dblclick'),'节点',[],kind=>changes.push(kind),true,
    {filter:kind=>kind==='gain' || kind==='pan'});
  open();
  const input=body.querySelector('.patch-menu input');
  // Provide the native click method used by the keyboard path.
  for (const b of body.querySelectorAll('.patch-results button')) b.click=()=>fire(b,'click');
  input.value='声像';
  fire(input,'input');
  assert.ok(body.querySelector('[data-patch=gain]').hidden);
  for (const init of composing) for (const key of ['Enter','Escape','ArrowDown','Tab']) {
    const prevented=press(input,key,init);
    assert.equal(changes.length,0);
    assert.ok(input.isConnected && doc.activeElement===input);
    assert.equal(prevented,false);
  }
  assert.equal(press(input,'Enter'),true);
  assert.deepEqual(changes,['pan']);
  assert.ok(!input.isConnected && doc.activeElement===canvas);
  open();
  assert.equal(press(doc.activeElement,'F8'),false);
  assert.deepEqual(host,['F8']);
  assert.ok(!body.querySelector('.patch-menu'));
});
