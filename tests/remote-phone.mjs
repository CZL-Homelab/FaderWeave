// SPDX-License-Identifier: AGPL-3.0-only
// No listener, native host or real pairing. Serve only the bundled files and
// simulate the API inside a disposable browser context.
import assert from 'node:assert/strict';
import { mkdir, readFile } from 'node:fs/promises';
import { fileURLToPath } from 'node:url';
import { chromium } from 'playwright-core';
import { checkPhoneTheme } from './themes.mjs';

const origin = 'https://phone.faderweave.invalid';
const output = new URL('../.private/lan-qa/',import.meta.url);
await mkdir(output,{recursive:true});
const files = new Map([
  ['/', ['remote/index.html','text/html']],
  ['/phone.mjs', ['remote/phone.mjs','text/javascript']],
  ['/phone.css', ['remote/phone.css','text/css']],
  ['/theme.js', ['console/theme.js','text/javascript']],
  ['/themes.css', ['console/themes.css','text/css']],
  ['/mark.svg', ['console/mark.svg','image/svg+xml']]
]);

function fixture() {
  const rows = Array.from({length:6},(_,i)=>({
    id:i<4 ? 'in'+(i+1) : 'bus.A'+(i-3), tag:i<4 ? 'IN 0'+(i+1) : 'A'+(i-3), input:i<4,
    label:['主持话筒','电话连线','片头音乐','平板回传','耳机监听','<img src=x onerror=bad>'][i],
    role:['mic','phone','music','tablet','monitor','chat'][i],
    gain:[-6.5,-3,-18,0,-9,12][i], mute:i===2, open:i===2 ? 0 : 1, total:2, writable:i!==1
  }));
  let stream;
  const remote = window.fixture = {
    pairing:{code:'004312',token:'A'.repeat(43)},
    requests:[], view:{type:'view',rows,mode:'probe',revision:4,run:8},
    send(data) {
      const bytes = new TextEncoder().encode(JSON.stringify(data)+'\r\n');
      // Split in the middle of a UTF-8 code point when possible.
      const split = Math.max(2,bytes.findIndex(n=>n>127)+1);
      stream.enqueue(bytes.slice(0,split));
      stream.enqueue(bytes.slice(split));
    }
  };
  window.fetch = async(endpoint,options)=>{
    const data = options.body && JSON.parse(options.body);
    if (options.credentials!=='omit' || options.redirect!=='error' || options.mode!=='same-origin') throw Error('Request options');
    if (endpoint==='/api/v1/pair') {
      if (data.invite!=='A'.repeat(32) || !data.name || options.headers.Authorization) throw Error('Pairing');
      return Response.json(remote.pairing,{status:201});
    }
    if (options.headers.Authorization!=='Bearer '+remote.pairing.token) throw Error('Missing authorization');
    if (endpoint==='/api/v1/events') {
      return new Response(new ReadableStream({start(controller) {
        stream = controller;
        remote.send({type:'pending'});
        const timer = setInterval(()=>remote.send({type:'ping'}),3000);
        options.signal.addEventListener('abort',()=>{ clearInterval(timer); controller.close(); });
      }}));
    }
    if (endpoint==='/api/v1/control') {
      remote.requests.push(data);
      return new Promise(resolve=>{
        remote.reply = (status,changes)=>resolve(Response.json({ok:status===200,seq:data.seq,...changes},{status}));
      });
    }
    if (endpoint==='/api/v1/leave') { remote.left = true; return Response.json({}); }
    throw Error('Unexpected route');
  };
}

const browser = await chromium.launch({
  channel:process.env.FW_BROWSER || 'chrome', headless:true,
  args:['--disable-background-networking','--disable-sync','--disable-component-update']
});
try {
  const page = await browser.newPage({viewport:{width:390,height:844},locale:'zh-CN',hasTouch:true,isMobile:true});
  page.setDefaultTimeout(4000);
  const errors = [];
  page.on('pageerror',e=>errors.push(e.message));
  page.on('console',msg=>{ if (msg.type()==='error') errors.push(msg.text()); });
  await page.route('**/*',async route=>{
    const uri = new URL(route.request().url());
    const file = files.get(uri.pathname);
    if (uri.origin!==origin || !file) {
      errors.push('Unexpected network request');
      return route.abort();
    }
    return route.fulfill({
      contentType:file[1], body:await readFile(new URL('../apps/'+file[0],import.meta.url)),
      headers:{'Content-Security-Policy':"default-src 'self'; object-src 'none'; frame-ancestors 'none'; base-uri 'none'; form-action 'none'"}
    });
  });
  await page.addInitScript(fixture);
  const $ = selector=>page.locator(selector);
  const state = value=>$('body[data-state='+value+']').waitFor();
  const capture = name=>page.screenshot({path:fileURLToPath(new URL('phone-'+name+'.png',output))});
  const action = (cmd,id='in1')=>$('[data-row="'+id+'"] [data-action="'+cmd+'"]');
  async function begin(review=false,changes={}) {
    await page.goto('about:blank');
    // Match the console's cold Chrome navigation budget on shared CI runners.
    // URL cleanup, pairing and controls still use the four-second timeout.
    await page.goto(origin+'/#'+'A'.repeat(32),{timeout:15000});
    await page.waitForURL(origin+'/');
    assert.ok(await $('#invite').isHidden());
    if (review) await capture('pair');
    await page.evaluate(changes=>Object.assign(fixture.pairing,changes),changes);
    await $('#device-name').fill('Demo');
    await $('#pair').tap();
  }
  async function open(review=false) {
    await begin(review);
    await state('pending');
    assert.equal(await $('#code').innerText(),'004312');
    assert.equal(await $('article').count(),0);
    await page.evaluate(()=>fixture.send(fixture.view));
    await state('ready');
    assert.equal(await $('#code').textContent(),'');
    await page.evaluate(()=>fixture.send({type:'meters',revision:4,peaks:[-12,-19,-24,null,-6,-60]}));
    await $('[data-row=in1] meter[value="-12"]').waitFor();
    if (review) await capture('ready');
  }
  const ack = (status=200)=>page.evaluate(status=>fixture.reply(status),status);
  const confirm = ()=>page.evaluate(()=>{
    const {id,value,field} = fixture.requests.at(-1);
    fixture.view.revision++;
    fixture.view.rows.find(r=>r.id===id)[field] = value;
    fixture.send(fixture.view);
  });

  if (process.argv.includes('--previews')) {
    await open();
    const preview=locale=>page.screenshot({path:fileURLToPath(new URL('../docs/images/phone-'+locale+'.png',import.meta.url)),animations:'disabled'});
    await preview('zh');
    await $('#lang').tap();
    await page.evaluate(()=>{
      const labels=['Host mic','Guest call','Intro music','Tablet return'];
      fixture.view.rows.slice(0,4).forEach((row,i)=>row.label=labels[i]);
      fixture.send(fixture.view);
      fixture.send({type:'meters',revision:4,peaks:[-12,-19,-24,null,-6,-60]});
    });
    await page.getByText('Host mic').waitFor();
    await preview('en');
  }
  await open(true);
  const changes=await page.evaluate(async()=>{
    const meter=document.querySelector('[data-row=in1] meter');
    let writes=0;
    const observer=new MutationObserver(items=>{writes+=items.length;});
    observer.observe(meter,{attributes:true});
    for (let i=0;i<64;i++) fixture.send({type:'meters',revision:4,peaks:[-12,-19,-24,null,-6,-60]});
    fixture.send({type:'meters',revision:4,peaks:[-12,-20,-24,null,-6,-60]});
    const until=performance.now()+2000;
    while (!document.querySelector('[data-row=in2] meter[value="-20"]')) {
      if (performance.now()>until) throw Error('Missing final meter frame');
      await new Promise(resolve=>setTimeout(resolve,10));
    }
    observer.disconnect();
    return writes;
  });
  assert.equal(changes,0,'Steady levels produce no meter attribute writes');
  await page.evaluate(()=>{
    Object.defineProperty(document,'hidden',{configurable:true,value:true});
    document.dispatchEvent(new Event('visibilitychange'));
    fixture.send({type:'meters',revision:4,peaks:[-1,-2,-3,null,-6,-60]});
    // This view change is a barrier on the same stream. Control updates
    // still apply, but must not repopulate hidden meter readings.
    fixture.send({...fixture.view,rows:fixture.view.rows.map(row=>row.id==='in1'?{...row,label:'Hidden mic'}:row)});
  });
  await page.getByText('Hidden mic',{exact:true}).waitFor();
  assert.equal(await page.locator('meter[value]').count(),0);
  await page.evaluate(()=>{
    delete document.hidden;
    document.dispatchEvent(new Event('visibilitychange'));
    fixture.send(fixture.view);
    fixture.send({type:'meters',revision:4,peaks:[-12,-19,-24,null,-6,-60]});
  });
  await $('[data-row=in1] meter[value="-12"]').waitFor();
  await $('#lang').tap();
  assert.equal(await $('html').getAttribute('lang'),'en');
  for (const [width,height] of [[320,568],[390,844],[430,932],[768,1024],[1024,768],[1320,900]]) {
    await page.setViewportSize({width,height});
    assert.ok(await page.evaluate(()=>{
      const fits = el=>el.scrollWidth<=el.clientWidth+1;
      const touch = el=>!el.getClientRects().length || Math.min(el.offsetHeight,el.offsetWidth)>=44;
      return fits(document.documentElement) && [...document.querySelectorAll('article,.trim,.actions,nav')].every(fits) &&
        [...document.querySelectorAll('button')].every(touch);
    }),'Layout at '+width);
  }
  assert.ok(await action('mute','in2').isDisabled());
  await action('up').tap();
  assert.deepEqual(await page.evaluate(()=>fixture.requests[0]),
    {seq:1,run:8,revision:4,id:'in1',field:'gain',value:-5.5});
  await confirm();
  await page.waitForFunction(()=>document.querySelector('[data-gain]').textContent.includes('5.5'));
  assert.ok(await action('mute').isDisabled());
  await ack();
  await action('mute').tap();
  await ack(409);
  assert.ok(await action('mute').isDisabled());
  await page.evaluate(()=>fixture.send(fixture.view));
  await $('#notice').waitFor();
  await action('mute').tap();
  await ack();
  await confirm();
  await $('[data-row=in1] [data-action=mute][aria-pressed=true]').waitFor();
  assert.deepEqual(await page.evaluate(()=>fixture.requests.map(item=>item.seq)),[1,2,3]);
  await action('favorite').tap();
  await $('[data-bank=outputs]').tap();
  assert.equal(await $('article img').count(),0);
  assert.ok(await action('up','bus.A2').isDisabled());
  await action('favorite','bus.A1').tap();
  await $('[data-bank=favorites]').tap();
  assert.equal(await $('article').count(),2);
  // Typed negative decimal via real pointer/keyboard events: bus.A2 starts
  // at +12. Open the editor, type 7.5 on the keyboard, flip the sign with
  // the on-screen toggle (numeric keyboards may lack '-'), then Enter must
  // send exactly one gain-set request; mute and other rows stay untouched.
  await $('[data-bank=outputs]').tap();
  const busA3 = $('[data-row="bus.A2"]');
  await busA3.locator('[data-gain]').waitFor();
  assert.match(await busA3.locator('[data-gain] span').textContent(), /\+12\.0/);
  const before = await page.evaluate(()=>({count:fixture.requests.length,
    revision:fixture.view.revision,
    rows:fixture.view.rows.map(r=>({id:r.id,gain:r.gain,mute:r.mute}))}));
  await busA3.locator('[data-gain]').tap();
  const gainEditor = busA3.locator('[data-gain-editor]');
  await gainEditor.waitFor({state:'visible'});
  assert.equal(await gainEditor.inputValue(), '12');
  assert.equal(await busA3.locator('[data-gain-sign]').getAttribute('aria-pressed'), 'false');
  await page.keyboard.press('Control+a');
  await page.keyboard.type('7.5');
  assert.equal(await gainEditor.inputValue(), '7.5');
  const sign = busA3.locator('[data-gain-sign]');
  await sign.waitFor({state:'visible'});
  const signBox = await sign.boundingBox();
  assert.ok(signBox && Math.min(signBox.width, signBox.height) >= 44, 'sign toggle is touch-operable');
  await sign.tap();
  assert.equal(await gainEditor.inputValue(), '-7.5');
  assert.equal(await sign.getAttribute('aria-pressed'), 'true');
  // The toggle is local text editing only: no request may leave before Enter.
  assert.equal(await page.evaluate(()=>fixture.requests.length), before.count,
    'no control request before Enter');
  await page.keyboard.press('Enter');
  await gainEditor.waitFor({state:'hidden'});
  await busA3.locator('[data-gain-sign]').waitFor({state:'hidden'});
  const sent = await page.evaluate(()=>fixture.requests.slice());
  assert.equal(sent.length, before.count + 1, 'exactly one control request');
  assert.deepEqual(sent.at(-1), {seq: before.count + 1, run: 8,
    revision: before.revision, id: 'bus.A2', field: 'gain-set', value: -7.5});
  // confirm() writes by field name; a gain-set lands on row.gain, so apply
  // the authoritative view the same way the Studio host would.
  await page.evaluate(()=>{
    const last = fixture.requests.at(-1);
    fixture.view.revision++;
    fixture.view.rows.find(r=>r.id===last.id).gain = last.value;
    fixture.send(fixture.view);
  });
  await busA3.waitForFunction(()=>document.querySelector('[data-row="bus.A2"] [data-gain] span')?.textContent.includes('−7.5'));
  await ack();
  const after = await page.evaluate(()=>fixture.view.rows.map(r=>({id:r.id,gain:r.gain,mute:r.mute})));
  assert.deepEqual(after, before.rows.map(row=>row.id==='bus.A2' ? {...row, gain:-7.5} : row),
    'only bus.A2 gain changes; every mute and other gain is untouched');
  await $('[data-bank=favorites]').tap();
  await $('#lock').tap();
  assert.ok(await action('mute').isDisabled());
  await checkPhoneTheme(page);
  assert.ok(await action('mute').isDisabled());
  await $('#unlock').tap();
  assert.ok(await action('mute').isEnabled());
  await $('#leave').tap();
  await state('closed');
  assert.equal(await page.evaluate(()=>fixture.left),true);
  assert.equal(await $('article').count(),0);

  for (const changes of [{token:'short'},{code:4312}]) {
    await begin(false,changes);
    await state('closed');
    assert.equal(await $('#code').textContent(),'');
  }
  await open();
  await page.evaluate(()=>{
    fixture.view.revision++;
    fixture.view.rows.reverse();
    fixture.send(fixture.view);
    fixture.send({type:'meters',revision:5,peaks:[null,null,null,null,-20,-7]});
  });
  await $('[data-row=in1] meter[value="-7"]').waitFor();
  assert.ok(await action('mute').isEnabled());
  assert.ok(await action('mute','in2').isDisabled());
  await page.evaluate(()=>fixture.send({type:'meters',revision:5,peaks:Array(6).fill(null),voiceKeys:3}));
  await state('closed');
  assert.equal(await $('article').count(),0);
  for (const change of [{run:9},{revision:0},{duckReduction:5},{row:{total:9}},
      {row:{tag:'IN 01'}},{row:{role:['phone']}},{row:{writable:true}}]) {
    await open();
    await page.evaluate(({row,...view})=>{
      Object.assign(fixture.view.rows[1],row);
      fixture.send({...fixture.view,...view});
    },change);
    await state('closed');
    assert.equal(await $('article').count(),0);
    assert.equal(await page.evaluate(()=>fixture.requests.length),0);
  }
  for (const changes of [{ok:true},{seq:2}]) {
    await open();
    await action('mute').tap();
    await page.evaluate(changes=>{
      fixture.send(fixture.view);
      fixture.reply(409,changes);
    },changes);
    await state('closed');
    assert.equal(await page.evaluate(()=>fixture.requests.length),1);
  }
  await open();
  await action('down').tap();
  await ack(401);
  await state('closed');
  assert.equal(await page.evaluate(()=>fixture.requests.length),1);
  await open();
  await page.evaluate(()=>{
    const now = Date.now;
    Date.now = ()=>now()+8050;
    document.dispatchEvent(new Event('visibilitychange'));
  });
  await state('closed');
  assert.equal(await $('article').count(),0);
  assert.deepEqual(errors,[]);
  console.log('Phone pairing, meter stream, control acknowledgements, lock, revocation and responsive layout passed.');
} finally { await browser.close(); }
