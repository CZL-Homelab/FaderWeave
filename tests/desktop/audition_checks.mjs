// SPDX-License-Identifier: AGPL-3.0-only
import assert from 'node:assert/strict';
import { compileGraph, makePreset, presets } from '../../packages/routes/workflow.mjs';
import { micSharingSettings } from './mic_sharing_settings.mjs';
import { micSharingTrial } from '../../apps/studio/mic-sharing.mjs';

export async function auditionChecks(page,screenshot) {
  const button = key=>page.locator('[data-action="'+key+'"]').first();
  const click = key=>button(key).click();
  const root = page.locator('.audition');
  const selected = ()=>root.locator('[aria-pressed=true]').getAttribute('data-side');
  const requests = ()=>page.evaluate(()=>window.traffic.filter(item=>item.action==='audition'));
  assert.equal(await button('mic-sharing').count(),0);
  await click('probe');
  await button('stop-engine').waitFor();
  assert.equal(await button('audition-open').count(),0);
  assert.equal(await button('mic-sharing').count(),0);
  await click('stop-engine');
  await click('rehearse');
  await button('audition-open').press('Enter');
  const run = await page.evaluate(()=>window.activeRun);
  assert.equal(await root.locator('select').inputValue(),'stream');
  assert.equal(await root.locator('option').count(),presets.length);
  assert.deepEqual(await requests(),[]);
  await button('audition-prepare').press('Enter');
  const prepare = {action:'audition',op:'prepare',run,id:1,revision:0,rack:compileGraph(makePreset('stream'))};
  assert.deepEqual(await requests(),[prepare]);
  assert.ok(await button('audition-prepare').isDisabled());
  const rows = [
    {original:-22,trim:-2.1,matched:-24.1,peak:-5.8,latency:0},
    {original:-24,trim:-0.1,matched:-24.1,peak:-1.1,latency:37},
    {original:-18.3,trim:-5.8,matched:-24.098,peak:-4.03,latency:480}
  ];
  const reply = {type:'audition',state:'ready',run,id:1,frames:144000,side:2,rows,
    bars:Array.from({length:48},(_,i)=>Math.round(290+180*Math.cos(i/4)))};
  const respond = fields=>page.evaluate(event=>window.respond(event),{...reply,...fields});
  await respond({run:run-1});
  await respond({id:0});
  assert.equal(await root.locator('[data-side]').count(),0);
  await respond({});
  assert.equal(await selected(),'2');
  assert.match(await root.innerText(),/0\.002 LU/);
  assert.equal(await root.locator('.audition-envelope i').count(),48);
  for (const side of [3,1,2]) {
    const before = await selected();
    const choice = root.locator('[data-side="'+side+'"]');
    await choice.press('Space');
    assert.equal(await selected(),before);
    assert.deepEqual((await requests()).at(-1),{action:'audition',op:'select',run,id:1,side});
    await respond({side});
    assert.equal(await selected(),String(side));
    assert.equal(await choice.evaluate(el=>el===document.activeElement),true);
  }
  await click('programme-toggle');
  await click('programme-reset');
  assert.equal(await selected(),'2');
  for (const lang of ['zh','en']) {
    if (lang==='en') await click('lang');
    for (const width of [1440,1000,900,560]) {
      await page.setViewportSize({width,height:900});
      assert.ok(await root.evaluate(el=>el.scrollWidth<=el.clientWidth &&
        el.getBoundingClientRect().right<=innerWidth && [...el.querySelectorAll('button,small,select')]
          .every(cell=>cell.scrollWidth<=cell.clientWidth+1)),lang+' '+width);
    }
    await page.setViewportSize({width:1440,height:900});
    await screenshot(page,'audition-'+lang);
  }
  await root.locator('select').selectOption('speech');
  assert.deepEqual((await requests()).at(-1),{action:'audition',op:'close',run,id:1});
  await respond({side:3});
  assert.equal(await root.locator('[data-side]').count(),0);
  for (const [i,state] of ['silent','short','mismatch','busy','changed'].entries()) {
    await click('audition-prepare');
    const id = i+2;
    assert.deepEqual((await requests()).at(-1),{...prepare,id,rack:compileGraph(makePreset('speech'))});
    await respond({state,id});
    assert.equal(await root.getAttribute('data-state'),state);
    assert.ok(await button('audition-prepare').isEnabled());
  }
  await click('audition-prepare');
  await respond({id:7,bars:[0]});
  assert.equal(await root.getAttribute('data-state'),'invalid');
  assert.equal((await requests()).at(-1).op,'close');
  await click('audition-prepare');
  await respond({id:8});
  assert.equal(await selected(),'2');
  assert.deepEqual(await page.evaluate(()=>window.traffic.map(m=>m.action)
    .filter(key=>!['start','stop','programme','audition','hotkeys'].includes(key))),[]);
  await click('mixer');
  await page.locator('.strip[data-id="in1"] .mute').first().click();
  await respond({id:8});
  assert.equal(await root.getAttribute('data-state'),'changed');
  assert.equal(await root.locator('[data-side]').count(),0);
  await click('audition-prepare');
  assert.equal((await requests()).at(-1).revision,1);
  await click('audition-close');
  assert.deepEqual((await requests()).at(-1),{action:'audition',op:'close',run,id:9});
  await respond({id:9});
  assert.equal(await root.count(),0);
  assert.equal(await button('audition-open').getAttribute('aria-expanded'),'false');
  await click('audition-open');
  await click('audition-prepare');
  await click('stop-engine');
  await button('rehearse').waitFor();
  assert.equal(await root.count(),0);
  await click('rehearse');
  await button('audition-open').waitFor();
  await respond({id:10});
  assert.equal(await root.count(),0);
  await click('audition-open');
  await root.locator('[data-candidate]').selectOption('submix');
  const guard = root.locator('[data-protect]');
  const duck = root.locator('[data-duck]');
  const range = root.locator('[data-duck-range]');
  const room = root.locator('[data-room]');
  const tap = root.locator('[data-room-tap]');
  const send = key=>root.locator('[data-room-level="'+key+'"]');
  const echo = root.locator('[data-echo]');
  const echoTap = root.locator('[data-echo-tap]');
  const echoLevel = key=>root.locator('[data-echo-level="'+key+'"]');
  const early = root.locator('[data-early]');
  const earlyTap = root.locator('[data-early-tap]');
  const earlyLevel = key=>root.locator('[data-early-level="'+key+'"]');
  assert.ok(!await early.isChecked() && await earlyTap.isDisabled() && await earlyLevel(0).isHidden());
  assert.ok(!await echo.isChecked() && await echoTap.isDisabled() && await echoLevel(0).isHidden());
  assert.ok(!await room.isChecked() && await tap.isDisabled() && await send(0).isHidden());
  assert.equal(await duck.isChecked(),false);
  assert.equal(await range.inputValue(),'full');
  assert.ok(await range.isDisabled());
  const row = i=>root.locator('[data-fader="'+i+'"]');
  const mode = i=>row(i).locator('select');
  const value = i=>row(i).locator('input');
  const mixes = ()=>page.evaluate(()=>window.traffic.filter(m=>m.action==='mix').length);
  const initial = await mixes();
  assert.ok(!await guard.isChecked() && await value(0).isDisabled() && await mode(3).isDisabled());
  await mode(0).selectOption('independent');
  await value(0).fill('-12');
  await mode(1).selectOption('offset');
  await value(1).fill('3');
  await guard.press('Space');
  await click('audition-prepare');
  const latest = (await requests()).at(-1);
  assert.ok(!('rack' in latest));
  assert.deepEqual(latest.submix,{listener:2,protect:true,levels:[[-4,-12],[-6,-3],[-6,-6],[-9,-9],[-14,-14]]});
  const trial = {...rows[2],latency:240,programme:{listener:2,excluded:0,input:0.8,output:-1.3,reduction:2.1}};
  const matching = {id:latest.id,run:latest.run,rows:[rows[0],rows[1],trial]};
  await respond(matching);
  assert.match(await root.locator('.submix-results').innerText(),/0\.80 → -1\.30 dBTP/);
  for (const lang of ['en','zh']) {
    if (lang==='zh') await click('lang');
    for (const width of [1440,1050,900,560]) {
      await page.setViewportSize({width,height:940});
      assert.ok(await root.evaluate(el=>el.scrollWidth<=el.clientWidth &&
        [...el.querySelectorAll('button,select,[data-fader],output')].every(cell=>cell.scrollWidth<=cell.clientWidth+1)),
        'submix '+lang+' '+width);
    }
    await page.setViewportSize({width:1440,height:940});
    await screenshot(page,'submix-'+lang);
  }
  const listener = root.locator('[data-listener]');
  assert.equal(await listener.inputValue(),'2');
  await listener.selectOption('3');
  assert.equal((await requests()).at(-1).op,'close');
  await respond(matching);
  assert.equal(await root.locator('.submix-results').count(),0);
  assert.ok(await guard.isHidden() && await guard.isDisabled());
  assert.ok(await mode(1).isDisabled() && await mode(3).isDisabled() && await mode(2).isEnabled());
  assert.match(await row(1).innerText(),/本人已排除/);
  assert.match(await row(3).innerText(),/回传未核实/);
  await mode(2).selectOption('offset');
  await value(2).fill('-7');
  const prepareListener = async target=>{
    await click('audition-prepare');
    const msg = (await requests()).at(-1);
    assert.equal(msg.submix.listener,target);
    assert.equal(msg.submix.protect,false);
    return msg;
  };
  const guestReply = (msg,listener,excluded,proof={})=>respond({run:msg.run,id:msg.id,rows:[rows[0],rows[1],
    {...trial,latency:0,programme:{listener,excluded,input:-8,output:-8,reduction:0,...proof}}]});
  const phone = await prepareListener(3);
  assert.deepEqual(phone.submix.levels[2],[-6,-13]);
  await listener.selectOption('4');
  assert.deepEqual((await requests()).at(-1),{action:'audition',op:'close',run:phone.run,id:phone.id});
  assert.ok(await mode(2).isDisabled() && await mode(3).isDisabled() && await mode(1).isEnabled());
  assert.equal(await mode(2).inputValue(),'follow');
  const tablet = await prepareListener(4);
  await guestReply(phone,3,10);
  assert.equal(await root.getAttribute('data-state'),'pending');
  await guestReply(tablet,3,10);
  assert.equal(await root.getAttribute('data-state'),'invalid');
  await guestReply(await prepareListener(4),4,4); // Missing OBS exclusion, even with the correct bus.
  assert.equal(await root.getAttribute('data-state'),'invalid');
  const unsafe = await prepareListener(4);
  await respond({run:unsafe.run,id:unsafe.id,state:'unsafe'});
  assert.equal(await root.getAttribute('data-state'),'unsafe');
  await guestReply(await prepareListener(4),4,12);
  assert.equal(await selected(),'2');
  await root.locator('[data-reset-submix]').click();
  await listener.selectOption('3');
  assert.equal(await value(2).inputValue(),'-7');
  await guestReply(await prepareListener(3),3,10);
  await duck.press('Space');
  assert.equal((await requests()).at(-1).op,'close');
  assert.match(await root.locator('[data-duck-keys]').innerText(),/主持人主麦.*现场平板/);
  assert.doesNotMatch(await root.locator('[data-duck-keys]').innerText(),/嘉宾手机|OBS/);
  for (const proof of [{},{voiceKeys:7,duckReduction:10},{voiceKeys:5,duckReduction:13},
    {voiceKeys:13,duckReduction:1},{voiceKeys:0,duckReduction:0}]) {
    const msg = await prepareListener(3);
    assert.equal(msg.submix.duck,true);
    await guestReply(msg,3,10,proof);
    assert.equal(await root.getAttribute('data-state'),'invalid');
  }
  await mode(4).selectOption('independent');
  await value(4).fill('-60');
  assert.match(await root.locator('[data-duck-keys]').innerText(),/需要接通/);
  const closed = await prepareListener(3);
  await respond({run:closed.run,id:closed.id,state:'noDuckPath'});
  assert.equal(await root.getAttribute('data-state'),'noDuckPath');
  await mode(4).selectOption('follow');
  const full = await prepareListener(3);
  assert.ok(!('duckHz' in full.submix));
  await guestReply(full,3,10,{voiceKeys:5,duckReduction:7.18});
  assert.equal(await selected(),'2');
  assert.match(await root.locator('[data-duck-result]').innerText(),/7\.18 dB/);
  await range.selectOption('mid500');
  assert.equal((await requests()).at(-1).op,'close');
  assert.equal(await root.locator('[data-duck-result]').count(),0);
  assert.ok(await root.locator('[data-duck-shape]').isVisible());
  const eq = {voiceKeys:5,duckReduction:6.14,duckHz:500};
  for (const proof of [{voiceKeys:5,duckReduction:6.14},{...eq,duckHz:400},{...eq,voiceKeys:7}]) {
    const lock = await prepareListener(3);
    assert.equal(lock.submix.duckHz,500);
    assert.equal(lock.submix.duck,true);
    await guestReply(lock,3,10,proof);
    assert.equal(await root.getAttribute('data-state'),'invalid');
  }
  const late = await prepareListener(3);
  await range.selectOption('full');
  const again = await prepareListener(3);
  await guestReply(late,3,10,eq);
  assert.equal(await root.getAttribute('data-state'),'pending');
  await guestReply(again,3,10,eq);
  assert.equal(await root.getAttribute('data-state'),'invalid');
  await range.selectOption('mid500');
  await guestReply(await prepareListener(3),3,10,eq);
  assert.match(await root.locator('[data-duck-result]').innerText(),/500 Hz.*6\.14 dB/);
  for (const lang of ['zh','en']) {
    if (lang==='en') await click('lang');
    for (const width of [560,900,1050,1440]) {
      await page.setViewportSize({width,height:940});
      assert.ok(await root.evaluate(el=>el.scrollWidth<=el.clientWidth &&
        [...el.querySelectorAll('button,select,[data-fader],output')].every(cell=>cell.scrollWidth<=cell.clientWidth+1)),
        'guest '+lang+' '+width);
    }
    assert.equal(await range.inputValue(),'mid500');
    await screenshot(page,'dynamic-eq-'+lang);
  }
  await click('lang');
  await room.press('Space');
  assert.ok(await tap.isEnabled() && await send(1).isDisabled() && await send(2).isEnabled());
  assert.equal(await root.locator('[data-duck-result]').count(),0);
  assert.equal(await tap.inputValue(),'post');
  await tap.selectOption('pre');
  await send(0).fill('-9');
  await send(2).fill('-60');
  await send('delayMs').fill('32');
  await send('decay').fill('66');
  assert.ok(await root.locator('[data-room-note]').isVisible());
  const settings = {sends:[-9,-60,-60],delayMs:32,decay:66,pre:true};
  const wet = {...settings,mask:1,peakDb:-24.125,truncated:false};
  for (const reply of [undefined,{...wet,mask:3},{...wet,mask:5},{...wet,mask:9},{...wet,mask:0},
    {...wet,pre:false},{...wet,delayMs:0},{...wet,sends:[-8,-60,-60]},{...wet,peakDb:'0'}]) {
    const request = await prepareListener(3);
    assert.deepEqual(request.submix.room,settings);
    await guestReply(request,3,10,{...eq,room:reply});
    assert.equal(await root.getAttribute('data-state'),'invalid');
  }
  await respond({id:(await prepareListener(3)).id,run:phone.run,state:'noRoomPath'});
  assert.match(await root.locator('[role=status]').innerText(),/混响预览已拒绝/);
  await guestReply(await prepareListener(3),3,10,{...eq,room:wet});
  assert.match(await root.locator('[data-room-result]').innerText(),/主持人主麦.*推子前.*32 ms.*-24\.13 dBFS/);
  assert.doesNotMatch(await root.locator('[data-room-result]').innerText(),/平板|手机|OBS/);
  for (const lang of ['zh','en']) {
    if (lang==='en') await click('lang');
    for (const width of [560,900,1050,1440]) {
      await page.setViewportSize({width,height:940});
      assert.ok(await root.evaluate(el=>el.scrollWidth<=el.clientWidth &&
        [...el.querySelectorAll('button,select,.room-levels label,output')].every(cell=>cell.scrollWidth<=cell.clientWidth+1)),
        'room '+lang+' '+width);
      assert.ok(await root.evaluate(el=>[...el.querySelectorAll('.room-levels label')].every((item,i)=>
        item.offsetLeft===el.querySelectorAll('[data-fader]')[i].offsetLeft)),'align room send columns');
    }
    await screenshot(page,'room-'+lang);
  }
  await click('lang');
  const staleRoom = await prepareListener(3);
  await send('delayMs').press('ArrowRight');
  await guestReply(staleRoom,3,10,{...eq,room:wet});
  assert.equal(await root.locator('[data-room-result]').count(),0);
  await echo.press('Space');
  assert.ok(await echoLevel(1).isDisabled() && await echoLevel(2).isEnabled());
  assert.equal(await echoTap.inputValue(),'post');
  await echoLevel(0).fill('-60');
  await echoLevel(2).fill('-9');
  await echoLevel('sameMs').fill('89');
  await echoLevel('crossMs').fill('173');
  await echoLevel('sameFeedback').fill('45');
  await echoLevel('crossFeedback').fill('0');
  const echoDraft = {sends:[-60,-60,-9],pre:false,sameMs:89,crossMs:173,sameFeedback:45,crossFeedback:0};
  const echoes = {...echoDraft,mask:4,peakDb:-25.5,truncated:false};
  const revisedRoom = {...wet,delayMs:33};
  for (const reply of [undefined,{...echoes,mask:1},{...echoes,mask:6},{...echoes,mask:12},
    {...echoes,sameMs:173},{...echoes,crossMs:89},{...echoes,sameFeedback:46},{...echoes,pre:true}]) {
    const request = await prepareListener(3);
    assert.deepEqual(request.submix.echo,echoDraft);
    assert.deepEqual(request.submix.room,{...settings,delayMs:33});
    await guestReply(request,3,10,{...eq,room:revisedRoom,echo:reply});
    assert.equal(await root.getAttribute('data-state'),'invalid');
  }
  await respond({id:(await prepareListener(3)).id,run:phone.run,state:'noEchoPath'});
  assert.match(await root.locator('[role=status]').innerText(),/回声预览已拒绝.*一个延迟槽/);
  await guestReply(await prepareListener(3),3,10,{...eq,room:revisedRoom,echo:echoes});
  assert.match(await root.locator('[data-echo-result]').innerText(),/现场平板.*推子后.*89 ms.*173 ms.*-25\.50 dBFS/);
  assert.doesNotMatch(await root.locator('[data-echo-result]').innerText(),/主持人|手机|OBS/);
  assert.match(await root.locator('[data-room-result]').innerText(),/主持人主麦.*推子前/);
  for (const lang of ['zh','en']) {
    if (lang==='en') await click('lang');
    for (const width of [560,900,1050,1440]) {
      await page.setViewportSize({width,height:1100});
      assert.ok(await root.evaluate(el=>el.scrollWidth<=el.clientWidth &&
        [...el.querySelectorAll('.wet-levels label,select,output')].every(cell=>cell.scrollWidth<=cell.clientWidth+1)),
        'parallel returns '+lang+' '+width);
      assert.ok(await root.evaluate(el=>[...el.querySelectorAll('.echo-levels > *')].every((item,i)=>
        item.offsetLeft===el.querySelectorAll('[data-fader]')[i].offsetLeft)),'align echo send columns');
    }
    await screenshot(page,'echo-'+lang);
  }
  await click('lang');
  await page.setViewportSize({width:1440,height:940});
  const staleEcho = await prepareListener(3);
  await echoTap.selectOption('pre');
  await guestReply(staleEcho,3,10,{...eq,room:revisedRoom,echo:echoes});
  assert.equal(await root.locator('[data-echo-result]').count(),0);
  await room.uncheck();
  const soloEcho = await prepareListener(3);
  assert.ok(!('room' in soloEcho.submix) && soloEcho.submix.echo.pre);
  await guestReply(soloEcho,3,10,{...eq,echo:{...echoes,pre:true}});
  assert.equal(await selected(),'2');
  await echo.uncheck();
  await early.press('Space');
  assert.ok(await earlyLevel(1).isDisabled() && await earlyLevel(2).isEnabled());
  assert.equal(await earlyTap.inputValue(),'post');
  await earlyLevel(2).fill('-10');
  await earlyTap.selectOption('pre');
  const irDraft = {pre:true,sends:[-15,-60,-10]};
  const ir = {...irDraft,mask:5,hz:48000,taps:64,frames:4096,peakDb:-29.51,truncated:false};
  for (const reply of [undefined,{...ir,mask:7},{...ir,hz:44100},{...ir,taps:65},{...ir,frames:4097},
    {...ir,pre:false},{...ir,sends:[-15,0,-10]},{...ir,peakDb:'invalid'}]) {
    const msg = await prepareListener(3);
    assert.deepEqual(msg.submix.early,irDraft);
    assert.ok(!('room' in msg.submix) && !('echo' in msg.submix));
    await guestReply(msg,3,10,{...eq,early:reply});
    assert.equal(await root.getAttribute('data-state'),'invalid');
  }
  await respond({id:(await prepareListener(3)).id,run:phone.run,state:'noEarlyPath'});
  assert.match(await root.locator('[role=status]').innerText(),/短卷积预览不可用/);
  await guestReply(await prepareListener(3),3,10,{...eq,early:ir});
  const proof = root.locator('[data-early-result]');
  assert.match(await proof.innerText(),/主持人主麦.*现场平板.*推子前.*64.*85\.3 ms.*-29\.51 dBFS/);
  assert.doesNotMatch(await proof.innerText(),/手机|OBS/);
  for (const lang of ['zh','en']) {
    if (lang==='en') await click('lang');
    for (const width of [560,900,1050,1440]) {
      await page.setViewportSize({width,height:1100});
      assert.ok(await root.evaluate(el=>el.scrollWidth<=el.clientWidth &&
        [...el.querySelectorAll('.early-levels > *')].every((cell,i)=>
          cell.scrollWidth<=cell.clientWidth+1 && cell.offsetLeft===el.querySelectorAll('[data-fader]')[i].offsetLeft)),
      'aligned IR sends '+lang+' '+width);
    }
    await screenshot(page,'early-'+lang);
  }
  await click('lang');
  await page.setViewportSize({width:1440,height:940});
  const staleIR = await prepareListener(3);
  await earlyLevel(2).fill('-12');
  await guestReply(staleIR,3,10,{...eq,early:ir});
  assert.equal(await proof.count(),0);
  await echo.check();
  await room.check();
  await listener.selectOption('1');
  assert.ok(!await early.isChecked() && await earlyTap.isDisabled());
  await guestReply(await prepareListener(1),1,0,{early:ir});
  assert.equal(await root.getAttribute('data-state'),'invalid');
  assert.ok(!await echo.isChecked() && await echoTap.isDisabled());
  await guestReply(await prepareListener(1),1,0,{echo:echoes});
  assert.equal(await root.getAttribute('data-state'),'invalid');
  assert.ok(!await room.isChecked() && await tap.isDisabled() && await send(0).isHidden());
  await guestReply(await prepareListener(1),1,0,{room:wet});
  assert.equal(await root.getAttribute('data-state'),'invalid');
  assert.equal(await duck.isChecked(),false);
  assert.ok(await range.isDisabled());
  assert.equal(await range.inputValue(),'full');
  assert.ok(await mode(3).isEnabled());
  await guestReply(await prepareListener(1),1,0,{voiceKeys:7,duckReduction:0});
  assert.equal(await root.getAttribute('data-state'),'invalid');
  await guestReply(await prepareListener(1),1,0);
  assert.equal(await selected(),'2');
  await listener.selectOption('3');
  assert.ok(await room.isChecked() && await tap.inputValue()==='pre' && await send('delayMs').inputValue()==='33');
  assert.ok(await echo.isChecked() && await echoTap.inputValue()==='pre' && await echoLevel('sameMs').inputValue()==='89');
  assert.ok(await early.isChecked() && await earlyTap.inputValue()==='pre' && await earlyLevel(2).inputValue()==='-12');
  assert.equal(await duck.isChecked(),true);
  assert.equal(await range.inputValue(),'mid500');
  await root.locator('[data-reset-submix]').click();
  assert.ok(!await room.isChecked() && await tap.isDisabled());
  assert.ok(!await echo.isChecked() && await echoTap.isDisabled());
  assert.ok(!await early.isChecked() && await earlyTap.isDisabled() && await earlyLevel(0).isHidden());
  assert.equal(await duck.isChecked(),false);
  assert.equal(await range.inputValue(),'full');
  await listener.selectOption('2');
  assert.ok(await guard.isChecked() && await guard.isEnabled());
  assert.equal(await value(0).inputValue(),'-12');
  assert.equal(await value(1).inputValue(),'3');
  await guard.uncheck();
  assert.equal(await mixes(),initial);
  await click('mixer');
  for (const id of ['in1','in2','in3'])
    await page.locator('input[data-field=fader][data-id="'+id+'"]').first().dblclick();
  await click('audition-prepare');
  const revised = (await requests()).at(-1);
  assert.deepEqual(revised.submix.levels.slice(0,3),[[0,-12],[0,3],[0,0]]);
  assert.equal(revised.submix.protect,false);
  await respond({...matching,id:revised.id});
  assert.equal(await root.getAttribute('data-state'),'invalid');
  await root.locator('[data-reset-submix]').click();
  assert.equal(await mode(0).inputValue(),'follow');
  assert.equal(await value(1).isDisabled(),true);
  await page.locator('.strip[data-id="in1"] .mute').first().click();
  assert.equal(await mode(0).isDisabled(),true);
  await click('audition-close');
  await click('audition-open');
  assert.equal(await root.locator('[data-candidate]').inputValue(),'stream');
  assert.equal(await root.locator('[data-protect]').count(),0);
  // The separate mic example must leave the matched A/B and host traffic alone.
  await button('audition-prepare').press('Enter');
  const match = (await requests()).at(-1);
  assert.equal(match.op,'prepare');
  await respond({id:match.id,run:match.run});
  assert.equal(await root.getAttribute('data-state'),'ready');
  assert.equal(await selected(),'2');
  const cards = root.locator('.audition-cards');
  const summary = await root.locator('[role=status]').innerText();
  const matched = await cards.innerText();
  const traffic = ()=>page.evaluate(()=>window.traffic.length);
  const runId = await page.evaluate(()=>window.activeRun);
  const sent = await traffic();
  const sharing = page.locator('[data-mic-sharing]');
  const sharingButton = button('mic-sharing');
  const steady = async step=>{
    assert.equal(await traffic(),sent,step+' sends no host message');
    assert.equal(await page.evaluate(()=>window.activeRun),runId,step+' keeps the mix running');
    assert.equal(await root.getAttribute('data-state'),'ready',step+' keeps the match');
    assert.equal(await selected(),'2',step+' keeps the selected side');
    assert.equal(await cards.innerText(),matched,step+' keeps the A/B cards');
    assert.equal(await root.locator('[role=status]').innerText(),summary,step+' keeps the spread');
  };
  assert.equal(await sharingButton.count(),1);
  assert.ok(await sharing.isHidden());
  await sharingButton.press('Enter');
  await sharing.waitFor();
  const db = value=>value>0 ? (20*Math.log10(value)).toFixed(1) : '-∞';
  const readings = text=>text.replace(/[\u2212\u2013]/g,'-').match(/-∞|[+-]?\d+\.\d(?!\d)/g) ?? [];
  const blocks = micSharingTrial();
  assert.deepEqual(await sharing.locator('[data-mic-block]').evaluateAll(rows=>
    rows.map(row=>row.dataset.micBlock)),blocks.map(block=>block.id));
  for (const block of blocks) {
    const cells = sharing.locator('[data-mic-block="'+block.id+'"]').locator('th,td');
    assert.equal(await cells.count(),3,block.id+' cells');
    for (const mic of [0,1]) {
      const text = await cells.nth(mic+1).innerText();
      const expected=[db(block.before[mic]),db(block.after[mic])];
      if (block.before[mic]) expected.push(db(block.after[mic]/block.before[mic]));
      assert.deepEqual(readings(text),expected,block.id+' mic '+(mic+1));
    }
  }
  await steady('opening mic sharing');
  await micSharingSettings(page,steady);
  await sharing.locator('[data-mic-trim]').selectOption('6');
  await sharingButton.press('Enter');
  await sharing.waitFor({state:'hidden'});
  await steady('closing mic sharing');
  await sharingButton.press('Enter');
  await sharing.waitFor();
  await steady('reopening mic sharing');
  const trim=sharing.locator('[data-mic-trim]');
  assert.equal(await trim.inputValue(),'0');
  await trim.selectOption('-12');
  await steady('changing reopened example');
  const example = await sharing.innerText();
  await click('programme-toggle');
  assert.equal(await sharing.innerText(),example);
  assert.equal(await trim.inputValue(),'-12');
  assert.equal(await selected(),'2');
  await click('lang');
  assert.notEqual(await sharing.innerText(),example);
  assert.equal(await trim.inputValue(),'-12');
  assert.equal(await sharing.locator('[data-mic-block]').count(),6);
  await click('stop-engine');
  await button('rehearse').waitFor();
  assert.equal(await sharingButton.count(),0,'stop removes mic sharing');
  assert.equal(await sharing.count(),0,'stop removes the trial table');
  await page.close();
}
