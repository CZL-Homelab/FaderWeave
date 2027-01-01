// SPDX-License-Identifier: AGPL-3.0-only
import assert from 'node:assert/strict';

async function measureMute(pad) {
  const timings = await pad.evaluate(async()=>{
    const samples = [];
    for (let i=0;i<22;i++) {
      const button = ()=>document.querySelector('[data-cmd=mute]');
      const state = button().getAttribute('aria-pressed');
      const start = performance.now();
      button().click();
      do {
        await new Promise(resolve=>requestAnimationFrame(resolve));
        if (performance.now()-start>2000) throw Error('No mute confirmation');
      } while (button().getAttribute('aria-pressed')===state);
      if (i>=2) samples.push(performance.now()-start);
    }
    return samples.sort((a,b)=>a-b);
  });
  console.log('Headless click to confirmed mute, 20 samples, p95 ms',timings[18].toFixed(1));
}

// The simulator acknowledges only window state. All validation and layout
// storage run in the actual embedded Studio and control pad resources.
export async function checkPanel({browser,create,click,screenshot}) {
  const context = await browser.newContext({reducedMotion:'reduce',locale:'zh-CN'});
  const page = await create({context});
  const pad = await create({context,padOwner:page});
  const press = selector=>pad.locator(selector).click();
  const wait = selector=>pad.waitForSelector(selector);
  const edit = async()=>{
    await press('[data-panel=edit]');
    await wait('#source');
  };
  const add = async(id,field)=>{
    await pad.selectOption('#source',id);
    await pad.selectOption('#kind',field);
    await press('[data-edit=add]');
  };
  const save = async()=>{
    await press('[data-panel=save]');
    await wait('[data-panel=edit]');
  };
  const sizes = async(width,height,fit=false)=>{
    await pad.setViewportSize({width,height});
    const problems = await pad.evaluate(fit=>{
      const root = document.documentElement;
      const issues = [...document.querySelectorAll('button,select')].filter(el=>el.offsetWidth &&
        (el.offsetWidth<44 || el.offsetHeight<44 || (el.tagName==='BUTTON' && el.scrollWidth>el.clientWidth+2)))
        .map(el=>el.id || el.textContent.trim());
      if (root.scrollWidth>innerWidth || (fit && root.scrollHeight>innerHeight))
        issues.push([innerWidth,innerHeight,root.scrollWidth,root.scrollHeight]);
      return issues;
    },fit);
    assert.deepEqual(problems,[]);
  };
  const edits = ()=>page.evaluate(()=>window.traffic.filter(m=>m.action==='mix').length);
  const watch = ()=>page.evaluate(()=>window.deckWatch);
  const mute = '[data-field=mute] [data-cmd=mute]';
  const visibility = hidden=>pad.evaluate(hidden=>{
    Object.defineProperty(document,'hidden',{configurable:true,value:hidden});
    document.dispatchEvent(new Event('visibilitychange'));
  },hidden);
  await click(page,'rehearse');
  await wait('body[data-mode=probe] article');
  const before = await edits();
  await press('[data-id=in1] [data-cmd=favorite]');
  await press('[data-bank=panel]');
  await edit();
  await press('[data-edit=stars]');
  await add('in1','mute');
  await wait('#notice');
  assert.equal(await pad.locator('li').count(),1);
  await press('[data-edit=remove]');
  await press('[data-edit=undo]');
  // A minimize can lose the confirmation. Never replay an unacknowledged
  // save or accept controls using the snapshot from before the window hid.
  await pad.evaluate(()=>{
    const send = window.control;
    window.control = msg=>{
      if (msg === 'ready') { window.control = send; return send(msg); }
      window.lost = (window.lost || 0)+1;
    };
  });
  await press('[data-panel=save]');
  await wait('main[inert]');
  await visibility(true);
  await page.evaluate(()=>window.respond('control:off'));
  await visibility(false);
  await wait('body:not([inert]) main:not([inert]) #source');
  assert.equal(await pad.locator('li').count(),1);
  assert.equal(await pad.evaluate(()=>window.lost),1);
  await click(page,'lang');
  await pad.waitForFunction(()=>document.querySelector('#kind option').textContent==='Mute');
  await click(page,'lang');
  await pad.waitForFunction(()=>document.querySelector('#kind option').textContent==='静音');
  await save();
  assert.equal(await edits(),before);
  assert.equal(await watch(),false);
  await press('#pin');
  await press('#compact');
  await wait('body.pinned.compact');
  await sizes(230,144,true);
  await sizes(300,185,true);
  await screenshot(pad,'panel-single');
  if (process.argv.includes('--panel-bench')) {
    await measureMute(pad);
    await context.close();
    return;
  }
  await press('#lock');
  await wait('main[inert]');
  await pad.locator(mute).evaluate(el=>el.click());
  await press('#lock');
  await wait('main:not([inert])');
  assert.equal(await edits(),before);
  await pad.locator(mute).press('Space');
  await wait(mute+'[aria-pressed=true]');
  assert.equal(await edits(),before+1);
  await click(page,'undo');
  await wait(mute+'[aria-pressed=false]');
  await press('#compact');
  await sizes(320,640);
  await edit();
  await add('in2','gain');
  await add('bus.A2','peak');
  await press('li:nth-child(3) [data-edit=earlier]');
  await press('li:nth-child(3) [data-edit=readOnly]');
  const firstTitle=pad.locator('li[data-pos="0"] .binding strong');
  // The fixed tools must never cover a scrolled editor or its drag handle.
  assert.ok(await pad.evaluate(()=>document.querySelector('main').getBoundingClientRect().top>=
    document.querySelector('header').getBoundingClientRect().bottom));
  await firstTitle.dragTo(pad.locator('li[data-pos="2"] .binding strong'));
  assert.match(await firstTitle.textContent(),/峰值/);
  await press('[data-edit=undo]');
  assert.match(await firstTitle.textContent(),/静音/);
  await pad.selectOption('#flow','grid');
  await sizes(320,640);
  await sizes(394,790);
  await screenshot(pad,'panel-edit');
  await save();
  await wait('.grid .peak');
  assert.equal(await watch(),true);
  assert.equal(await pad.locator('[data-cmd=up]').count(),0);
  assert.deepEqual(await pad.locator('.quick').evaluateAll(els=>els.map(el=>el.dataset.field)),['mute','peak','gain']);
  await edit();
  await press('li:nth-child(3) [data-edit=readOnly]');
  await save();
  await press('[data-cmd=up]');
  // Gain cards now render an editable input instead of a read-only output;
  // one +1 step moves in2 from -6 to -5.
  await pad.waitForFunction(()=>document.querySelector('[data-gain-entry]')?.value==='-5');
  const frame = ()=>page.evaluate(()=>window.respond({type:'levels',run:1,resyncs:0,
    values:Array.from({length:9},(_,i)=>[-8-i,-30,false])}));
  await frame();
  await pad.locator('.peak span').filter({hasText:'14.0 dBFS'}).waitFor();
  await screenshot(pad,'panel-three');
  await visibility(true);
  await page.evaluate(()=>window.respond('control:off'));
  await frame();
  assert.equal(await pad.locator('.peak span').textContent(),'无数据');
  await visibility(false);
  await wait('body:not([inert]) .peak');
  await frame();
  await pad.locator('.peak span').filter({hasText:'14.0 dBFS'}).waitFor();
  await pad.locator('.peak span').filter({hasText:'无数据'}).waitFor();
  await frame();
  await pad.locator('.peak span').filter({hasText:'14.0 dBFS'}).waitFor();
  const lastEdit = await edits();
  await press('[data-layout="1"]');
  await wait('[data-layout="1"][aria-pressed=true]');
  assert.equal(await pad.locator('article').count(),0);
  await edit();
  await add('in2','mute');
  await press('[data-panel=cancel]');
  await wait('[data-panel=edit]');
  assert.equal(await pad.locator('article').count(),0);
  await edit();
  await add('in2','mute');
  await add('bus.A1','peak');
  await add('bus.A2','stereo');
  await pad.selectOption('#flow','row');
  await save();
  await wait('main.row .stereo');
  await sizes(320,640);
  const atEnd=()=>pad.evaluate(()=>{
    const main=document.querySelector('main');
    return main.scrollLeft>0 && main.scrollLeft+main.clientWidth>=main.scrollWidth-1;
  });
  await pad.evaluate(()=>{ document.querySelector('main').scrollLeft=10000; });
  assert.ok(await atEnd());
  await press('#lock');
  await wait('main.row[inert]');
  await pad.locator('[data-layout="0"]').evaluate(el=>el.click());
  assert.ok(await atEnd());
  await press('#lock');
  await wait('main.row:not([inert])');
  await press('[data-layout="0"]');
  await wait('main.grid .peak');
  await press('[data-layout="1"]');
  await wait('main.row .stereo');
  assert.ok(await atEnd());
  await sizes(840,380);
  await frame();
  await pad.locator('.stereo span').filter({hasText:'14.0 dBFS'}).waitFor();
  assert.ok(await pad.evaluate(()=>new Set([...document.querySelectorAll('.quick')].map(el=>el.offsetTop)).size===1 &&
    document.querySelector('main').scrollWidth<=innerWidth));
  await screenshot(pad,'panel-row');
  await press('[data-layout="0"]');
  await wait('main.grid .peak');
  await press('#pin');
  await wait('#pin[aria-pressed=false]');
  await click(page,'lang');
  await wait('html[lang=en]');
  await sizes(320,640);
  await edit();
  await sizes(320,640);
  await press('[data-panel=cancel]');
  await wait('.peak');
  await sizes(704,460);
  await frame();
  await screenshot(pad,'panel-en');
  assert.equal(await edits(),lastEdit);
  await press('[data-bank=inputs]');
  await wait('article [data-cmd=favorite]');
  await click(page,'stop-engine');
  await wait('[data-mode=idle]');
  await click(page,'rehearse');
  await wait('[data-mode=probe] article');
  await press('[data-bank=panel]');
  await wait('.peak');
  assert.equal(await pad.locator('article').count(),3);
  await click(page,'stop-engine');
  await wait('[data-mode=idle]');
  assert.equal(await pad.locator('article').count(),0);
  // A different synthetic template reuses the slot numbers. All old cards
  // must remain disabled until a particular binding is explicitly replaced.
  await click(page,'probe');
  await wait('[data-mode=probe] article');
  await press('[data-bank=panel]');
  await wait('.missing');
  assert.equal(await pad.locator('.missing').count(),3);
  assert.match(await pad.locator('.missing').first().textContent(),/Edit|编辑/);
  assert.equal(await pad.locator('main button').count(),0);
  await edit();
  await pad.selectOption('li:first-child [data-edit=bind]','in3');
  await save();
  await wait('[data-id=in3] [data-cmd=mute]');
  assert.equal(await pad.locator('.missing').count(),2);
  assert.equal(await watch(),false);
  await click(page,'stop-engine');
  await wait('[data-mode=idle]');
  await page.evaluate(()=>window.respond('control:off'));
  await context.close();
}

// Exercise the Inspector shortcut with a cold pad. The recording host and
// its frame clock are synthetic. No file picker or audio endpoint is used.
export async function checkNodePanel({browser,create,click,screenshot}) {
  const context=await browser.newContext({reducedMotion:'reduce',locale:'zh-CN'});
  const page=await create({context});
  await click(page,'probe');
  await page.locator('.strip[data-id="in2"] .strip-head').click();
  await click(page,'panel-pick');
  assert.ok(await page.evaluate(()=>window.padRequested));
  const pad=await create({context,padOwner:page});
  const press=selector=>pad.locator(selector).click();
  const at=field=>pad.locator(`article[data-field="${field}"]`);
  const add=async(id,field)=>{
    await pad.selectOption('#source',id);
    await pad.selectOption('#kind',field);
    await press('[data-edit=add]');
  };
  await pad.waitForSelector('#source');
  assert.equal(await pad.inputValue('#source'),'in2');
  for (const [id,field] of [
    ['in2','stereo'],['in2','clip'],['bus.A1','clip'],['in2:A1','send'],
    ['bus.A1','effects'],['studio','record'],['studio','keys'],['studio','load']
  ]) await add(id,field);
  assert.ok(await pad.isDisabled('[data-edit=add]'));
  assert.equal(await pad.locator('[data-edit=readOnly]:disabled:checked').count(),8);
  await pad.selectOption('#flow','grid');
  await press('[data-panel=save]');
  await at('load').waitFor();
  const loadRequests=()=>page.evaluate(()=>window.traffic.filter(m=>m.action==='panelLoad').map(m=>m.enabled));
  assert.deepEqual(await loadRequests(),[true]);
  assert.equal(await pad.locator('main button').count(),0);
  assert.equal(await page.evaluate(()=>window.traffic.some(m=>m.action==='mix'||m.action==='record')),false);
  const frame=(mask=2)=>page.evaluate(fullScale=>window.respond({
    type:'levels',run:1,resyncs:0,workerLoad:7.5,fullScale,
    values:Array.from({length:6},(_,i)=>[i===1?0:-8-i,-24-i,i===4])
  }),mask);
  await frame();
  const expectText=(field,words)=>at(field).filter({hasText:words}).first().waitFor();
  await expectText('stereo','−25.0 dBFS');
  await expectText('stereo','0.0 dBFS');
  await expectText('clip','采样触顶');
  await expectText('clip','已限幅');
  await expectText('load','7.5 %');
  await expectText('record','就绪');
  await expectText('send','已通');
  await page.locator('.strip[data-id="in2"] .mute').click();
  await expectText('send','被阻断');
  await page.locator('.strip[data-id="in2"] .mute').click();
  await expectText('send','已通');
  await click(page,'workflow');
  const wf=key=>page.locator(`[data-wf="${key}"]`).first().click();
  await page.selectOption('#wf-scope','bus.A1');
  await page.selectOption('#wf-preset','stream');
  await wf('preset');
  await wf('recorder');
  await wf('rec-start');
  const reply=(phase,frames)=>page.evaluate(data=>window.respond(data),
    {type:'record',run:1,slot:0,phase,frames,reason:'none'});
  await reply('recording',48000*73);
  await expectText('record','00:01:13');
  await expectText('record','录音中');
  await pad.waitForFunction(()=>!document.querySelector('[data-field=effects]').textContent.includes('无处理器'));
  await pad.setViewportSize({width:602,height:754});
  await frame();
  await pad.mouse.move(0,0);
  await screenshot(pad,'panel-status');
  await press('#lock');
  await pad.waitForSelector('main[inert]');
  await reply('recording',48000*74);
  await expectText('record','00:01:14');
  await expectText('load','无数据');
  await expectText('stereo','无数据');
  await expectText('clip','无数据');
  await frame(2|16);
  await expectText('clip','采样触顶 · 已限幅');
  await expectText('load','7.5 %');
  await reply('saved',48000*75);
  await expectText('record','已保存');
  assert.equal(await page.evaluate(()=>window.traffic.filter(m=>m.action==='record').length),1);
  await wf('close');
  await press('#lock');
  await pad.waitForSelector('main:not([inert])');
  await click(page,'lang');
  await pad.waitForSelector('html[lang=en]');
  await pad.setViewportSize({width:320,height:640});
  await expectText('record','Saved');
  assert.ok(await pad.evaluate(()=>document.documentElement.scrollWidth<=innerWidth));
  await press('[data-panel=edit]');
  await pad.waitForSelector('#source');
  assert.ok(await pad.evaluate(()=>document.documentElement.scrollWidth<=innerWidth));
  await press('[data-panel=cancel]');
  await at('load').waitFor();
  await click(page,'stop-engine');
  await pad.waitForSelector('[data-mode=idle]');
  assert.deepEqual(await loadRequests(),[true,false,true,false]);
  assert.equal(await page.evaluate(()=>window.traffic.some(m=>m.action==='devices')),false);
  await context.close();
}

export async function checkProcessorPanel({browser,create,click,screenshot}) {
  const context=await browser.newContext({reducedMotion:'reduce',locale:'zh-CN'});
  const page=await create({context});
  const wf=key=>page.locator('[data-wf="'+key+'"]').first().click();
  const band=id=>page.locator('[data-wf-band="'+id+'"]').click();
  const change=async(i,value)=>{
    const input=page.locator('[data-wf-number="'+i+'"]');
    await input.fill(String(value));
    await input.blur();
  };
  await click(page,'probe');
  await click(page,'workflow');
  await page.selectOption('#wf-scope','bus.A1');
  await page.selectOption('#wf-preset','sixband');
  await wf('preset');
  await band('n3');
  const before=await page.evaluate(()=>window.traffic.length);
  await wf('panel');
  assert.ok(await page.evaluate(()=>window.padRequested));
  const pad=await create({context,padOwner:page});
  const press=selector=>pad.locator(selector).click();
  const wait=selector=>pad.waitForSelector(selector);
  const showing=text=>pad.locator('article.parameter').filter({hasText:text}).first().waitFor();
  await wait('#source');
  assert.match(await pad.locator('#source option:checked').textContent(),/A1 · n3 · 参数均衡/);
  await pad.fill('#panel-search','nothing "><img>');
  assert.ok(await pad.isDisabled('#source') && await pad.isDisabled('#kind') && await pad.isDisabled('[data-edit=add]'));
  await pad.fill('#panel-search','A1 n3 EQ');
  assert.equal(await pad.locator('#source option').count(),1);
  assert.match(await pad.locator('#source option:checked').textContent(),/A1 · n3 · 参数均衡/);
  assert.equal(await pad.locator('#kind option').count(),3);
  for (const field of ['param0','param1']) {
    await pad.selectOption('#kind',field);
    await press('[data-edit=add]');
  }
  assert.equal(await pad.locator('[data-edit=readOnly]:disabled:checked').count(),2);
  await press('[data-panel=save]');
  await showing('620 Hz');
  assert.equal(await pad.locator('main button:not([data-locate])').count(),0);
  const locate=i=>pad.locator('[data-field=param'+i+'] [data-locate]');
  async function destination(index,count) {
    await page.waitForFunction(({index,count})=>window.panelReveals===count &&
      document.querySelector('#wf-scope').value==='bus.A1' &&
      document.querySelector('.wf-selected[data-wf-node]')?.dataset.wfNode==='n3' &&
      document.activeElement.querySelector('[data-wf-number]')?.dataset.wfNumber===String(index),{index,count});
  }
  await band('n4');
  await locate(1).press('Enter');
  await destination(1,1);
  await page.keyboard.press('ArrowUp');
  const pending=page.locator('[data-wf-number="1"]');
  await pending.fill('3');
  await locate(0).click();
  await pad.locator('#notice').filter({hasText:'完成当前编辑'}).waitFor();
  assert.equal(await page.evaluate(()=>window.panelReveals),1);
  assert.equal(await pending.inputValue(),'3');
  await pending.fill('0');
  await pending.blur();
  await wf('close');
  await page.click('#appearance');
  await locate(0).click();
  await pad.locator('#notice').filter({hasText:'完成当前编辑'}).waitFor();
  assert.equal(await page.evaluate(()=>window.panelReveals),1);
  await page.keyboard.press('Escape');
  await locate(0).click();
  await destination(0,2);
  await press('#lock');
  await wait('[data-locate]:disabled');
  await locate(0).evaluate(el=>el.click());
  await press('#lock');
  await wait('main:not([inert])');
  assert.equal(await page.evaluate(()=>window.panelReveals),2);
  await page.selectOption('#wf-scope','in1:A1');
  await locate(1).click();
  await destination(1,3);
  await screenshot(page,'panel-destination');
  assert.equal(await page.evaluate(()=>window.traffic.length),before);
  assert.equal(await page.evaluate(()=>window.deckWatch),false);
  await change(1,4);
  await showing('4 dB');
  await wf('earlier');
  await showing('620 Hz');
  await wf('arrange');
  await band('n3');
  await wf('bypass');
  await showing('节点旁通');
  await wf('dry');
  await showing('整链旁通');
  await wf('wet');
  await wf('bypass');
  await showing('设定值');
  await pad.setViewportSize({width:320,height:640});
  await screenshot(pad,'panel-processor');
  await press('#compact');
  await wait('body.compact');
  await pad.setViewportSize({width:230,height:144});
  assert.ok(await pad.evaluate(()=>document.documentElement.scrollWidth<=innerWidth &&
    [...document.querySelectorAll('[data-locate]')].every(el=>el.offsetWidth>=44 && el.offsetHeight>=44)));
  await press('#compact');
  await pad.setViewportSize({width:320,height:640});
  await page.evaluate(()=>window.respond('control:off'));
  await pad.reload();
  await showing('4 dB');
  await locate(1).click();
  await destination(1,4);
  await wf('delete');
  await wait('.missing');
  assert.equal(await pad.locator('[data-locate]').count(),0);
  assert.match(await pad.locator('.missing').first().textContent(),/原节点已失效/);
  await press('#lock');
  await wait('main[inert]');
  assert.match(await pad.locator('.missing').first().textContent(),/先解锁/);
  await press('#lock');
  await wait('main:not([inert])');
  await screenshot(pad,'panel-expired');
  await page.locator('#wf-search').fill('eq');
  await page.locator('[data-wf-add=eq]').click();
  await page.locator('[data-wf-node="n3"]').waitFor();
  await change(1,7);
  await press('[data-panel=edit]');
  await wait('#source');
  const bindings=pad.locator('select[data-edit=bind]');
  assert.equal(await bindings.nth(0).inputValue(),'');
  assert.equal(await bindings.nth(1).inputValue(),'');
  const option=bindings.nth(1).locator('option:enabled').filter({hasText:'A1 · n3'});
  await bindings.nth(1).selectOption(await option.getAttribute('value'));
  await press('[data-panel=save]');
  await showing('7 dB');
  assert.equal(await pad.locator('.missing').count(),1);
  const count=await page.evaluate(()=>window.traffic.length);
  await page.locator('[data-rack=copy]').click();
  await page.locator('[data-rack=paste]').click();
  await wait('.missing + .missing');
  assert.equal(await page.evaluate(()=>window.traffic.length),count);
  await wf('undo');
  await showing('7 dB');
  await wf('redo');
  await wait('.missing + .missing');
  await wf('undo');
  await showing('7 dB');
  await wf('close');
  await click(page,'lang');
  await showing('View only');
  assert.ok(await pad.evaluate(()=>document.documentElement.scrollWidth<=innerWidth));
  assert.equal(await pad.locator('[data-locate]').count(),1);
  await press('[data-layout="1"]');
  await wait('[data-layout="1"][aria-pressed=true]');
  assert.equal(await pad.locator('[data-locate]').count(),0);
  await press('[data-layout="0"]');
  await locate(1).click();
  await destination(1,5);
  await wf('close');
  await click(page,'stop-engine');
  await wait('[data-mode=idle]');
  await click(page,'probe');
  await wait('[data-mode=probe]');
  await press('[data-bank=panel]');
  await wait('.missing');
  assert.equal(await pad.locator('.missing').count(),2);
  assert.equal(await pad.locator('[data-locate]').count(),0);
  assert.equal(await page.evaluate(()=>window.panelReveals),5);
  assert.equal(await page.evaluate(()=>window.traffic.some(m=>['devices','panelLoad','record'].includes(m.action))),false);
  await context.close();
}

export async function checkPanelPair({browser,create,click,screenshot,rehearseWithPhone}) {
  const context=await browser.newContext({reducedMotion:'reduce',locale:'zh-CN'});
  const page=await create({context});
  await click(page,'probe');
  await click(page,'deck');
  const first=await create({context,padOwner:page});
  await first.click('[data-bank=panel]');
  async function add(pad,fields) {
    await pad.click('[data-panel=edit]');
    for (const [id,field] of fields) {
      await pad.selectOption('#source',id);
      await pad.selectOption('#kind',field);
      await pad.click('[data-edit=add]');
    }
    await pad.click('[data-panel=save]');
    await pad.waitForSelector('article.quick');
  }
  await add(first,[['in1','mute'],['studio','load']]);
  await first.click('#lock');
  await first.waitForSelector('main[inert]');
  await first.click('#pin');
  await first.click('#peer');
  assert.ok(await first.evaluate(()=>window.peerRequested));
  const second=await create({context,padOwner:page,second:true});
  await second.waitForSelector('[data-panel=edit]');
  assert.equal(await second.locator('article').count(),0);
  assert.equal(await second.getAttribute('#pin','aria-pressed'),'false');
  assert.equal(await second.getAttribute('#lock','aria-pressed'),'false');
  await second.click('[data-layout="2"]');
  await second.waitForSelector('[data-layout="2"][aria-pressed=true]');
  await add(second,[['in3','mute'],['studio','load']]);
  await second.click('[data-panel=edit]');
  const short=second.locator('li:first-child [data-edit=short]');
  await short.fill('<img>');
  assert.ok(await second.isDisabled('[data-panel=save]'));
  await short.fill('伴奏');
  assert.ok(await second.isEnabled('[data-panel=save]'));
  await second.click('[data-edit=undo]');
  assert.equal(await short.inputValue(),'');
  await short.fill('伴奏');
  await second.selectOption('li:first-child [data-edit=size]','l');
  await second.selectOption('li:last-child [data-edit=size]','s');
  await screenshot(second,'pair-editor');
  await second.click('[data-panel=save]');
  await second.waitForSelector('[data-id=in3][data-size=l]');
  assert.equal(await second.locator('[data-id=in3] .caption strong').textContent(),'伴奏');
  assert.match(await second.locator('[data-id=in3] .caption small').textContent(),/03/);
  assert.equal(await second.locator('[data-size=s][data-field=load]').count(),1);
  assert.ok(await second.evaluate(()=>document.querySelector('[data-size=l]').offsetHeight >
    document.querySelector('[data-size=s]').offsetHeight));
  const loads=()=>page.evaluate(()=>window.traffic.filter(m=>m.action==='panelLoad').map(m=>m.enabled));
  assert.deepEqual(await loads(),[true]);
  const changes=()=>page.evaluate(()=>window.traffic.filter(m=>m.action==='mix').length);
  const start=await changes();
  await first.locator('[data-cmd=mute]').evaluate(el=>el.click());
  await second.click('[data-cmd=mute]');
  await second.waitForSelector('[data-cmd=mute][aria-pressed=true]');
  assert.equal(await changes(),start+1);
  assert.equal(await first.getAttribute('[data-cmd=mute]','aria-pressed'),'false');
  assert.equal(await first.getAttribute('#lock','aria-pressed'),'true');
  assert.equal(await first.getAttribute('#pin','aria-pressed'),'true');
  await second.setViewportSize({width:320,height:640});
  assert.ok(await second.evaluate(()=>document.documentElement.scrollWidth<=innerWidth));
  await second.click('#compact');
  await second.waitForSelector('body.compact');
  assert.equal(await first.locator('body.compact').count(),0);
  await second.setViewportSize({width:230,height:144});
  assert.ok(await second.evaluate(()=>document.documentElement.scrollWidth<=innerWidth));
  if (process.argv.includes('--pair-bench')) await measureMute(second);
  await second.click('#compact');
  await second.waitForSelector('body:not(.compact)');
  await second.setViewportSize({width:340,height:640});
  // One synthetic producer for both pads. A single sample can miss the
  // 100 ms throttle or expire while the other WebView is settling.
  const feed=await page.evaluate(()=>{
    const sample={type:'levels',run:window.activeRun,resyncs:0,workerLoad:7.25,
      values:Array.from({length:6},()=>[-10,-15,false])};
    let remaining=32;
    const timer=setInterval(()=>{
      window.respond(sample);
      if (!--remaining) clearInterval(timer);
    },125);
    return timer;
  });
  const readings=hasText=>Promise.all([first,second].map(pad=>
    pad.locator('[data-field=load] .peak').filter({hasText}).waitFor()));
  try {
    await readings('7.3 %');
    await screenshot(first,'pair-first');
    await screenshot(second,'pair-second');
  } finally {
    await page.evaluate(timer=>clearInterval(timer),feed);
  }
  await readings('无数据');
  await page.evaluate(()=>window.respond('control2:off'));
  assert.deepEqual(await loads(),[true]);
  await second.reload();
  await second.waitForSelector('[data-layout="2"][aria-pressed=true]');
  await second.waitForSelector('[data-id=in3] [aria-pressed=true]');
  assert.equal(await second.locator('[data-size=l] .caption strong').textContent(),'伴奏');
  await first.waitForSelector('[data-layout="0"][aria-pressed=true]');
  assert.equal(await first.locator('[data-id=in3]').count(),0);
  await page.evaluate(()=>window.respond('control:off'));
  await second.click('[data-layout="0"]');
  await second.waitForSelector('[data-layout="0"][aria-pressed=true]');
  assert.equal(await second.locator('article').count(),0);
  assert.deepEqual(await loads(),[true,false]);
  await page.evaluate(()=>window.respond('control:ready'));
  await first.waitForSelector('main[inert]');
  await click(page,'stop-engine');
  for (const pad of [first,second]) await pad.waitForSelector('[data-mode=idle]');
  assert.deepEqual(await loads(),[true,false,true,false]);
  await click(page,'probe');
  await second.waitForSelector('[data-mode=probe]');
  await second.click('[data-layout="2"]');
  await second.waitForSelector('[data-id=in3][data-size=l]');
  await second.click('[data-panel=edit]');
  await second.selectOption('li:first-child [data-edit=bind]','in2');
  assert.equal(await short.inputValue(),'');
  await second.click('[data-panel=save]');
  await second.waitForSelector('[data-id=in2][data-size=l]');
  assert.doesNotMatch(await second.locator('main').textContent(),/伴奏/);
  await click(page,'stop-engine');
  await checkGuestPads({page,first,second,add,click,screenshot,rehearseWithPhone});
  await context.close();
}

// Reuse the two open pads across Silent test → Interview. Slot in2 now
// identifies the phone guest, not the source bound by the preceding test.
async function checkGuestPads({page,first,second,add,click,screenshot,rehearseWithPhone}) {
  const pads=[first,second];
  for (const pad of pads) await pad.waitForSelector('[data-mode=idle]');
  const remote=await rehearseWithPhone(page);
  await page.keyboard.press('Escape');
  for (const pad of pads) await pad.waitForSelector('[data-mode=probe]');
  const start=await page.evaluate(()=>window.traffic.find(m=>m.action==='start' && m.run===window.activeRun));
  assert.ok(start.probe && start.rehearsal);
  assert.equal(remote.run,start.run);
  async function phoneMute(seq,revision,id,value,ok) {
    const {send,last,device,epoch,run}=remote;
    await send({type:'edit',device,epoch,run,revision,seq,id,field:'mute',value,time:Date.now()});
    const ack=await last('ack');
    assert.equal(ack.seq,seq);
    assert.equal(ack.ok,ok);
  }
  const traffic=action=>page.evaluate(action=>window.traffic.filter(m=>m.run===window.activeRun &&
    m.action===action),action);
  await second.click('[data-layout="2"]');
  await second.waitForSelector('.missing');
  assert.equal(await second.locator('[data-cmd=mute]').count(),0);
  await first.click('[data-bank=panel]');
  for (const pad of pads) {
    await pad.click('[data-layout="1"]');
    await pad.waitForSelector('[data-layout="1"][aria-pressed=true]');
    await add(pad,[['in2','mute'],['studio','load']]);
  }
  await first.click('#lock');
  await first.waitForSelector('main[inert]');
  await click(page,'audition-open');
  await page.selectOption('.audition [data-candidate]','submix');
  const root=page.locator('.audition');
  const row={original:-22,trim:-2,matched:-24,peak:-6,latency:0};
  const respond=data=>page.evaluate(data=>window.respond(data),data);
  async function prepare(listener,excluded,revision,keys) {
    await root.locator('[data-listener]').selectOption(String(listener));
    assert.deepEqual(await root.locator('[data-excluded]').evaluateAll(items=>items.map(e=>e.dataset.fader)),
      [String(listener-2),'3']);
    await root.locator('[data-duck]').check();
    await click(page,'audition-prepare');
    const msg=(await traffic('audition')).at(-1);
    assert.equal(msg.op,'prepare');
    assert.equal(msg.revision,revision);
    assert.equal(msg.submix.listener,listener);
    assert.equal(msg.submix.protect,false);
    assert.equal(msg.submix.duck,true);
    assert.equal('voiceKeys' in msg.submix,false);
    const programme={listener,excluded,input:-8,output:-8,reduction:0,voiceKeys:keys,duckReduction:6};
    return {type:'audition',state:'ready',run:start.run,id:msg.id,frames:144000,side:2,
      bars:Array(48).fill(100),rows:[row,row,{...row,programme}]};
  }
  const tablet=await prepare(4,12,0,3);
  await respond(tablet);
  await root.locator('[data-duck-result]').waitFor();
  await first.locator('[data-cmd=mute]').evaluate(el=>el.click());
  assert.equal(await root.getAttribute('data-state'),'ready');
  assert.deepEqual(await traffic('mix'),[]);
  await second.click('[data-cmd=mute]');
  for (const pad of pads) await pad.waitForSelector('[data-id=in2] [data-cmd=mute][aria-pressed=true]');
  await page.waitForSelector('.audition[data-state=changed]');
  const changes=await traffic('mix');
  assert.equal(changes.length,1);
  assert.deepEqual(changes[0].plan.sends,start.plan.sends.map((pair,i)=>i>=4 && i<8 ? [0,0] : pair));
  const muted=await remote.last('view');
  assert.ok(muted.revision>remote.view.revision && muted.rows.find(r=>r.id==='in2').mute);
  assert.deepEqual(Object.keys(muted).sort(),['epoch','lang','mode','revision','rows','run','type']);
  await phoneMute(1,remote.view.revision,'in2',false,false);
  await phoneMute(2,muted.revision,'in3',true,false);
  assert.equal((await traffic('mix')).length,1);
  await respond(tablet);
  assert.equal(await root.locator('.submix-results').count(),0);
  assert.equal(await root.locator('[data-duck-result]').count(),0);
  // The old phone key is no longer eligible on the tablet after the mute.
  const stale=await prepare(4,12,1,3);
  await respond(stale);
  assert.equal(await root.getAttribute('data-state'),'invalid');
  await respond(await prepare(4,12,1,1));
  await root.locator('[data-duck-result]').waitFor();
  const phone=await prepare(3,10,1,5);
  await respond(tablet);
  assert.equal(await root.getAttribute('data-state'),'pending');
  await respond(phone);
  await root.locator('[data-duck-result]').waitFor();
  assert.equal(await first.getAttribute('#lock','aria-pressed'),'true');
  await screenshot(page,'guest-two-pads');
  // An approved edit at the current revision updates both pads, including
  // the locked display. Neither stale nor out-of-scope edits did so.
  await phoneMute(3,muted.revision,'in2',false,true);
  await page.waitForSelector('.audition[data-state=changed]');
  for (const pad of pads) await pad.waitForSelector('[data-id=in2] [data-cmd=mute][aria-pressed=false]');
  const restored=await traffic('mix');
  assert.equal(restored.length,2);
  assert.deepEqual(restored[1].plan.sends,start.plan.sends);
  assert.equal((await remote.last('view')).rows.find(r=>r.id==='in2').mute,false);
  await click(page,'stop-engine');
  for (const pad of pads) await pad.waitForSelector('[data-mode=idle]');
  assert.equal(await root.count(),0);
  assert.equal((await remote.last('stop')).epoch,remote.epoch);
  assert.equal(await page.evaluate(()=>window.watching),false);
}

// The same renderer also runs in Qt and WKWebView. These simulated hosts
// expose no Windows placement commands or real shortcut registration.
export async function checkPanelHosts({browser,create,click}) {
  for (const platform of ['linux','macos']) {
    const context=await browser.newContext({reducedMotion:'reduce',locale:'zh-CN'});
    const page=await create({context,platform});
    const pad=await create({context,platform,padOwner:page});
    const press=selector=>pad.locator(selector).click();
    const watch=want=>page.waitForFunction(want=>window.deckWatch===want,want);
    const add=async field=>{
      await press('[data-panel=edit]');
      await pad.selectOption('#source','studio');
      await pad.selectOption('#kind',field);
      await press('[data-edit=add]');
      await press('[data-panel=save]');
      await pad.waitForSelector('[data-field="'+field+'"]');
    };
    await click(page,'probe');
    await pad.waitForSelector('[data-mode=probe]');
    await press('[data-bank=panel]');
    await watch(false);
    await add('keys');
    await watch(false);
    assert.equal(await pad.locator('#pin').isVisible(),false);
    assert.equal(await pad.locator('#peer').isVisible(),false);
    assert.equal(await pad.locator('#compact').isVisible(),false);
    const status=await pad.locator('[data-field=keys]').textContent();
    assert.match(status,platform==='linux' ? /不可用/ : /0 已注册/);
    await add('load');
    await watch(true);
    await page.evaluate(()=>window.respond('control:off'));
    await page.waitForFunction(()=>window.traffic.at(-1)?.action==='panelLoad' && !window.traffic.at(-1).enabled);
    await page.evaluate(()=>window.respond('control:ready'));
    await press('[data-layout="1"]');
    await watch(false);
    await press('[data-layout="0"]');
    await watch(true);
    await click(page,'stop-engine');
    await pad.waitForSelector('[data-mode=idle]');
    assert.deepEqual(await page.evaluate(()=>window.traffic.filter(msg=>msg.action==='panelLoad').map(msg=>msg.enabled)),
      [true,false,true,false,true,false]);
    assert.ok(await page.evaluate(()=>window.traffic.every(msg=>['start','stop','panelLoad'].includes(msg.action))));
    // Use the actual workflow and companion entry points with each host shim.
    const wf=key=>page.locator('[data-wf="'+key+'"]').first().click();
    await click(page,'probe');
    await click(page,'workflow');
    await page.selectOption('#wf-scope','in1:A1');
    await page.selectOption('#wf-preset','voice');
    await wf('preset');
    await page.locator('[data-wf-node="n1"] .wf-pick').click();
    await wf('panel');
    await press('[data-edit=add]');
    await press('[data-panel=save]');
    await wf('close');
    await pad.waitForSelector('[data-locate]');
    const count=await page.evaluate(()=>window.traffic.length);
    await press('[data-locate]');
    await page.waitForFunction(()=>window.panelReveals===1 &&
      document.querySelector('#wf-scope').value==='in1:A1' &&
      document.querySelector('.wf-selected[data-wf-node]')?.dataset.wfNode==='n1' &&
      document.activeElement.querySelector('[data-wf-number="0"]'));
    assert.equal(await page.evaluate(()=>window.traffic.length),count);
    await wf('close');
    await click(page,'stop-engine');
    await context.close();
  }
}
