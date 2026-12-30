// SPDX-License-Identifier: AGPL-3.0-only
// Run with node tests/desktop/widget_checks.mjs. Only synthetic graphs,
// local source assets and a disposable headless profile are used.
import assert from 'node:assert/strict';
import { readFile } from 'node:fs/promises';
import { chromium } from 'playwright-core';

const origin='https://studio.faderweave.invalid';
const browser=await chromium.launch({
  channel:process.env.FW_BROWSER || 'chrome',headless:true,
  args:['--disable-background-networking','--disable-sync','--disable-component-update']
});
try {
  const page=await browser.newPage({viewport:{width:1440,height:900},reducedMotion:'reduce'});
  const errors=[];
  page.setDefaultTimeout(5000);
  page.on('pageerror',e=>errors.push(e.message));
  await page.route('**/*',async route=>{
    const url=new URL(route.request().url());
    if (url.origin!==origin) return route.abort();
    if (url.pathname==='/') return route.fulfill({contentType:'text/html',body:
      '<meta charset="utf-8"><link rel="stylesheet" href="/apps/console/themes.css">'+
      '<link rel="stylesheet" href="/apps/console/style.css"><link rel="stylesheet" href="/apps/studio/studio.css">'});
    if (!/^\/(apps\/(studio|console)|packages\/routes|third_party\/(litegraph|audiorouter))\/[\w-]+\.(mjs|js|css)$/.test(url.pathname))
      return route.abort();
    return route.fulfill({contentType:url.pathname.endsWith('.css')?'text/css':'text/javascript',
      body:await readFile(new URL('../..'+url.pathname,import.meta.url))});
  });
  await page.goto(origin);
  const bad=await page.evaluate(async()=>{
    const {canvasWidget,widgetHeight}=await import('/apps/studio/canvas-widget.mjs');
    const {catalog,createNode,emptyGraph}=await import('/packages/routes/workflow.mjs');
    window.showWidget=(kind,zh=true,options={})=>{
      const node=createNode(emptyGraph(),kind,0,0);
      window.edits=[];
      function draw() {
        const card=canvasWidget({scope:'in2:B1',node,zh,...options,
          action:(...args)=>{ if (card.isConnected) edits.push(args); },
          change:(index,value)=>{
            if (typeof index==='string') node.text=index;
            else if (Array.isArray(index)) node.values=index;
            else node.values[index]=value;
            edits.push(value===undefined?index:[index,value]);
            draw();
          }});
        // Real commits replace the whole board, not just the edited field.
        const board=document.createElement('div');
        board.className='board';
        card.style.left=card.style.top='42px';
        board.append(card);
        const viewport=document.createElement('div');
        viewport.className='viewport';
        viewport.style.height=board.style.height='460px';
        viewport.tabIndex=0;
        viewport.append(board);
        document.body.replaceChildren(viewport);
        viewport.focus();
        return card;
      }
      return draw();
    };
    const failures=[];
    for (const theme of ['daylight','graphite','contrast','amber']) {
      document.documentElement.dataset.theme=theme;
      for (const zh of [true,false]) for (const kind of Object.keys(catalog)) {
        const el=showWidget(kind,zh), rect=el.getBoundingClientRect();
        const ports=[...el.querySelectorAll('.fx-port')];
        if (rect.width!==212 || rect.height!==widgetHeight({kind}) || el.scrollHeight>rect.height ||
            ports.length!==(kind==='note'?0:kind==='mix'?3:2)) failures.push([theme,kind]);
        for (const port of ports) {
          const r=port.getBoundingClientRect(),id=port.dataset.port;
          const x=id==='out'?212:0, y=id==='b'?68:id==='out' && kind==='mix'?57:46;
          if (r.x+r.width/2-rect.x!==x || r.y+r.height/2-rect.y!==y) failures.push([theme,kind,id]);
        }
      }
    }
    const blocked=showWidget('gain',false,{canPanel:false,bypassed:true,blocked:true});
    if (blocked.querySelector('[data-fx-action=panel]') || blocked.querySelector('.fx-state').textContent!=='Output blocked')
      failures.push('Inactive control pad or blocked rack');
    const muted=showWidget('gain',false,{muted:true,bypassed:true,blocked:true});
    if (!muted.querySelector('[data-fx-action=panel]') || muted.querySelector('.fx-state').textContent!=='Node muted')
      failures.push('Node mute precedence');
    showWidget('gain');
    return failures;
  });
  assert.deepEqual(bad,[]);
  const edits=()=>page.evaluate(()=>window.edits);
  const key=value=>page.keyboard.press(value);
  const field=page.locator('[data-fx-param="0"]'), entry=page.locator('[data-fx-number="0"]');
  await field.dblclick();
  await entry.fill('-4.5');
  await key('Enter');
  await key('ArrowUp');
  await key('Enter');
  await entry.fill('500');
  await key('Enter');
  assert.equal(await entry.getAttribute('aria-invalid'),'true');
  await key('Escape');
  await page.locator('.fx-step[data-dir="-1"]').click();
  assert.deepEqual(await edits(),[[0,-4.5],[0,-4],[0,-4.5]]);
  const box=await field.boundingBox();
  await page.mouse.move(box.x+5,box.y+5);
  await page.mouse.down();
  await page.mouse.move(box.x+65,box.y+5);
  assert.notEqual(await field.getAttribute('aria-valuenow'),'-4.5');
  await key('Escape');
  await page.mouse.up();
  assert.equal(await field.getAttribute('aria-valuenow'),'-4.5');
  assert.equal((await edits()).length,3);
  await page.evaluate(()=>showWidget('voiceColor'));
  const xy=await page.locator('.fx-xy').boundingBox();
  await page.mouse.move(xy.x+75,xy.y+30);
  await page.mouse.down();
  await page.mouse.move(xy.x+xy.width+10,xy.y-10);
  assert.equal(await field.getAttribute('aria-valuenow'),'0.5');
  assert.deepEqual(await edits(),[]);
  await page.mouse.up();
  await key('ArrowLeft');
  assert.deepEqual(await edits(),[[0.5,1],[0.499,1]]);
  await page.evaluate(()=>showWidget('note'));
  await page.locator('.fx-note').fill('A <i>tag</i>\u202d');
  await page.locator('button[data-color="blue"]').click();
  assert.deepEqual(await edits(),['A <i>tag</i>',['color','blue']]);

  // The compatibility editor can recover a muted node and cannot open
  // disconnected sends through its Dry button.
  await page.evaluate(async()=>{
    const {mountWorkflow}=await import('/apps/studio/workflow.mjs');
    const {makePreset}=await import('/packages/routes/workflow.mjs');
    const dialog=document.createElement('dialog');
    dialog.id='workflow';
    document.body.replaceChildren(dialog);
    const scope={id:'in2:A1',kind:'send',source:'Input',output:'Output',label:'A1',active:true};
    const api={lang:'en',scope:scope.id,scopes:[scope],graph:makePreset('sixband'),save:()=>true};
    window.dispose=mountWorkflow(dialog,api);
    dialog.showModal();
    api.enter({node:'n2'});
  });
  const wf=id=>page.locator('[data-wf="'+id+'"]').first().click();
  await wf('mute');
  assert.equal(await page.locator('.wf-trace').getAttribute('d'),'');
  await wf('bypass');
  await wf('dry');
  assert.equal(await page.locator('.wf-status').textContent(),'Output blocked');
  assert.equal(await page.locator('.wf-dry').count(),0);
  await page.locator('[data-wf-node="n2"] .wf-pick').click({button:'right'});
  await page.locator('.patch-menu [data-patch=mute]').click();
  assert.equal(await page.locator('.wf-dry').count(),1);
  await page.locator('select[data-wf-input]').first().selectOption('');
  assert.equal(await page.locator('.wf-dry').count(),0);
  await page.evaluate(()=>dispose());
  assert.deepEqual(errors,[]);
  console.log('Canvas widgets, anchors, keyboard focus, gestures, notes and guarded bypass passed.');
} finally {
  await browser.close();
}
