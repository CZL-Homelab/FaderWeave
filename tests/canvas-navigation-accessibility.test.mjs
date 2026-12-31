// SPDX-License-Identifier: AGPL-3.0-only
// Synthetic focus and DOM attributes only. Real screen readers require a host.
import assert from 'node:assert/strict';
import test from 'node:test';
import { translator } from '../apps/console/i18n.mjs';
import { canvasCamera } from '../apps/studio/canvas-camera.mjs';
import { canvasMap } from '../apps/studio/canvas-map.mjs';
import { createDom, fire } from './canvas-dom-shim.mjs';

async function studio(t, lang='en') {
  const {doc,body,uninstall}=createDom();
  let camera, unmount, overview, changes=0;
  t.after(()=>{
    overview?.dispose();
    unmount?.();
    uninstall();
    delete globalThis.ResizeObserver;
    delete globalThis.matchMedia;
  });
  globalThis.matchMedia=()=>new EventTarget();
  globalThis.ResizeObserver=class { observe() {} disconnect() {} };
  const {graphMarkup,mountGraph}=await import('../apps/console/graph.mjs');
  const model={
    lang,t:translator(lang),positions:new Map(),scroll:{x:0,y:0},zoom:1.25,patch(){},
    mix:{inputs:[{id:'in1',kind:'input',local:true}],buses:[],edges:[]},
    strips:{takeFocus(){},visible:()=>false,button:()=>''},
    graphTools({viewport,state,scaled}) {
      camera=canvasCamera({viewport,state,board:viewport.querySelector('.board'),navigation:{},
        changed(value) { changes++; scaled(value); }});
      return {camera,place(){},dispose:camera.dispose,busy:()=>false};
    }
  };
  const get=selector=>body.querySelector(selector);
  body.innerHTML=graphMarkup(model);
  // Reflect markup properties and document events not modelled by the shim.
  for (const el of body.querySelectorAll('[id]')) el.id=el.getAttribute('id');
  doc.addEventListener=body.addEventListener.bind(body);
  doc.removeEventListener=body.removeEventListener.bind(body);
  get('.lights').getAnimations=()=>[];
  const viewport=get('.viewport');
  viewport.style.width='900px';
  viewport.style.height='500px';
  get('#surface').style.width='1000px';
  unmount=mountGraph(model,()=>{});
  const board=get('.board');
  board.style.width='1800px';
  overview=canvasMap({viewport,board,zh:lang==='zh',navigate:camera.navigateMap});
  overview.update();
  assert.equal(get('.canvas-map').hidden,false);
  return {get,viewport,doc,camera,overview,model,changes:()=>changes};
}

for (const lang of ['zh','en']) test('Studio navigation names and current scale in '+lang,async t=>{
  const {get,camera}=await studio(t,lang);
  const zh=lang==='zh', label=selector=>get(selector).getAttribute('aria-label');
  assert.equal(label('[data-action=in]'),zh?'放大':'Zoom in');
  assert.equal(label('[data-action=out]'),zh?'缩小':'Zoom out');
  assert.equal(label('[data-action=fit]'),zh?'适应画布':'Fit');
  assert.match(label('#zoom'),zh?/125%.*重置.*100%/:/125%.*Reset.*100%/);
  camera.zoom(1.5);
  assert.match(label('#zoom'),/150%/);
  fire(get('#zoom'),'click');
  assert.equal(get('#zoom').textContent,'100%');
  assert.match(label('#zoom'),zh?/重置.*100%/:/Reset.*100%/);
  assert.match(label('.canvas-map-toggle'),zh?/折叠小地图/:/Collapse minimap/);
  assert.match(label('.canvas-map-board'),zh?/小地图/:/Minimap/);
  assert.match(get('.canvas-map-board').getAttribute('aria-description'),zh?/方向键.*Shift/:/arrow keys.*Shift/i);
  const links=label('.canvas-map-lines');
  assert.match(links,zh?/线路/:/links/i);
  fire(get('.canvas-map-lines'),'click');
  assert.equal(get('.canvas-map-lines').getAttribute('aria-pressed'),'false');
  assert.equal(label('.canvas-map-lines'),links);
});

test('zoom limits preserve focus and block only the unavailable action',async t=>{
  const {get,doc,camera,model,changes}=await studio(t);
  const tools=get('.graph-tools');
  for (const [limit,near,action,other] of [[10,9.999,'in','out'],[0.01,0.011,'out','in']]) {
    const button=get('[data-action='+action+']');
    button.focus();
    camera.zoom(near);
    const rounded=get('#zoom').textContent;
    assert.notEqual(button.getAttribute('aria-disabled'),'true');
    camera.zoom(limit);
    assert.equal(get('#zoom').textContent,rounded);
    assert.equal(button.getAttribute('aria-disabled'),'true');
    assert.ok(doc.activeElement===button,'reaching a limit keeps the active zoom button focused');
    const before=changes();
    let stopped=false;
    tools.onclick({target:button,stopPropagation(){ stopped=true; }});
    assert.ok(stopped);
    assert.equal(changes(),before);
    tools.onclick({target:get('[data-action='+other+']'),stopPropagation(){}});
    assert.notEqual(model.zoom,limit);
    assert.notEqual(button.getAttribute('aria-disabled'),'true');
  }
});

const toggle={code:'KeyM',altKey:true,shiftKey:true};
test('composition and reserved key events cannot move or hide the minimap',async t=>{
  const {get,model,viewport}=await studio(t);
  const map=get('.canvas-map-board');
  for (const extra of [{isComposing:true},{keyCode:229},{defaultPrevented:true},{ctrlKey:true},{metaKey:true},{altKey:true}]) {
    const x=viewport.scrollLeft;
    const event={type:'keydown',key:'ArrowRight',...extra};
    map.dispatchEvent(event);
    assert.equal(event.defaultPrevented,!!extra.defaultPrevented);
    assert.equal(viewport.scrollLeft,x);
    if (!extra.altKey) map.dispatchEvent({type:'keydown',...toggle,...extra});
    assert.equal(get('.canvas-map').hidden,false);
  }
  assert.equal(model.zoom,1.25);
});

test('hiding a focused minimap returns focus to the viewport without stealing other focus',async t=>{
  const {get,doc,viewport,overview}=await studio(t);
  const map=get('.canvas-map-board'), zoom=get('#zoom');
  map.focus();
  fire(map,'keydown',toggle);
  assert.equal(get('.canvas-map').hidden,true);
  // Compare identities as booleans. A DOM diff would expand the entire cyclic fixture.
  assert.ok(doc.activeElement===viewport,'the canvas receives focus on keyboard hide');
  zoom.focus();
  fire(zoom,'keydown',toggle);
  assert.ok(doc.activeElement===zoom,'showing the minimap leaves external focus alone');
  fire(zoom,'keydown',toggle);
  assert.equal(get('.canvas-map').hidden,true);
  assert.ok(doc.activeElement===zoom,'hiding the minimap leaves external focus alone');
  fire(zoom,'keydown',toggle);
  get('.canvas-map-lines').focus();
  get('#surface').style.width='640px';
  overview.update();
  assert.ok(doc.activeElement===viewport,'the canvas receives focus when the minimap no longer fits');
});
