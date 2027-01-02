// SPDX-License-Identifier: AGPL-3.0-only
// The same embedded resource table as the Windows executable. Host responses
// use synthetic endpoint names and no real device access.
import manifest from '../../package.json' with { type:'json' };
import { chromium } from 'playwright-core';
import { execFileSync, spawnSync } from 'node:child_process';
import { mkdir, readFile } from 'node:fs/promises';
import { fileURLToPath } from 'node:url';
import { cameraChecks } from './camera_checks.mjs';
import { fitMotionChecks } from './fit_motion_checks.mjs';
import { sizingChecks } from './sizing_checks.mjs';
import { interactionChecks } from './interaction_checks.mjs';
import { canvasToolsChecks } from './canvas_tools_checks.mjs';
import { templateRevisionChecks } from './template_revision_checks.mjs';
import { frameMembersChecks } from './frame_members_checks.mjs';
import { canvasBudgetChecks } from './canvas_budget_checks.mjs';
import { largeGraphChecks } from './large_graph_checks.mjs';
import { comfyNextChecks } from './comfy_next_checks.mjs';
import { checkImeKey, gestureChecks } from './gesture_checks.mjs';
import { pointerLossChecks } from './pointer_loss_checks.mjs';
import { sendChecks } from './send_checks.mjs';
import { patchChecks } from './patch_checks.mjs';
import { programmeChecks } from './programme_checks.mjs';
import { auditionChecks } from './audition_checks.mjs';
import assert from 'node:assert/strict';
import { checkPadTheme } from '../themes.mjs';
import { checkNodePanel, checkPanel, checkPanelHosts, checkProcessorPanel, checkPanelPair } from './panel_checks.mjs';
import { engineInfo, meterFrame, wire } from '../fixtures.mjs';
import { signalPreviews } from './signal_previews.mjs';
import { stripChecks } from './strip_checks.mjs';
import { viewModeChecks } from './view_mode_checks.mjs';
import { signalChecks } from './signal_checks.mjs';
import { sendPreviewChecks, previewPadMute } from './send_preview_checks.mjs';
import { meterChecks } from './meter_checks.mjs';
import { mediaChecks } from './media_checks.mjs';
import { muteIdentityChecks } from './mute_identity_checks.mjs';
import { libraryChecks } from './library_checks.mjs';
import { findChecks } from './find_checks.mjs';
import { anchoredDraftChecks } from './anchored_draft_checks.mjs';
import { resetViewChecks } from './reset_view_checks.mjs';
import { moveSelectionChecks } from './move_selection_checks.mjs';
import { linkVisibilityChecks } from './link_visibility_checks.mjs';
import { linkVisibilityCountChecks } from './link_visibility_count_checks.mjs';
import { linkRenderModesChecks } from './link_render_modes_checks.mjs';
import { swapChecks } from './swap_checks.mjs';
import { listenerAllChecks } from './listener_all_checks.mjs';

const output = new URL('../../.private/desktop-review/', import.meta.url);
await mkdir(output, { recursive:true });
const builder = fileURLToPath(new URL('../../scripts/desktop-assets.mjs',import.meta.url));
for (const tool of [builder,fileURLToPath(new URL('observer.mjs',import.meta.url))]) {
  const result = spawnSync(process.execPath,[tool,'unexpected-argument'],{
    cwd:output,windowsHide:true,encoding:'utf8',timeout:5000
  });
  assert.equal(result.status,1);
  assert.match(result.stderr,/does not accept arguments/);
}
execFileSync(process.execPath,[builder],{
  cwd:output,windowsHide:true,env:{...process.env,FW_BUILD_CHANNEL:'development'}
});
const resources = new URL('resources/',output);
const table = await readFile(new URL('assets.hpp',resources),'utf8');
const assets = new Map();
for (const entry of table.matchAll(/\{L"([^"]+)", L"([^"]+)", (\d+)\}/g)) {
  const [,path,mime,id] = entry;
  assets.set(path,{contentType:mime + '; charset=utf-8',body:await readFile(new URL(id+'.bin',resources))});
}
const origin = 'https://studio.faderweave.invalid';
const browser = await chromium.launch({
  channel:process.env.FW_BROWSER || 'chrome',headless:true,
  ignoreDefaultArgs:process.argv.includes('--camera-only')?['--hide-scrollbars']:[],
  args:['--disable-background-networking','--disable-sync','--disable-component-update',...(process.env.FW_BROWSER_SOFTWARE?['--disable-gpu']:[])]
});
const errors = [];
const dev = (prefix, digit) => prefix + ':' + String(digit).repeat(64);
const fixtures = [
  {key:dev('i',1),title:'Studio mic · USB'}, {key:dev('i',2),title:'Line in · USB',preferred:true,hz:48000,channels:2},
  {key:'a:932:123456',title:'Demo.exe  ·  PID 932'}, {key:'a:860:123456',title:'Player.exe  ·  PID 860'},
  {key:dev('l',4),title:'Studio headphones'}, {key:dev('l',6),title:'Desktop mix'},
  {key:dev('o',4),title:'Studio headphones'}, {key:dev('o',5),title:'Virtual cable · send'},
  {key:dev('o',7),title:'<img src=x onerror=bad()> " Lab'}
];
async function create({padOwner, context, platform, shortcuts = false,second=false,media=false,catalog=fixtures} = {}) {
  const viewport = padOwner ? {width:394,height:906} : {width:1440,height:900};
  // The two WebView2 controllers share a profile and origin.
  const page = context ? await context.newPage() : await browser.newPage({viewport,reducedMotion:'reduce',locale:'zh-CN'});
  if (context) await page.setViewportSize(viewport);
  page.setDefaultTimeout(15000); // Shared CI machines can pause for several seconds.
  page.on('pageerror',e=>errors.push(e.stack));
  page.on('console',msg=>{ if (msg.type()==='error') errors.push(msg.text()); });
  await page.route('**/*',route=>{
    const uri = new URL(route.request().url());
    if (uri.origin === origin && assets.has(uri.pathname)) return route.fulfill(assets.get(uri.pathname));
    errors.push('unexpected network request');
    return route.abort();
  });
  if (padOwner) {
    await padOwner.exposeFunction(second?'sendToSecond':'sendToPad',data=>page.evaluate(data=>window.respond(data),data));
    await page.exposeFunction('control',data=>padOwner.evaluate(data=>window.respond(data),(second?'control2:':'control:')+data));
  }
  await page.addInitScript(({items,platform,shortcuts,second}) => {
    const host = new EventTarget();
    if (platform) window.faderweave = Object.assign(host,{platform,shortcuts});
    else window.chrome.webview = host;
    window.traffic = [];
    window.panelReveals = 0;
    const pad = {type:'window',slot:second?2:1,pinned:false,compact:false};
    window.secondWatch=true;
    window.deckWatch = true;
    window.respond = data => host.dispatchEvent(new MessageEvent('message',{data}));
    host.postMessage = message => {
      if (typeof message === 'string') {
        if (message==='remote-listening') { window.remote=[]; return; }
        if (message.startsWith('remote:')) return window.remote.push(JSON.parse(message.slice(7)));
        if (message.startsWith('remote-watch:')) { window.watching=message.endsWith(':on'); return; }
        if (message.startsWith('deck-watch:')) { window.deckWatch=message.endsWith(':on'); return; }
        if (message.startsWith('deck2-watch:')) { window.secondWatch=message.endsWith(':on'); return; }
        if (window.control) {
          if (!platform && (message === 'ready' || message.startsWith('panel:'))) {
            if (message==='panel:peer') { window.peerRequested=true; return; }
            if (message === 'panel:pin' || message === 'panel:unpin') pad.pinned = message === 'panel:pin';
            if (message === 'panel:compact' || message === 'panel:expand') pad.compact = message === 'panel:compact';
            window.respond(JSON.stringify(pad));
            if (message !== 'ready') return;
          }
          return window.control(message);
        }
        if (message.startsWith('deck:')) return window.sendToPad(message.slice(5));
        if (message.startsWith('deck2:')) return window.sendToSecond(message.slice(6));
        if (message === 'open-deck') { window.padRequested = true; return; }
        if (message === 'reveal-studio') { window.panelReveals++; return; }
        if (message === 'reveal-studio2') { window.secondReveals=(window.secondReveals||0)+1; return; }
        throw Error('Unexpected studio command');
      }
      const {action,run} = message;
      if (action === 'language') { window.hostZh = message.zh; return; }
      if (action === 'hotkeys' && !window.holdKeys) {
        const active = message.keys.filter(key=>key !== window.busyKey);
        queueMicrotask(()=>window.respond({type:'hotkeys',run,epoch:message.epoch,active}));
      }
      window.traffic.push(message);
      if (action === 'devices' && !window.holdScan) queueMicrotask(()=>window.respond({
        type:'catalog',devices:items,...(window.allowSwap && run ? {run,scan:++window.swapSerial} : {})
      }));
      if (action==='swapReview' && window.allowSwap) queueMicrotask(()=>window.respond({
        type:'swapReview',run,scan:message.scan,ticket:++window.swapSerial,why:''
      }));
      if (action === 'start') {
        window.activeRun = run;
        queueMicrotask(()=>{
          window.respond({type:'engine',run,state:'running',buffer:480});
          window.respond({type:'levels',run,resyncs:0,values:[...message.inputs,...message.outputs].map((_,i)=>[-15-i,-18-i,false])});
        });
      }
      if (action === 'stop') queueMicrotask(()=>window.respond({type:'engine',run:window.activeRun,state:'stopped'}));
    };
  },{items:media?[...catalog,{key:'m:player',title:'Media'}]:catalog,platform,shortcuts,second});
  if (padOwner) {
    await page.goto(origin+'/apps/studio/deck.html');
    return page;
  }
  await page.goto(origin+'/');
  await page.waitForSelector('[data-action="probe"]');
  return page;
}

const action = (page, key) => page.locator('[data-action="'+key+'"]').first();
const click = (page, key) => action(page,key).click();

// Exercise the opt-in compatibility window independently of patchChecks,
// which stays on a fresh profile and must never open a second canvas.
async function legacyWorkflow(page) {
  await click(page,'strip-layout');
  const legacy=action(page,'strip-classic');
  if (await legacy.getAttribute('aria-pressed')==='false') {
    await page.locator('.strip-compatibility summary').click();
    await legacy.click();
  }
  await page.keyboard.press('Escape');
  await click(page,'workflow');
}
const pick = (page,id) => page.locator('[data-slot="'+id+'"] select');
const strip = (page,id) => page.locator('.strip[data-id="'+id+'"]');
const screenshot = async (page,id) => {
  if (process.argv.includes('--images')) await page.screenshot({path:fileURLToPath(new URL(id+'.png',output)),animations:'disabled'});
};
const count = async (page,cmd) => page.evaluate(cmd=>window.traffic.filter(item=>item.action===cmd).length,cmd);

async function layouts(page,prefix='studio') {
  const sizes = [[1440,900],[1280,720],[1120,700],[1024,700],[900,610],[800,560]];
  for (const locale of ['zh','en']) {
    for (const [width,height] of sizes) {
      await page.setViewportSize({width,height});
      await page.waitForTimeout(80);
      const stats = await page.evaluate(()=>({
        x:document.documentElement.scrollWidth,y:document.documentElement.scrollHeight,
        issues:[...document.querySelectorAll('.tool, .scratch, .pad, #bar .primary, #bar .library, .send-pad, .fx button')]
          .filter(el => el.scrollWidth > el.clientWidth + 2 || el.scrollHeight > el.clientHeight + 2)
          .map(el => el.dataset.action + ':' + el.textContent.trim()).slice(0,6)
      }));
      if (stats.issues.length || stats.x>width || stats.y>height) errors.push({width,locale,...stats});
      if (process.argv.includes('--images')) console.log(locale,width,height,'page',stats.x,stats.y,stats.issues);
      if (width === 1440 || width === 800 || width === 1280) await screenshot(page,prefix+'-'+locale+'-'+width);
    }
    await click(page,'lang');
  }
  await page.setViewportSize({width:1440,height:900});
}

async function exercise() {
  const page = await create();
  assert.equal(await page.locator('.strip').count(),6);
  assert.equal(await page.evaluate(()=>window.traffic.length),0);
  await layouts(page);
  await page.setViewportSize({width:800,height:560});
  await click(page,'details');
  assert.ok(await page.locator('aside').isVisible());
  await page.keyboard.press('Escape');
  assert.ok(await page.locator('aside').isHidden());
  await page.setViewportSize({width:1440,height:900});
  await click(page,'probe');
  assert.equal(await count(page,'devices'),0);
  assert.equal(await page.evaluate(()=>window.traffic[0].probe),true);
  await screenshot(page,'test');
  await strip(page,'in1').locator('.mute').click();
  await strip(page,'in1').locator('.solo').click();
  await page.waitForFunction(()=>window.traffic.filter(item=>item.action==='mix').at(-1)?.plan.sends.every(pair=>pair.every(n=>n===0)));
  assert.doesNotMatch(await page.locator('#alerts').innerText(),/优先/);
  await click(page,'graph');
  assert.equal(await page.locator('.wire.gated').count(),5);
  await screenshot(page,'test-graph');
  const wireUp = async (abort=false) => {
    const src = await page.locator('[data-plug="in1"]').boundingBox();
    const sink = await page.locator('[data-node="bus.A1"]').boundingBox();
    await page.mouse.move(src.x + src.width/2, src.y + src.height/2);
    await page.mouse.down();
    await page.mouse.move(sink.x + sink.width/2, sink.y + sink.height/2, {steps:8});
    assert.equal(await page.locator('.patch-line').count(),1);
    if (abort) await page.keyboard.press('Escape');
    await page.mouse.up();
  };
  await wireUp(true);
  assert.equal(await page.locator('.wire').count(),5);
  await wireUp();
  assert.equal(await page.locator('.wire').count(),6);
  await wireUp();
  assert.equal(await page.locator('.wire').count(),5);
  await click(page,'undo');
  assert.equal(await page.locator('.wire').count(),6);
  await click(page,'redo');
  assert.equal(await page.locator('.wire').count(),5);
  const viewport=page.locator('.graph-workspace .viewport');
  await viewport.focus();
  await page.keyboard.press('Control+z');
  assert.equal(await page.locator('.wire').count(),6);
  await viewport.focus();
  await page.keyboard.press('Control+y');
  assert.equal(await page.locator('.wire').count(),5);
  await page.locator('#appearance').click();
  await page.keyboard.press('ArrowRight');
  await page.keyboard.press('F8');
  await action(page,'probe').waitFor();
  await page.keyboard.press('Escape');
  assert.equal(await page.locator('html').getAttribute('data-theme'),'graphite');
  await click(page,'devices');
  await pick(page,'in1').selectOption(dev('l',4));
  await pick(page,'bus.A1').selectOption(dev('o',4));
  await click(page,'apply-devices');
  assert.match(await page.locator('#form-error').innerText(),/反馈/);
  await pick(page,'in1').selectOption(dev('i',1));
  await pick(page,'in2').selectOption('a:932:123456');
  await pick(page,'in3').selectOption('a:860:123456');
  await pick(page,'in4').selectOption(dev('l',6));
  await pick(page,'bus.A2').selectOption(dev('o',5));
  await page.locator('[data-slot="in1"] input').fill('桌面人声');
  await click(page,'refresh-devices');
  assert.equal(await pick(page,'in1').inputValue(),dev('i',1));
  await screenshot(page,'devices');
  await click(page,'apply-devices');
  await click(page,'mixer');
  assert.match(await strip(page,'in1').innerText(),/桌面人声/);
  for (const id of ['in1:A2','in2:A1','in3:A1','in3:A2','in4:A1']) {
    await page.locator('.strip [data-id="'+id+'"]').click();
  }
  await page.locator('[data-fx="gate"]').click();
  await page.locator('[data-fx="compressor"]').click();
  await click(page,'save');
  await page.locator('#scene-title').fill('播客 · 第一期');
  await click(page,'save-scene');
  const saved = await page.evaluate(()=>localStorage.getItem('fw.studio.scenes.v1'));
  assert.doesNotMatch(saved,/PID|Demo\.exe|Player\.exe|USB|a:932|a:860/);
  await click(page,'run-audio');
  await action(page,'confirm-start').waitFor();
  assert.equal(await count(page,'start'),1);
  assert.match(await page.locator('#studio-panel').innerText(),/Studio mic/);
  await screenshot(page,'confirm');
  await click(page,'confirm-start');
  assert.equal(await count(page,'start'),2);
  const packet = await page.evaluate(()=>window.traffic.filter(item=>item.action==='start').at(-1));
  assert.ok(!packet.probe);
  assert.equal(packet.inputs.length,4);
  assert.deepEqual(packet.plan.processing[0],[false,true,true]);
  await click(page,'signals');
  await page.selectOption('[data-path="inputs"]','0');
  await page.selectOption('[data-path="buses"]','1');
  assert.match(await page.locator('.signal-route').innerText(),/噪声门[\s\S]*其他已接通输入 · 1/);
  await click(page,'signal-read');
  await page.evaluate(()=>{
    const request = window.traffic.at(-1);
    const {selection}=window.traffic.filter(item=>item.action==='inspectInput').at(-1);
    window.respond({type:'levels',run:request.run,resyncs:0,values:Array(6).fill([-14,-20,false]),
      capture:{selection,packet:true,raw:-7,preGate:-8,processed:-14}});
    const timer=window.setTimeout;
    window.setTimeout=(fn,ms,...args)=>{
      if (ms!==10000) return timer(fn,ms,...args);
      window.expirePlayback=fn;
      return 0;
    };
    window.respond({...request,type:'playback',state:'muted'});
    window.setTimeout=timer;
  });
  assert.match(await page.locator('.signal-route').innerText(),/14.0 dB[\s\S]*Windows 播放端已静音/);
  assert.match(await page.locator('[data-capture]').innerText(),/7.0 dB.*8.0 dB/);
  await page.evaluate(()=>window.expirePlayback());
  assert.match(await page.locator('.signal-route').innerText(),/已过期/);
  await click(page,'signal-read');
  await page.evaluate(()=>{
    const request=window.traffic.at(-1);
    window.respond({...request,type:'playback',state:'denied'});
    window.respond({...request,type:'playback',state:'muted',ticket:request.ticket-1});
  });
  assert.match(await page.locator('.signal-route').innerText(),/被拒绝/);
  await click(page,'signal-input');
  await page.evaluate(()=>{
    const req=window.traffic.at(-1);
    window.respond({...req,type:'captureMute',state:'muted'});
  });
  assert.match(await page.locator('.signal-route').innerText(),/所选输入源已静音/);
  await page.selectOption('[data-path="buses"]','0');
  assert.doesNotMatch(await page.locator('.signal-route').innerText(),/Windows 播放端已静音/);
  await page.keyboard.press('Escape');
  assert.equal(await count(page,'playback'),2);
  assert.equal(await page.evaluate(()=>window.traffic.filter(item=>item.action==='inspectInput').at(-1).selection),0);
  const appState = (state,enabled,waiting,choices=[])=>page.evaluate(info=>window.respond({
    type:'application',slot:2,run:2,review:6,...info
  }),{state,enabled,waiting,choices});
  await appState('original',false,false);
  await click(page,'signals');
  await page.click('[data-action="signal-tab"][data-id="appTitle"]');
  await click(page,'follow-enable');
  assert.deepEqual(await page.evaluate(()=>window.traffic.at(-1)),{action:'application',slot:2,run:2,op:'enable'});
  await appState('review',true,true,['Demo · 1','Demo · 2']);
  await page.selectOption('[data-review="1"]','2');
  await click(page,'follow-pick');
  assert.deepEqual(await page.evaluate(()=>window.traffic.at(-1)),{action:'application',slot:2,run:2,op:'pick',choice:2,review:6});
  assert.match(await page.locator('.signal-page').innerText(),/自动跟随将关闭/);
  await appState('returned',false,false);
  assert.match(await page.locator('.signal-page').innerText(),/下次退出后静候/);
  await click(page,'follow-cancel');
  await page.keyboard.press('Escape');
  await page.keyboard.press('Control+s');
  await action(page,'save-scene').waitFor();
  assert.equal(await page.locator('[data-action="load-scene"]').count(),0);
  await page.keyboard.press('Escape');
  await page.evaluate(() => {
    for (let i=0;i<2;++i) document.querySelector('.strip[data-id="in1"] .mute').click();
  });
  const changes = await page.evaluate(()=>window.traffic.filter(item=>item.run===2 && item.action==='mix'));
  assert.deepEqual(changes[0].plan.sends[1],[0,0]);
  assert.ok(changes[1].plan.sends[1][0] > 0);
  await screenshot(page,'running');
  await click(page,'graph');
  await screenshot(page,'running-graph');
  assert.equal(await page.locator('.wire').count(),5);
  await page.evaluate(()=>window.respond({type:'engine',run:1,state:'stopped'}));
  assert.equal(await page.locator('[data-action="stop-engine"]').count(),1);
  await page.evaluate(()=>window.respond({type:'engine',run:2,state:'failed',why:'lostDevice',output:true,slot:1,detail:5}));
  assert.match(await page.locator('#alerts').innerText(),/A2[\s\S]*设备已失联[\s\S]*0x00000005/);
  await click(page,'mixer');
  assert.equal(await page.locator('[data-peak]').textContent(),'—');
  await page.evaluate(()=>{ window.holdScan = true; });
  await click(page,'devices');
  await page.evaluate(()=>window.respond({type:'scanFailed'}));
  assert.match(await page.locator('#alerts').innerText(),/启动失败/);
  assert.doesNotMatch(await page.locator('#alerts').innerText(),/A2|0x00000005/);
  await click(page,'devices');
  await page.keyboard.press('Escape');
  await click(page,'scenes');
  await page.evaluate(()=>{ window.respond({type:'scanFailed'}); window.holdScan = false; });
  assert.ok(await action(page,'load-scene').isVisible());
  await click(page,'load-scene');
  await page.waitForSelector('#studio-panel:not([open])',{state:'attached'});
  assert.equal(await count(page,'start'),2);
  assert.doesNotMatch(await page.locator('#workspace').innerText(),/Demo\.exe/);
  assert.match(await strip(page,'in1').innerText(),/Studio mic/);
  await click(page,'hydra');
  await page.locator('#hydra-code').fill('bad');
  await click(page,'connect-hydra');
  assert.equal(await count(page,'observe'),0);
  await page.locator('#hydra-code').fill('TEST-2345');
  await click(page,'connect-hydra');
  await page.waitForFunction(()=>window.traffic.some(item=>item.action==='observe'));
  await page.evaluate(({snapshot,info,meters})=>{
    for (const packet of [{t:'auth',ok:true},snapshot,info])
      window.respond({type:'wire',kind:'text',id:1,data:JSON.stringify(packet)});
    window.respond({type:'wire',kind:'binary',id:1,data:meters});
  },{snapshot:wire(),info:engineInfo,meters:Array.from(meterFrame)});
  assert.ok(await strip(page,'in2').locator('.mute').isDisabled());
  assert.equal(await page.locator('#workspace input:enabled').count(),0);
  await click(page,'graph');
  assert.equal(await page.locator('[data-plug]').count(),0);
  assert.doesNotMatch(await page.evaluate(()=>JSON.stringify(localStorage)),/TEST-2345/);
  await click(page,'leave-hydra');
  assert.equal(await count(page,'disconnect'),1);
  assert.equal(await page.locator('.strip').count(),6);
  await click(page,'help');
  await page.locator('#studio-panel a[href="/LICENSES/WebView2.txt"]').click();
  await page.waitForSelector('pre:has-text("Microsoft Corporation")');
  await page.keyboard.press('Escape');
  await page.reload();
  await action(page,'probe').waitFor();
  assert.equal(await page.evaluate(()=>window.traffic.length),0);
  await click(page,'scenes');
  await click(page,'delete-scene');
  await click(page,'delete-scene');
  assert.equal(await page.locator('.saved').count(),0);
  await page.keyboard.press('Escape');
  await click(page,'devices');
  await page.locator('[data-size="inputs"]').selectOption('8');
  await page.locator('[data-size="buses"]').selectOption('4');
  await pick(page,'bus.A4').selectOption(dev('o',7));
  await click(page,'apply-devices');
  assert.equal(await page.locator('.strip').count(),12);
  assert.equal(await page.locator('#workspace img').count(),0);
  await click(page,'matrix');
  assert.equal(await page.locator('dialog td').count(),32);
  await page.close();
}

async function buildIdentity() {
  const page = await create();
  const metadata = page.locator('meta[name="fw-build"]');
  const details = page.locator('#studio-panel .build-details');
  assert.equal(await metadata.getAttribute('content'),manifest.version);
  const commit = await metadata.getAttribute('data-commit');
  const source = await metadata.getAttribute('data-source');
  assert.equal(await metadata.getAttribute('data-channel'),'development');
  await page.setViewportSize({width:800,height:560});
  for (const zh of [true,false]) {
    if (!zh) await click(page,'lang');
    const label = zh ? '使用说明与版本' : 'Help & version';
    const button = page.getByRole('button',{name:label,exact:true});
    for (const [channel,state,id,expected] of [
      ['development',source,commit,zh?'开发版':'Development'],
      ['preview','git','c'.repeat(40),zh?'预览版':'Preview'],
      ['custom','archive','a'.repeat(64),zh?'本地定制版':'Local custom build'],
      ['custom','modified','b'.repeat(40),zh?'本地定制版':'Local custom build'],
      ['development','unknown','',zh?'开发版':'Development']
    ]) {
      await metadata.evaluate((el,data)=>Object.assign(el.dataset,data),{channel,source:state,commit:id});
      await button.click();
      await details.waitFor();
      assert.equal(await page.locator('#panel-title').innerText(),'FaderWeave · '+manifest.version);
      assert.equal(await details.locator('strong').innerText(),expected);
      assert.equal(await details.locator('code').textContent(),id || (zh?'未知':'Unknown'));
      const origin = state==='archive' ? /归档来源|Archive origin/ :
        state==='modified' ? /本地有修改|Local changes/ : /构建提交|Build commit/;
      assert.match(await details.innerText(),origin);
      assert.ok(await details.evaluate(el=>el.scrollWidth<=el.clientWidth+1));
      await page.keyboard.press('Escape');
    }
  }
  assert.equal(await page.evaluate(()=>window.traffic.length),0);
  await page.close();
}

// Entirely synthetic. Use the File input path and the packaged renderer.
// The interface must not offer or name what this host does not have.
const foreign = {
  linux:/Windows|WASAPI|WebView|Hydra|Core Audio|macOS|⌘|全局|Global|托盘|tray/i,
  macos:/Windows|WASAPI|WebView|Hydra|PipeWire|Linux|托盘|tray/i
};
async function hostWording(name, engine) {
  const page = await create({platform:name});
  const shortcuts = name === 'macos';
  const plain = async where => {
    const text = await page.evaluate(()=>document.body.innerText + [...document.querySelectorAll('[title],[aria-label]')]
      .map(e=>(e.title ?? '') + ' ' + (e.ariaLabel ?? '')).join(' '));
    assert.doesNotMatch(text,foreign[name],name+': '+where);
  };
  for (const locale of ['zh','en']) {
    if (locale === 'en') await click(page,'lang');
    assert.equal(await page.locator('[data-action="hydra"],[data-action="remote"]').count(),0);
    await plain('Main view in '+locale);
    await click(page,'help');
    await page.waitForSelector('#studio-panel[open]');
    await plain('Help in '+locale);
    await click(page,'cancel-panel');
    await click(page,'macros');
    if (locale === 'zh') await click(page,'macro-starter');
    assert.equal(await page.locator('.macro-cell').count(),4);
    assert.equal(await page.locator('.macro-global').count() > 0,shortcuts);
    await plain('Macros in '+locale);
    await click(page,'macro-edit');
    assert.equal(await page.locator('#macro-global').isVisible(),shortcuts);
    await plain('Macro editor in '+locale);
    await click(page,'cancel-panel');
  }
  await click(page,'devices');
  await pick(page,'in1').selectOption(fixtures[0].key);
  await pick(page,'bus.A1').selectOption(fixtures[7].key);
  await plain('Devices');
  await click(page,'apply-devices');
  await strip(page,'in1').locator('[data-action="route"]').first().click();
  await click(page,'run-audio');
  await click(page,'confirm-start');
  await page.waitForFunction(engine=>document.querySelector('.audio-state.on')?.parentElement.innerText.includes(engine),engine);
  await plain('Mixing');
  if (!shortcuts) assert.equal(await count(page,'hotkeys'),0);
  await click(page,'stop-engine');
  await page.waitForSelector('[data-action="probe"]');
  await page.close();
}

async function linuxShortcuts() {
  // A desktop with system shortcuts. It can enable a key late or take it away.
  const keys = await create({platform:'linux',shortcuts:true});
  await click(keys,'macros');
  await click(keys,'macro-starter');
  await click(keys,'macro-edit');
  await keys.locator('#macro-key').press('Control+Shift+KeyM');
  await keys.locator('#macro-global').check();
  await click(keys,'macro-save');
  await click(keys,'cancel-panel');
  await keys.evaluate(()=>{window.holdKeys=true;});
  await click(keys,'probe');
  await click(keys,'macros');
  const answer = active => keys.evaluate(active=>{
    const {run,epoch} = window.traffic.filter(m=>m.action==='hotkeys').at(-1);
    window.respond({type:'hotkeys',run,epoch,active});
  },active);
  await keys.waitForSelector('.macro-cell[data-global="waiting"]');
  await answer(['Ctrl+Shift+M']);
  await keys.waitForSelector('.macro-cell[data-global="active"]');
  await answer([]);
  await keys.waitForSelector('.macro-cell[data-global="busy"]');
  for (const locale of ['zh','en']) {
    const text = await keys.evaluate(()=>document.querySelector('#macro-conflict').innerText +
      document.querySelector('.macro-cell[data-global="busy"]').innerText);
    assert.match(text,locale === 'zh' ? /系统设置/ : /system settings/);
    assert.doesNotMatch(text,/占用|In use|Windows/i);
    if (locale === 'zh') {
      await click(keys,'cancel-panel');
      await click(keys,'lang');
      await click(keys,'macros');
    }
  }
  await keys.close();
}

async function imports() {
  const page = await create();
  const send = (target,source) => page.locator('#vm-'+target).setInputFiles({
    name:target+'.xml',mimeType:'application/xml',buffer:Buffer.from(source)
  });
  const write = (count,fn) => Array.from({length:count},(_,i)=>fn(i+1)).join('');
  const xml = `<VBAudioVoicemeeterSettings>
    <VoiceMeeterDeviceConfiguration><InputDev index="1" name="Studio mic · USB"/>
      <OutputDev index="1" name="Studio headphones"/></VoiceMeeterDeviceConfiguration>
    <VoiceMeeterParameters>
    <VoiceMeeterParameters>
    ${write(8,i=>`<Strip index="${i}" dblevel="-3" mute="0" busa="${+(i===1)}"
        busb3="${+(i===8)}" layer8="-7" mono="${+(i===1)}"/>
      <Strip index="${i}" sendD="1"/><Bus index="${i}" dblevel="-2" mono="${i===7?2:0}" mute="0"/>`)}
    <Strip index="1" audibility_g="2" audibility_c="0"/>
    <StripGate index="1" thresin="-37" damping="-50" attack="8" hold="50" release="320"/>
    <LabelStrip1>Talk &amp; listen</LabelStrip1><LabelVirtualStrip3>Room</LabelVirtualStrip3>
    <LabelVirtualBus3>&lt;img src=x&gt;</LabelVirtualBus3>
    <VoiceMeeterStripEQ><Strip index="1" dblevel="7" mute="1"/></VoiceMeeterStripEQ>
    </VoiceMeeterParameters><VBANConfiguration><VBAN status="1"/></VBANConfiguration>
  </VBAudioVoicemeeterSettings>`;
  const buttons = `<VBAudioVoicemeeterMacroButtonMap><MacroButtonConfiguration>
    <MacroButton type="1" key="59" ctrl="1"><MB_Name>Talk</MB_Name><MB_InitRequest>Strip[0].Mute=1;</MB_InitRequest>
      <MB_OnRequest>Strip[0].Mute=1;</MB_OnRequest><MB_OffRequest>Strip[0].Mute=0;</MB_OffRequest></MacroButton>
    <MacroButton type="1"><MB_OnRequest>Strip[0].Mute=1;System.Run("ignored");</MB_OnRequest>
      <MB_OffRequest>Strip[0].Mute=0;</MB_OffRequest></MacroButton>
    <MacroButton type="0"><MB_OnRequest>Bus[0].Mute=1;</MB_OnRequest></MacroButton>
  </MacroButtonConfiguration></VBAudioVoicemeeterMacroButtonMap>`;
  await click(page,'import-vm');
  const apply = action(page,'apply-import');
  for (const invalid of ['<!DOCTYPE a [<!ENTITY x SYSTEM "file:///ignored">]>'+xml,
    xml.replace('index="8" dblevel','index="9" dblevel'),xml.replace('mute="0"','mute="3"'),
    xml.replace('dblevel="-3"','dblevel="NaN"'),xml.slice(0,-1),buttons,'x'.repeat(2*1024*1024+1)]) {
    await send('mix',invalid);
    await page.waitForSelector('.vm-attention:has-text("UTF-8")');
    assert.ok(await apply.isDisabled());
  }
  await send('mix',xml);
  await page.waitForSelector('[data-channel="bus.B3"]');
  await send('buttons',buttons);
  await page.waitForSelector('.vm-binding');
  assert.equal(await page.locator('.vm-binding').count(),1);
  assert.equal(await page.locator('.vm-binding kbd').innerText(),'Ctrl+F7');
  assert.equal(await page.locator('[data-global-key]').isChecked(),false);
  assert.equal(await page.locator('#studio-panel img').count(),0);
  assert.equal(await page.evaluate(()=>window.traffic.length + localStorage.length),0);
  await screenshot(page,'vm-preview');
  await click(page,'vm-match');
  await page.waitForSelector('.vm-match:has-text("2 / 2")');
  await apply.click();
  assert.equal(await page.locator('.strip').count(),16);
  assert.equal(await page.locator('.send-pad[aria-pressed=true]').count(),2);
  assert.match(await strip(page,'in1').innerText(),/Talk & listen/);
  assert.match(await strip(page,'in8').innerText(),/Room/);
  assert.match(await strip(page,'bus.B3').innerText(),/<img src=x>/);
  assert.equal(await page.locator('#workspace img').count(),0);
  assert.equal(await count(page,'start'),0);
  await screenshot(page,'vm-desk');
  await layouts(page,'large');
  await page.locator('.inputs [data-action="jump-bank"]').click();
  assert.ok(await page.locator('.desk').evaluate(el=>el.scrollLeft>0));
  await page.locator('.buses [data-action="jump-bank"]').click();
  assert.equal(await page.locator('.desk').evaluate(el=>el.scrollLeft),0);
  await click(page,'matrix');
  assert.equal(await page.locator('dialog td').count(),64);
  await page.keyboard.press('Escape');
  await click(page,'probe');
  const start = await page.evaluate(()=>window.traffic.at(-1));
  assert.ok(start.probe && start.inputs.every(t=>t.startsWith('probe')) && start.outputs.every(t=>t.startsWith('null')));
  assert.equal(start.plan.sends.length,64);
  assert.equal(start.plan.sends[0][0],10**(-5/20));
  assert.equal(start.plan.sends[63][0],10**(-9/20));
  assert.ok(start.plan.busSwap[6]);
  assert.deepEqual(start.plan.processing[0],[false,true,false,true,false,
    {threshold:-37,damping:-50,attack:8,hold:50,release:320}]);
  await page.keyboard.press('Control+F7');
  await page.waitForFunction(()=>window.traffic.at(-1).plan?.sends[0][0]===0);
  await click(page,'macros');
  await screenshot(page,'vm-buttons');
  assert.equal(await page.locator('.macro-pad').getAttribute('aria-pressed'),'true');
  await page.locator('.macro-pad').click();
  assert.equal(await page.locator('.macro-pad').getAttribute('aria-pressed'),'false');
  await page.keyboard.press('Control+F8');
  assert.equal(await count(page,'stop'),0);
  await page.keyboard.press('F8');
  await action(page,'probe').waitFor();
  assert.equal(await count(page,'stop'),1);
  assert.equal(await strip(page,'in1').locator('.mute').getAttribute('aria-pressed'),'false');
  await click(page,'devices');
  assert.ok(await page.locator('[data-size="inputs"]').isDisabled());
  assert.equal(await pick(page,'in1').inputValue(),dev('i',1));
  assert.equal(await pick(page,'bus.A1').inputValue(),dev('o',4));
  await pick(page,'in8').selectOption(dev('i',2));
  await pick(page,'bus.B3').selectOption(dev('o',5));
  await click(page,'apply-devices');
  assert.equal(await page.locator('.send-pad[aria-pressed=true]').count(),2);
  assert.equal(await page.locator('.assign').count(),16);
  await click(page,'graph');
  assert.equal(await page.locator('.node .assign').count(),16);
  await click(page,'mixer');
  await click(page,'save');
  await page.locator('#scene-title').fill('Imported');
  await click(page,'save-scene');
  assert.doesNotMatch(await page.evaluate(()=>JSON.stringify(localStorage)),/MB_InitRequest|VBAN|Studio headphones|System.Run/);
  await page.reload();
  await click(page,'scenes');
  await click(page,'load-scene');
  await action(page,'probe').waitFor();
  await page.keyboard.press('Control+F7');
  assert.equal(await strip(page,'in1').locator('.mute').getAttribute('aria-pressed'),'true');
  await click(page,'import-vm');
  await send('buttons',buttons);
  await page.waitForSelector('.vm-binding');
  await apply.click();
  assert.ok(await page.locator('#form-error').isVisible());
  await apply.click();
  await click(page,'devices');
  await pick(page,'in1').selectOption('');
  await click(page,'apply-devices');
  assert.equal(await page.locator('.send-pad[aria-pressed=true]').count(),1);
  await click(page,'macros');
  assert.equal(await page.locator('.macro-pad').count(),0);
  await click(page,'macro-starter');
  await click(page,'macro-edit');
  await page.locator('#macro-key').press('Control+F8');
  await click(page,'macro-save');
  // Clearing the device must not lift the hard mute. The newly created
  // local macro still toggles both ways without restoring the old route.
  const starter=page.locator('.macro-pad').first();
  assert.equal(await starter.getAttribute('aria-pressed'),'true');
  await page.keyboard.press('Control+F8');
  assert.equal(await starter.getAttribute('aria-pressed'),'false');
  await page.keyboard.press('Control+F8');
  assert.equal(await starter.getAttribute('aria-pressed'),'true');
  await page.close();

  const plain = await create();
  // A reviewed effects-only update must not bind devices or apply a second
  // button file. Use synthetic labels and deliberately different levels.
  const update = await create();
  const attach = (kind,body)=>update.locator('#vm-'+kind).setInputFiles({
    name:kind+'.xml',mimeType:'application/xml',buffer:Buffer.from(body)
  });
  const richer = xml.replace('audibility_g="2"','audibility_g="2" ColorPanelx="0.2" ColorPanely="0.7" denoiser_g="3"')
    .replace('dblevel="-3" mute="0"','dblevel="-1" mute="1"');
  await click(update,'import-vm');
  await attach('mix',richer);
  await update.locator('#vm-effects-only').check();
  assert.ok(await action(update,'apply-import').isDisabled());
  await click(update,'cancel-panel');
  await click(update,'import-vm');
  await attach('mix',xml);
  await update.waitForSelector('.vm-fx');
  await attach('buttons',buttons);
  await update.waitForSelector('.vm-binding');
  await click(update,'apply-import');
  await click(update,'import-vm');
  await attach('mix',richer);
  await update.waitForSelector('.vm-fx');
  await attach('buttons',buttons.replace('key="59"','key="58"').replace('Talk','Another'));
  await update.waitForSelector('.vm-binding');
  await update.locator('#vm-effects-only').check();
  assert.equal(await update.locator('.vm-binding').count(),0);
  assert.equal(await action(update,'vm-match').count(),0);
  await update.locator('.vm-fx summary').click();
  assert.match(await update.locator('.vm-fx-scope').innerText(),/IN 01 → A1/);
  assert.match(await update.locator('.vm-fx').innerText(),/0.2 \/ 0.7/);
  await screenshot(update,'vm-effects');
  await click(update,'apply-import');
  assert.ok(await update.locator('#form-error').isVisible());
  await click(update,'apply-import');
  assert.equal(await count(update,'start'),0);
  assert.equal(await count(update,'devices'),0);
  assert.equal(await strip(update,'in1').locator('.mute').getAttribute('aria-pressed'),'false');
  await legacyWorkflow(update);
  await update.locator('#wf-scope').selectOption('in1:A1');
  await update.locator('[data-kind="voiceColor"] .wf-pick').click();
  const xy=update.locator('[data-wf-pad="xy"]');
  await xy.focus();
  await xy.press('ArrowLeft');
  assert.equal(Number(await update.locator('[data-wf-number="0"]').inputValue()),0.199);
  await screenshot(update,'vm-xy');
  await update.locator('[data-wf="close"]').click();
  await click(update,'probe');
  const fxStart=await update.evaluate(()=>window.traffic.find(msg=>msg.action==='start'));
  assert.equal(fxStart.plan.processing[0][1],false);
  assert.equal(fxStart.plan.sends[0][0],10**(-5/20));
  assert.deepEqual(fxStart.plan.racks[0][2][0],['voiceColor',0,0,0.199,0.7]);
  assert.doesNotMatch(JSON.stringify(fxStart),/Color XY|Denoiser|Another/);
  await update.keyboard.press('Control+F7');
  await update.waitForFunction(()=>window.traffic.at(-1).plan?.sends[0][0]===0);
  await update.keyboard.press('F8');
  await action(update,'probe').waitFor();
  await update.close();
  await click(plain,'import-vm');
  await plain.locator('#vm-buttons').setInputFiles({name:'buttons.xml',mimeType:'application/xml',buffer:Buffer.from(buttons)});
  await plain.waitForSelector('.vm-binding');
  await plain.locator('[data-global-key]').check();
  await click(plain,'apply-import');
  assert.equal(await count(plain,'hotkeys'),0);
  await plain.evaluate(()=>{window.busyKey='Ctrl+F7';});
  await click(plain,'probe');
  await plain.waitForSelector('#alerts [data-action="macros"]');
  await click(plain,'macros');
  await plain.waitForSelector('.macro-cell[data-global="busy"]');
  await screenshot(plain,'hotkey-conflict');
  await plain.evaluate(()=>{window.busyKey=null;});
  await click(plain,'macro-retry');
  await plain.waitForSelector('.macro-cell[data-global="active"]');
  await screenshot(plain,'hotkey-active');
  await click(plain,'cancel-panel');
  await strip(plain,'in1').locator('input[type="range"]').focus();
  await plain.keyboard.press('Control+F7');
  // Windows owns the combination. DOM delivery must not double-toggle it.
  assert.equal(await strip(plain,'in1').locator('.mute').getAttribute('aria-pressed'),'false');
  const signal = async (serial, stale=false) => plain.evaluate(({serial,stale})=>{
    const reg=window.traffic.filter(m=>m.action==='hotkeys').at(-1);
    window.respond({type:'hotkey',key:'Ctrl+F7',run:reg.run,epoch:reg.epoch-(stale?1:0),serial,time:Date.now()});
  },{serial,stale});
  await signal(1,true);
  assert.equal(await count(plain,'keyState'),0);
  await signal(1);
  await signal(1);
  assert.equal(await count(plain,'keyState'),1);
  assert.equal(await strip(plain,'in1').locator('.mute').getAttribute('aria-pressed'),'true');
  await click(plain,'macros');
  await click(plain,'macro-edit');
  await plain.locator('#macro-key').focus();
  assert.deepEqual(await plain.evaluate(()=>window.traffic.at(-1).keys),[]);
  await plain.locator('#macro-title').focus();
  await plain.waitForFunction(()=>window.traffic.at(-1)?.keys?.length===1);
  await click(plain,'macro-back');
  await plain.waitForSelector('.macro-cell[data-global="active"]');
  await signal(2);
  assert.equal(await plain.locator('.macro-pad').getAttribute('aria-pressed'),'false');
  await click(plain,'macro-global');
  assert.deepEqual(await plain.evaluate(()=>window.traffic.at(-1).keys),[]);
  await click(plain,'cancel-panel');
  await plain.keyboard.press('F8');
  await action(plain,'probe').waitFor();
  await signal(3);
  assert.equal(await strip(plain,'in1').locator('.mute').getAttribute('aria-pressed'),'false');
  await click(plain,'undo');
  await click(plain,'macros');
  assert.equal(await plain.locator('.macro-pad').count(),0);
  await plain.close();

  // A host event can arrive while an FX graph is open. Update only the
  // connection status, keeping the active editor and its undo scope intact.
  const patch=await create();
  await click(patch,'import-vm');
  await patch.locator('#vm-buttons').setInputFiles({name:'route.xml',mimeType:'application/xml',
    buffer:Buffer.from(buttons.replaceAll('Strip[0].Mute','Strip[0].A1'))});
  await patch.waitForSelector('.vm-binding');
  await patch.locator('[data-global-key]').check();
  await click(patch,'apply-import');
  await click(patch,'probe');
  await patch.waitForFunction(()=>window.traffic.some(m=>m.action==='hotkeys'&&m.keys.length));
  await legacyWorkflow(patch);
  await patch.locator('#wf-scope').selectOption('in1:A1');
  await patch.locator('[data-wf=note]').click();
  await patch.locator('#wf-text').fill('Guest');
  await patch.evaluate(()=>{
    const reg=window.traffic.filter(m=>m.action==='hotkeys').at(-1);
    window.respond({type:'hotkey',key:'Ctrl+F7',run:reg.run,epoch:reg.epoch,serial:1,time:Date.now()});
  });
  await patch.waitForSelector('.wf-status:not(.wf-warning)',{timeout:3000});
  assert.equal(await patch.locator('#wf-text').inputValue(),'Guest');
  await patch.locator('[data-wf=undo]').click();
  await patch.waitForSelector('.wf-status:not(.wf-warning)',{timeout:3000});
  await patch.close();
}

async function recording() {
  const page=await create();
  page.setDefaultTimeout(15000);
  const button=key=>page.locator('[data-wf="'+key+'"]').first();
  const wf=key=>button(key).click();
  const scope=id=>page.locator('#wf-scope').selectOption(id);
  const status=page.locator('main > .take-status');
  const tap=page.locator('[data-wf-node=rec]');
  const last=()=>page.evaluate(()=>window.traffic.filter(m=>m.action==='record').at(-1));
  const reply=(phase,frames=0,reason='none',slot=0,run=1)=>page.evaluate(data=>window.respond(data),
    {type:'record',run,slot,phase,frames,reason});
  await legacyWorkflow(page);
  await scope('bus.A1');
  await wf('recorder');
  assert.ok(await button('rec-start').isDisabled());
  await wf('close');
  await click(page,'probe');
  await click(page,'workflow');
  await scope('bus.A1');
  await wf('recorder');
  assert.equal(await tap.count(),1);
  assert.equal(await count(page,'record'),0);
  await wf('rec-start');
  assert.deepEqual(await last(),{action:'record',op:'start',run:1,slot:0});
  await reply('failed',0,'unavailable',1);
  await reply('failed',0,'unavailable',0,9);
  assert.equal(await status.getAttribute('data-phase'),'selecting');
  await reply('cancelled');
  await wf('rec-start');
  await reply('opening');
  await reply('recording',48000*73);
  assert.equal(await tap.locator('.wf-rec-time').textContent(),'00:01:13');
  assert.ok(await button('delete').isDisabled());
  await page.locator('#wf-preset').selectOption('stream');
  await wf('preset');
  assert.equal(await tap.count(),1);
  await scope('bus.A2');
  await wf('recorder');
  assert.ok(await button('rec-start').isDisabled());
  await page.setViewportSize({width:800,height:560});
  const badge=page.locator('#workflow .take-status button');
  const rect=await badge.boundingBox();
  assert.ok(rect && rect.x+rect.width<=800 && rect.y+rect.height<=560);
  await badge.click();
  assert.deepEqual(await last(),{action:'record',op:'stop',run:1,slot:0});
  await reply('recording',48000*74);
  assert.equal(await status.getAttribute('data-phase'),'finishing');
  await reply('saved',48000*75);
  await scope('bus.A1');
  await wf('recorder');
  await wf('rec-start');
  await reply('recording',1);
  await wf('close');
  const sent = await page.evaluate(()=>window.traffic.length);
  await page.locator('#appearance').click();
  await page.locator('[data-palette=amber]').click();
  await page.locator('#appearance').click();
  await page.locator('[data-choice=custom]').click();
  await page.fill('#theme-hex','#96d5ff');
  await page.locator('[data-choice=apply]').click();
  assert.equal(await page.evaluate(()=>window.traffic.length),sent);
  await reply('recording',48000);
  assert.equal(await status.getAttribute('data-phase'),'recording');
  assert.equal(await status.locator('time').textContent(),'00:00:01');
  await status.locator('button').click();
  assert.equal(await count(page,'stop'),0);
  await reply('failed',48000,'overflow');
  assert.equal(await status.getAttribute('data-phase'),'failed');
  await status.locator('button').click();
  await click(page,'workflow');
  await scope('bus.A1');
  await wf('recorder');
  await wf('rec-start');
  await reply('recording',100);
  await page.keyboard.press('F8');
  await page.locator('#workflow').waitFor({state:'hidden'});
  await click(page,'probe');
  assert.equal(await count(page,'start'),1);
  await reply('saved',3200);
  await click(page,'probe');
  assert.equal(await count(page,'start'),2);
  assert.equal(await count(page,'devices'),0);
  assert.equal(await count(page,'hotkeys'),0);
  assert.equal(await count(page,'record'),6);
  await click(page,'workflow');
  await scope('bus.A1');
  await wf('recorder');
  await wf('rec-start');
  // The mix shut down before the native side saw the start request.
  await page.keyboard.press('F8');
  await page.locator('#workflow').waitFor({state:'hidden'});
  assert.equal(await status.getAttribute('data-phase'),'failed');
  await click(page,'probe');
  assert.equal(await count(page,'start'),3);
  await click(page,'stop-engine');
  await page.close();
}

async function workflow() {
  if (panelMode) return;
  const page=await create();
  page.setDefaultTimeout(15000);
  const wf=key=>page.locator('[data-wf="'+key+'"]').first().click();
  const preset=async id=>{
    await page.locator('#wf-preset').selectOption(id);
    await wf('preset');
  };
  const nodes=()=>page.locator('[data-wf-node]').count();
  const visible=async(width,height)=>{
    await page.setViewportSize({width,height});
    await page.waitForTimeout(100);
    assert.ok(await page.evaluate(()=>{
      const modal=document.querySelector('#workflow');
      const close=modal.querySelector('[data-wf=close]').getBoundingClientRect();
      return modal.scrollWidth<=modal.clientWidth+1 && close.right<=innerWidth+1 && close.width>0;
    }),'Canvas controls at '+width);
  };
  await legacyWorkflow(page);
  assert.equal(await nodes(),2);
  await preset('parallel');
  assert.equal(await nodes(),5);
  assert.equal(await page.locator('[data-wf-link]').count(),5);
  await wf('dry');
  assert.equal(await page.locator('#workflow').getAttribute('data-bypass'),'true');
  await wf('wet');
  await wf('note');
  const text=page.locator('#wf-text');
  await text.fill('Cue <img src=x onerror=bad()>');
  await text.blur();
  assert.equal(await page.locator('#workflow img').count(),0);
  await wf('undo');
  await wf('redo');
  await page.locator('#wf-search').fill('gain');
  const beforeCandidate=await nodes();
  await checkImeKey(page.locator('#wf-search'),'Enter');
  assert.equal(await nodes(),beforeCandidate);
  await page.locator('[data-wf-add=gain]').click();
  const number=page.locator('[data-wf-number="0"]');
  await number.fill('-8');
  await number.blur();
  await wf('arrange');
  await page.locator('#wf-scope').selectOption('bus.A1');
  await preset('headphones');
  await page.locator('#wf-scope').selectOption('in1:A1');
  assert.equal(await nodes(),7);
  await wf('close');
  await click(page,'save');
  await page.locator('#scene-title').fill('Graph rehearsal');
  await click(page,'save-scene');
  const racks=await page.evaluate(()=>JSON.parse(localStorage.getItem('fw.studio.scenes.v1'))[0].racks);
  assert.equal(racks['in1:A1'].nodes.find(n=>n.kind==='gain').values[0],-8);
  assert.match(racks['in1:A1'].nodes.find(n=>n.kind==='note').text,/Cue/);
  await click(page,'probe');
  const start=await page.evaluate(()=>window.traffic.find(msg=>msg.action==='start'));
  assert.equal(start.plan.racks.length,2);
  assert.doesNotMatch(JSON.stringify(start),/Cue|caption|onerror|links/);
  await click(page,'graph');
  await page.locator('.graph-route [data-action=workflow]').click();
  await page.locator('#wf-scope').selectOption('in1:A1');
  await wf('dry');
  const op=()=>page.evaluate(()=>window.traffic.filter(msg=>msg.action==='mix').at(-1)?.plan);
  assert.equal((await op()).racks.length,1);
  await wf('wet');
  assert.equal((await op()).racks.length,2);
  await preset('sixband');
  await page.locator('[data-wf-pad="eq"]').waitFor();
  assert.equal(await page.locator('[data-wf-band]').count(),6);
  await page.locator('[data-wf-band="n3"]').click();
  await page.locator('[data-wf-number="1"]').fill('4');
  await page.locator('[data-wf-number="1"]').blur();
  assert.equal((await op()).racks[0][2][2][4],4);
  const pad=await page.locator('[data-wf-pad="eq"]').boundingBox();
  await page.mouse.move(pad.x+pad.width*.65,pad.y+pad.height*.35);
  await page.mouse.down();
  await page.mouse.move(pad.x+pad.width*.7,pad.y+pad.height*.25);
  await page.mouse.up();
  assert.notEqual((await op()).racks[0][2][2][4],4);
  await wf('undo');
  assert.equal((await op()).racks[0][2][2][4],4);
  await page.locator('[data-rack="copy"]').click();
  await page.locator('#wf-scope').selectOption('bus.A1');
  await page.locator('[data-rack="paste"]').click();
  assert.deepEqual((await op()).racks[0][2],(await op()).racks[1][2]);
  await page.locator('#wf-scope').selectOption((await page.locator('#wf-scope option').first().getAttribute('value')));
  await wf('undo');
  assert.equal((await op()).racks[1][2].length,2);
  await wf('redo');
  assert.deepEqual((await op()).racks[0][2],(await op()).racks[1][2]);
  await preset('room');
  await page.locator('[data-wf-node="n2"] .wf-pick').click();
  await page.locator('[data-wf-pad="xy"]').waitFor();
  // Keep sending, as the engine does. A single reading expires after 1.2 seconds.
  await page.waitForFunction(()=>{
    window.respond({type:'levels',run:window.activeRun,resyncs:0,values:Array.from({length:6},()=>[-19,-20,false])});
    return document.querySelector('.rack-level meter')?.value===-19;
  },undefined,{polling:100});
  for(const [w,h] of [[800,560],[1024,700],[1280,720],[1440,900]]) await visible(w,h);
  await page.keyboard.press('F8');
  await page.locator('#workflow').waitFor({state:'hidden'});
  await action(page,'probe').waitFor();
  assert.equal(await count(page,'devices'),0);
  assert.equal(await count(page,'hotkeys'),0);
  await click(page,'rehearse');
  for(const lang of ['zh','en']) {
    if(lang==='en') await click(page,'lang');
    await click(page,'workflow');
    await preset('empty');
    const instructions=async()=> (await op()).racks.flatMap(row=>row[2]);
    for (const [kind,query,wet] of [['dualEcho',lang==='zh'?'双抽头':'two-tap',4],['shortIR',lang==='zh'?'卷积':'convolution',0]]) {
      await page.locator('#wf-search').fill(query);
      await page.locator(`[data-wf-add="${kind}"]`).click();
      const amount=page.locator(`[data-wf-number="${wet}"]`);
      await amount.fill('34');
      await amount.blur();
      assert.ok((await instructions()).some(row=>row[0]===kind && row.at(-1)===34));
      await wf('undo');
      assert.ok(!(await instructions()).some(row=>row[0]===kind && row.at(-1)===34));
      await wf('redo');
    }
    await page.locator('#wf-search').fill('');
    await wf('fit');
    await page.locator('[data-kind="dualEcho"] .wf-pick').click();
    await page.waitForTimeout(150);
    await screenshot(page,'space-'+lang);
    await preset('room');
    await page.locator('[data-wf-node="n2"] .wf-pick').click();
    await page.waitForTimeout(150);
    await screenshot(page,'effects-'+lang);
    if (process.argv.includes('--effects-previews')) {
      const target=new URL('../../docs/images/effects-'+lang+'.png',import.meta.url);
      await page.screenshot({path:fileURLToPath(target),animations:'disabled'});
    }
    await page.locator('#wf-scope').selectOption('bus.A2');
    await preset('headphones');
    await wf('recorder');
    await wf('rec-start');
    const frame=(phase,frames)=>page.evaluate(({phase,frames})=>{
      window.respond({type:'record',run:window.activeRun,slot:1,phase,frames,reason:'none'});
    },{phase,frames});
    await frame('recording',48000*93);
    await wf('fit');
    await page.waitForTimeout(180);
    await screenshot(page,'recording-'+lang);
    if (process.argv.includes('--record-previews')) {
      const target=new URL('../../docs/images/recording-'+lang+'.png',import.meta.url);
      await page.screenshot({path:fileURLToPath(target),animations:'disabled'});
    }
    await wf('rec-stop');
    await frame('saved',48000*94);
    await wf('close');
    await page.locator('main > .take-status button').click();
  }
  await click(page,'stop-engine');
  await page.close();
}

async function rehearseWithPhone(page) {
  const send=data=>page.evaluate(data=>window.respond('remote:'+JSON.stringify(data)),data);
  const last=type=>page.evaluate(type=>window.remote.findLast(m=>m.type===type),type);
  await click(page,'remote');
  assert.equal(await action(page,'remote-start').count(),0);
  await page.keyboard.press('Escape');
  await page.evaluate(()=>window.respond('remote:attached'));
  assert.equal((await last('ready')).type,'ready');
  const origin='https://desk.example.invalid:8765';
  await send({type:'configured',origin});
  await click(page,'rehearse');
  await page.waitForSelector('.node');
  await click(page,'remote');
  await click(page,'remote-start');
  const {run,epoch}=await last('start');
  const view=await last('view');
  assert.ok(run && epoch && view.mode==='probe' && view.rows.length===9);
  const expires=Date.now()+85000, device='x'.repeat(16);
  await send({type:'invitation',epoch,url:origin+'/#'+'x'.repeat(32),expires});
  await page.waitForSelector('canvas[data-painted=true]');
  await send({type:'pending',epoch,device,name:'<img onerror=bad()>',code:'0'.repeat(6),expires});
  assert.equal(await page.locator('[data-grant]').count(),9);
  assert.equal(await page.locator('[data-grant]:checked,.remote-verify img').count(),0);
  await page.locator('[data-grant=in2]').check();
  await click(page,'remote-approve');
  assert.deepEqual((await last('approve')).ids,['in2']);
  assert.equal(await page.evaluate(()=>window.watching),true);
  return {send,last,device,epoch,run,view};
}

async function pairing() {
  const page=await create();
  await page.setViewportSize({width:800,height:560});
  const {send,last,device,epoch,run,view}=await rehearseWithPhone(page);
  const edit={type:'edit',device,epoch,run,revision:view.revision,field:'mute',value:true};
  for (const [seq,id,ok] of [[1,'in1',false],[2,'in2',true],[2,'in2',false]]) {
    await send({...edit,seq,id,time:Date.now()});
    assert.equal((await last('ack')).ok,ok);
  }
  await page.waitForSelector('[data-node=in2] .node-flag');
  await click(page,'remote-revoke');
  assert.equal((await last('revoke')).device,device);
  assert.equal(await page.evaluate(()=>window.watching),false);
  await click(page,'remote-stop');
  await click(page,'remote-start');
  await send({type:'stopped',epoch});
  assert.ok((await last('start')).epoch>epoch);
  assert.equal(await action(page,'remote-stop').count(),1);
  await page.keyboard.press('Escape');
  await click(page,'stop-engine');
  assert.ok((await last('stop')).epoch>epoch);
  assert.equal(await count(page,'devices'),0);
  assert.equal(await count(page,'hotkeys'),0);
  await page.close();
}

async function interview() {
  const context = await browser.newContext({reducedMotion:'reduce',locale:'zh-CN'});
  const page = await create({context});
  await click(page,'deck');
  assert.ok(await page.evaluate(()=>window.padRequested));
  const pad = await create({context,padOwner:page});
  await pad.waitForSelector('body[data-mode=idle]');
  // Rehearsal must leave even unsaved changes and the undo stack untouched.
  await strip(page,'in4').locator('.mute').click();
  await click(page,'rehearse');
  await pad.waitForSelector('body[data-mode=probe] article');
  assert.equal(await count(page,'devices'),0);
  assert.equal(await count(page,'hotkeys'),0);
  const start = await page.evaluate(()=>window.traffic.find(x=>x.action==='start'));
  assert.ok(start.probe && start.inputs.length===5 && start.outputs.length===4);
  assert.equal(start.plan.sends.filter(([l])=>l).length,15);
  assert.equal(await page.locator('.node').count(),9);
  assert.equal(await page.locator('.wire').count(),15);
  const mic = pad.locator('article[data-id=in2]');
  const mute = mic.locator('[data-cmd=mute]');
  await pad.waitForFunction(()=>document.querySelector('.level i').style.transform !== 'scaleX(0)');
  await checkPadTheme(page,pad,screenshot);
  await pad.waitForSelector('#lock[aria-pressed=false]');
  await pad.locator('#lock').click();
  await pad.waitForSelector('main[inert]');
  await pad.locator('#lock').click();
  await previewPadMute(page,mute);
  await page.locator('[data-node=in2] .node-flag').waitFor();
  await mic.locator('[aria-pressed=true]').waitFor();
  assert.deepEqual(await page.evaluate(()=>window.traffic.filter(m=>m.action==='mix').at(-1).plan.sends),
    start.plan.sends.map((pair,i)=>i>=4 && i<8 ? [0,0] : pair));
  await mic.locator('[data-cmd=down]').click();
  await mic.locator('output').filter({hasText:'7.0'}).waitFor();
  await click(page,'undo');
  await mic.locator('output').filter({hasText:'6.0'}).waitFor();
  if (process.argv.includes('--previews')) {
    // Independent synthetic meter envelopes for the documentation only.
    await page.evaluate(()=>{
      const start = performance.now();
      window.previewTick = setInterval(()=>{
        const t = (performance.now()-start)/1000;
        const values = Array.from({length:9},(_,i)=>{
          const value = -24 + 9*Math.sin(5*t+i) + 5*Math.sin(17*t+2*i) + 4*Math.cos(31*t+i);
          return [value,value-3,false];
        });
        window.respond({type:'levels',run:1,resyncs:0,values});
      },40);
    });
    await page.waitForTimeout(4100);
    await pad.mouse.move(1,1);
    await page.mouse.move(1,1);
  }
  for (const locale of ['zh','en']) {
    if (process.argv.includes('--previews')) {
      await pad.setViewportSize({width:394,height:956});
      for (const [window,name] of [[page,'interview'],[pad,'control-pad']]) {
        const path = fileURLToPath(new URL('../../docs/images/'+name+'-'+locale+'.png',import.meta.url));
        await window.screenshot({path,animations:'disabled'});
      }
    }
    for (const [width,height] of [[320,640],[394,906],[810,850]]) {
      await pad.setViewportSize({width,height});
      assert.ok(await pad.evaluate(()=>document.documentElement.scrollWidth<=innerWidth &&
        [...document.querySelectorAll('button')].filter(b=>b.offsetHeight).every(b=>b.offsetHeight>=44 && b.scrollWidth<=b.clientWidth+2)));
      if (width===394 && locale==='zh') {
        await page.evaluate(()=>window.respond({type:'levels',run:1,resyncs:0,values:Array.from({length:9},(_,i)=>[-8-i*3,-20-i,false])}));
        await pad.mouse.move(1,1);
        await screenshot(pad,'pad-zh');
        await screenshot(page,'interview-zh');
      }
    }
    await click(page,'lang');
    await pad.waitForFunction(lang=>document.documentElement.lang.startsWith(lang),locale==='zh'?'en':'zh');
  }
  await page.evaluate(()=>clearInterval(window.previewTick));
  await pad.locator('[data-bank=outputs]').click();
  assert.equal(await pad.locator('article').count(),4);
  await pad.locator('[data-id="bus.A4"] [data-cmd=favorite]').click();
  await pad.locator('[data-bank=inputs]').click();
  await mic.locator('[data-cmd=favorite]').click();
  await pad.locator('[data-bank=favorites]').click();
  assert.equal(await pad.locator('article').count(),2);
  await pad.locator('[data-id="bus.A4"] [data-cmd=mute]').click();
  await page.locator('[data-node="bus.A4"] .node-flag').waitFor();
  await click(page,'undo');
  await page.locator('#graph-source').selectOption('in2');
  await page.locator('#graph-bus').selectOption('bus.A3');
  const link=page.locator('#graph-link');
  assert.equal(await link.getAttribute('aria-pressed'),'false');
  await link.click();
  await page.locator('#alerts .warning').waitFor();
  await click(page,'undo');
  assert.equal(await page.locator('#alerts .warning').count(),0);
  await page.locator('#graph-source').selectOption('in1');
  await page.locator('#graph-bus').selectOption('bus.A2');
  await page.locator('#graph-send').press('ArrowLeft');
  await page.waitForFunction(()=>[...document.querySelectorAll('[data-send="in1:A2"]')].every(e=>e.textContent.includes('0.5')));
  await page.locator('#graph-isolate').click();
  assert.equal(await page.locator('.wire').count(),4);
  // Click opens the percent editor; Enter on the unchanged value resets.
  await page.locator('#zoom').click();
  await page.locator('.zoom-editor').waitFor({ state: 'visible' });
  await page.keyboard.press('Enter');
  await page.waitForFunction(()=>document.querySelector('#zoom').textContent==='100%');
  const before = await count(page,'mix');
  await page.locator('.viewport').hover();
  await page.mouse.wheel(0,-120);
  await page.waitForFunction(()=>parseInt(document.querySelector('#zoom').textContent)>100);
  assert.equal(await count(page,'mix'),before);
  await click(page,'stop-engine');
  await pad.waitForSelector('body[data-mode=idle]');
  assert.equal(await pad.locator('article').count(),0);
  assert.equal(await strip(page,'in4').locator('.mute').getAttribute('aria-pressed'),'true');
  await click(page,'undo');
  assert.equal(await strip(page,'in4').locator('.mute').getAttribute('aria-pressed'),'false');
  await page.evaluate(()=>window.respond('control:off'));
  await context.close();
}

// The public preview never opens the device dialog or displays endpoint labels.
async function previews() {
  const page = await create();
  await click(page,'probe');
  await page.evaluate(()=>{
    const start = performance.now();
    const tick = () => {
      const t = (performance.now()-start)/1000;
      const values = Array.from({length:6},(_,i)=>{
        const value = -22 + 7*Math.sin(4*t+i) + 4*Math.sin(13*t+2*i) + 3*Math.cos(27*t+i);
        return [value,value-3,false];
      });
      window.respond({type:'levels',run:1,resyncs:0,values});
    };
    tick();
    window.setInterval(tick,40);
  });
  await page.waitForFunction(()=>document.querySelector('.chart-line')?.getAttribute('d').split(' L').length >= 76,
    undefined,{timeout:10000});
  for (const lang of ['zh','en']) {
    if (lang === 'en') await click(page,'lang');
    await page.mouse.move(1,1);
    assert.equal(await count(page,'devices'),0);
    assert.equal(await page.evaluate(()=>window.traffic[0].probe),true);
    const target = new URL('../../docs/images/studio-'+lang+'.png',import.meta.url);
    await page.screenshot({path:fileURLToPath(target),animations:'disabled'});
  }
  await page.close();
}

// Numeric entry for range inputs, via the shared helper contract in
// apps/console/numeric-entry.mjs: a range marked data-numeric gets a
// sibling .numeric-entry button; activating it swaps in a .numeric-editor
// text field, and Enter commits through the range's own input/change events.
// All flows stay on the simulated host with synthetic data.
async function numericEntryChecks() {
  // Open the listener draft: rehearsal + a ready audition, then the submix
  // candidate. Mirrors the setup in audition_checks.mjs.
  const openDraft = async page => {
    const button = key=>page.locator('[data-action="'+key+'"]').first();
    await click(page,'probe');
    await button('stop-engine').waitFor();
    await click(page,'stop-engine');
    await click(page,'rehearse');
    await button('audition-open').press('Enter');
    await button('audition-prepare').press('Enter');
    const run = await page.evaluate(()=>window.activeRun);
    await page.evaluate(({run})=>window.respond({type:'audition',state:'ready',run,id:1,frames:144000,side:2,
      rows:[{original:-22,trim:-2.1,matched:-24.1,peak:-5.8,latency:0},
            {original:-24,trim:-0.1,matched:-24.1,peak:-1.1,latency:37},
            {original:-18.3,trim:-5.8,matched:-24.098,peak:-4.03,latency:480}],
      bars:Array.from({length:48},(_,i)=>Math.round(290+180*Math.cos(i/4)))}),{run});
    const root = page.locator('.audition');
    await root.locator('[data-candidate]').selectOption('submix');
    await root.locator('.programme-draft').waitFor();
    return root;
  };
  // Click the entry button for a range, then return the editor field.
  const openEditor = async scope => {
    const entry = scope.locator('.numeric-entry').first();
    await entry.waitFor();
    await entry.click();
    const editor = scope.locator('.numeric-editor').first();
    await editor.waitFor();
    return editor;
  };
  // Submix fader and ambience wet sliders share one draft page.
  {
    const page = await create();
    const root = await openDraft(page);
    const row = root.locator('[data-fader="0"]');
    await row.locator('select').selectOption('independent');
    const range = row.locator('input[type="range"][data-numeric]');
    await range.waitFor();
    await range.isEnabled();
    const initial = await range.inputValue();
    const editor = await openEditor(row);
    await editor.fill('-6');
    await editor.press('Enter');
    await page.waitForFunction(()=>document.querySelector('[data-fader="0"] input[type="range"]')?.value==='-6');
    assert.equal(await range.inputValue(),'-6');
    assert.match(await row.locator('output').innerText(),/→ -6\.0 dB/);
    // Esc cancels: the typed value never reaches the slider or the output.
    const editor2 = await openEditor(row);
    await editor2.fill('-3');
    await editor2.press('Escape');
    assert.equal(await range.inputValue(),'-6');
    assert.match(await row.locator('output').innerText(),/→ -6\.0 dB/);
    assert.notEqual(initial,'-6');
    // Ambience wet slider: room pre-delay, committed through the same path.
    await root.locator('[data-room]').check();
    const delay = root.locator('[data-room-level="delayMs"]');
    await delay.waitFor();
    const delayEditor = await openEditor(delay.locator('xpath=ancestor::label'));
    await delayEditor.fill('42');
    await delayEditor.press('Enter');
    await page.waitForFunction(()=>document.querySelector('[data-room-level="delayMs"]')?.value==='42');
    assert.equal(await delay.inputValue(),'42');
    assert.equal(await delay.locator('xpath=preceding-sibling::output[1]').innerText(),'42 ms');
    await page.close();
  }
  // Graph route editor: #graph-send (Studio local mix only) takes typed dB.
  {
    const page = await create();
    await click(page,'graph');
    // The default edge may be disconnected; pick a pair and connect it.
    await page.locator('#graph-source').selectOption('in1');
    await page.locator('#graph-bus').selectOption('bus.A2');
    const send = page.locator('#graph-send');
    await send.waitFor();
    if (await send.isDisabled()) await page.locator('#graph-link').click();
    await page.waitForFunction(()=>!document.querySelector('#graph-send')?.disabled);
    const before = await send.inputValue();
    const editor = await openEditor(page.locator('.graph-route'));
    await editor.fill('-2.5');
    await editor.press('Enter');
    await page.waitForFunction(()=>document.querySelector('#graph-send')?.value==='-2.5');
    assert.equal(await send.inputValue(),'-2.5');
    assert.notEqual(before,'-2.5');
    const id = await send.getAttribute('data-id');
    assert.match(await page.locator(`.graph-route [data-send="${id}"]`).textContent(),/−2\.5 dB/);
    await page.close();
  }
  // Canvas widget: the existing .fx-value entry still commits on Enter,
  // and Enter on the XY pad opens an editor for the first parameter.
  {
    const page = await create();
    await click(page,'graph');
    if (await page.locator('#graph-link').getAttribute('aria-pressed')==='false')
      await page.locator('#graph-link').click();
    await page.locator('.graph-route [data-action=workflow]').click();
    await page.locator('[data-patch=gain]').click();
    const card = page.locator('.fx-card[data-fx-key$="/n1"]');
    const field = card.locator('[data-fx-param="0"]');
    await field.click();
    const entry = card.locator('[data-fx-number="0"]');
    await entry.waitFor();
    await entry.fill('-7');
    await entry.press('Enter');
    assert.equal(await field.getAttribute('aria-valuenow'),'-7');
    // XY pad: add a two-parameter node, focus the pad, Enter opens an editor.
    await page.locator('.graph-route [data-action=workflow]').click();
    await page.locator('[data-patch=voiceColor]').click();
    // Scope to the card: the node library's entry carries data-kind too.
    const xyCard = page.locator('.fx-card[data-kind=voiceColor]').first();
    const xy = xyCard.locator('[data-fx-xy]');
    await xy.waitFor();
    await xy.focus();
    await page.keyboard.press('Enter');
    const xyEntry = xyCard.locator('[data-fx-number="0"]');
    await xyEntry.waitFor();
    const before = await xyCard.locator('[data-fx-param="0"]').getAttribute('aria-valuenow');
    await xyEntry.fill(before === '0' ? '0.25' : '0');
    await xyEntry.press('Enter');
    assert.equal(await xyCard.locator('[data-fx-param="0"]').getAttribute('aria-valuenow'),
      before === '0' ? '0.25' : '0');
    await page.close();
  }
  // Deck gain typing lives in quick-panel layouts (panel-view quickCards);
  // the default pad uses rowCard steppers, so it is covered by
  // tests/numeric-entry-deck.test.mjs and the pad stepper checks above.
}

const panelMode = ['--panel-bench','--panel-nodes','--panel-fx','--panel-hosts','--panel-pair','--panel-only'].find(arg=>process.argv.includes(arg));
async function panels() {
  const fixture = {browser,create,click:(page,key)=>key==='workflow'?legacyWorkflow(page):click(page,key),screenshot,rehearseWithPhone};
  if (panelMode==='--panel-pair') {
    console.log('START panel pair');
    const result = await checkPanelPair(fixture);
    console.log('PASS panel pair');
    return result;
  }
  if (panelMode==='--panel-hosts') {
    console.log('START panel hosts');
    const result = await checkPanelHosts(fixture);
    console.log('PASS panel hosts');
    return result;
  }
  if (panelMode==='--panel-fx') {
    console.log('START processor panel');
    const result = await checkProcessorPanel(fixture);
    console.log('PASS processor panel');
    return result;
  }
  if (panelMode!=='--panel-nodes') {
    console.log('START quick panel');
    await checkPanel(fixture);
    console.log('PASS quick panel');
  }
  if (panelMode==='--panel-bench') return;
  console.log('START node panel');
  await checkNodePanel(fixture);
  console.log('PASS node panel');
  if (panelMode==='--panel-nodes') return;
  console.log('START processor panel');
  await checkProcessorPanel(fixture);
  console.log('PASS processor panel');
  console.log('START panel pair');
  await checkPanelPair(fixture);
  console.log('PASS panel pair');
  console.log('START panel hosts');
  await checkPanelHosts(fixture);
  console.log('PASS panel hosts');
}

async function deviceChecks(page) {
  const button=id=>page.locator('.assign[data-id="'+id+'"]');
  const choose=text=>page.locator('.device-option').filter({hasText:text}).click();
  const review=()=>click(page,'review-device');
  const confirm=()=>click(page,'confirm-device');
  const cancel=()=>page.keyboard.press('Escape');
  const menu=page.locator('#studio-panel');
  const search=page.locator('#device-search');
  assert.equal(await page.locator('.assign').count(),6);
  // A response to a cancelled scan must never populate another slot.
  await page.evaluate(()=>{window.holdScan=true;});
  await button('in2').click();
  await cancel();
  await button('in1').click();
  assert.equal(await count(page,'devices'),1);
  await page.evaluate(()=>{window.holdScan=false;window.respond({type:'catalog',devices:[]});});
  await search.waitFor();
  assert.equal(await count(page,'devices'),2);
  await page.click('[data-kind="a"]');
  assert.equal(await page.locator('.device-option:visible').count(),2);
  await page.click('[data-kind="i"]');
  await search.fill('USB 48000');
  assert.equal(await page.locator('.device-option:visible').count(),1);
  const badge=page.locator('.device-option:visible .device-badges');
  await badge.waitFor();
  assert.match(await badge.textContent(),/系统默认/);
  await search.press('ArrowDown');
  await page.keyboard.press('Space');
  await page.keyboard.press('Enter');
  await action(page,'back-device').waitFor();
  await click(page,'back-device');
  await click(page,'rescan-device');
  assert.equal(await search.inputValue(),'USB 48000');
  await cancel();
  await click(page,'graph');
  assert.equal(await page.locator('.node .assign').count(),6);
  await button('bus.A1').click();
  assert.equal(await page.locator('.device-option img').count(),0);
  await choose('Studio headphones');
  await review();
  await confirm();
  await click(page,'mixer');
  await button('in1').click();
  assert.ok(await page.locator('.device-option').filter({hasText:'Studio headphones'}).locator('input').isDisabled());
  await choose('Studio mic');
  await review();
  await confirm();
  await page.locator('.strip [data-id="in1:A1"]').click();
  await strip(page,'in1').locator('.mute').click();
  await click(page,'run-audio');
  await click(page,'confirm-start');
  await click(page,'graph');
  await button('in1').click();
  await choose('Line in');
  await review();
  assert.match(await menu.innerText(),/已静音[\s\S]*清除关联发送/);
  await cancel();
  assert.equal(await count(page,'stop'),0);
  assert.equal(await count(page,'mix'),0);
  await click(page,'mixer');
  await button('in1').click();
  await choose('Line in');
  await review();
  // Simulate a concurrent local edit behind the modal.
  await strip(page,'in1').locator('.mute').evaluate(el=>el.click());
  await confirm();
  assert.match(await menu.innerText(),/重新核对/);
  assert.equal(await count(page,'stop'),0);
  await cancel();
  await strip(page,'in1').locator('.mute').click();
  // Renderer-only take. There is no recorder, file dialog or audio device.
  const wf=key=>page.locator('[data-wf="'+key+'"]').first().click();
  await legacyWorkflow(page);
  await page.locator('#wf-scope').selectOption('bus.A1');
  await wf('recorder');
  await wf('rec-start');
  await wf('close');
  await button('in1').click();
  assert.match(await menu.innerText(),/只能浏览/);
  assert.equal(await page.locator('.device-option input:enabled').count(),0);
  assert.ok(await action(page,'review-device').isDisabled());
  await cancel();
  await page.evaluate(()=>window.respond({type:'record',run:1,slot:0,phase:'cancelled',frames:0,reason:'none'}));
  await click(page,'graph');
  await click(page,'lang');
  await page.setViewportSize({width:800,height:560});
  await button('in1').click();
  assert.ok(await menu.evaluate(el=>el.scrollWidth<=el.clientWidth+1));
  await choose('Line in');
  await review();
  assert.match(await menu.innerText(),/Stop all and recheck/);
  await page.evaluate(()=>{ window.holdScan=true; });
  await confirm();
  await page.waitForFunction(()=>window.traffic.at(-1).action==='devices' && !window.traffic.at(-1).run);
  assert.equal(await count(page,'stop'),1);
  await page.evaluate(()=>{window.holdScan=false;window.respond({type:'catalog',devices:[]});});
  assert.match(await menu.innerText(),/changed/);
  await cancel();
  assert.match(await button('in1').innerText(),/Studio mic/);
  await click(page,'run-audio');
  await click(page,'confirm-start');
  await button('in1').click();
  await choose('Line in');
  await review();
  await confirm();
  await action(page,'probe').waitFor();
  assert.equal(await count(page,'stop'),2);
  assert.equal(await count(page,'start'),2);
  assert.match(await button('in1').innerText(),/Line in/);
  await click(page,'mixer');
  assert.equal(await strip(page,'in1').locator('.mute').getAttribute('aria-pressed'),'true');
  assert.equal(await page.locator('.send-pad[aria-pressed=true]').count(),0);
  assert.ok(await action(page,'undo').isDisabled());
  await page.close();
}

// TEST-ONLY: the default suite's stages after panels() in one helper, so the
// supervisor can run this segment alone with --studio-tail-only. Order, call
// arguments, assertions and the optional --images previews match the inline
// sequence the default runner uses. Every stage opens a fresh synthetic page
// or its own host context, so the segment needs no state from earlier stages.
async function studioTail() {
  console.log('START meter checks');
  await meterChecks(await create());
  console.log('PASS meter checks');
  console.log('START programme checks');
  await programmeChecks(await create(),screenshot);
  console.log('PASS programme checks');
  console.log('START audition checks');
  await auditionChecks(await create(),screenshot);
  console.log('PASS audition checks');
  console.log('START host wording linux');
  await hostWording('linux','PipeWire');
  console.log('PASS host wording linux');
  console.log('START host wording macos');
  await hostWording('macos','Core Audio');
  console.log('PASS host wording macos');
  console.log('START linux shortcuts');
  await linuxShortcuts();
  console.log('PASS linux shortcuts');
  console.log('START imports');
  await imports();
  console.log('PASS imports');
  console.log('START strip checks');
  await stripChecks(await create(),dev);
  console.log('PASS strip checks');
  console.log('START exercise');
  await exercise();
  console.log('PASS exercise');
}

async function run() {
  if (process.argv.includes('--listener-all-only')) {
    console.log('START all-listeners checks');
    await listenerAllChecks(create);
    console.log('PASS all-listeners checks');
    return;
  }
  if (process.argv.includes('--version-only')) return buildIdentity();
  if (process.argv.includes('--send-only')) return sendChecks(await create(),dev);
  if (process.argv.includes('--camera-only')) {
    for (const deviceScaleFactor of [1,1.25,1.5,2]) {
      const context=await browser.newContext({deviceScaleFactor,reducedMotion:'reduce',locale:'zh-CN'});
      try {
        await fitMotionChecks(await create({context}));
        await cameraChecks(await create({context}),48);
      }
      finally { await context.close(); }
      console.log('Canvas stabilized at '+deviceScaleFactor*100+'% DPI');
    }
    return;
  }
  // Explicit opt-in benchmark, never part of the default suite: one fresh
  // synthetic page, closed even when a stage asserts.
  if (process.argv.includes('--canvas-render-budget-browser')) {
    console.log('START canvas render budget (browser)');
    const page = await create();
    try { await canvasBudgetChecks(page); }
    finally { await page.close(); }
    console.log('PASS canvas render budget (browser)');
    return;
  }
  // Explicit opt-in large-graph minimap measurement, never part of the
  // default suite: one fresh synthetic page, closed even when a stage asserts.
  if (process.argv.includes('--large-graph-only')) {
    console.log('START large graph (minimap zoom/pan layout reads)');
    const page = await create();
    try { await largeGraphChecks(page); }
    finally { await page.close(); }
    console.log('PASS large graph (minimap zoom/pan layout reads)');
    return;
  }
  if (process.argv.includes('--interactions-only')) return interactionChecks(create);
  if (process.argv.includes('--sizing-only')) return sizingChecks(await create());
  if (process.argv.includes('--canvas-tools-only')) {
    await canvasToolsChecks(await create());
    return frameMembersChecks(await create());
  }
  if (process.argv.includes('--comfy-next-only')) return comfyNextChecks(create);
  if (process.argv.includes('--gestures-only')) return gestureChecks(await create());
  if (process.argv.includes('--pointer-loss-only')) return pointerLossChecks(create);
  if (process.argv.includes('--patch-only')) return patchChecks(await create());
  if (process.argv.includes('--strips-only')) return stripChecks(await create(),dev);
  if (process.argv.includes('--view-mode-only')) return viewModeChecks(await create());
  if (process.argv.includes('--library-only')) return libraryChecks(await create());
  if (process.argv.includes('--find-only')) return findChecks(await create());
  if (process.argv.includes('--anchored-draft-only')) return anchoredDraftChecks(await create());
  if (process.argv.includes('--reset-view-only')) return resetViewChecks(await create());
  if (process.argv.includes('--move-selection-only')) return moveSelectionChecks(await create());
  if (process.argv.includes('--link-visibility-only')) {
    await linkVisibilityChecks(await create());
    console.log('PASS link visibility checks');
    return;
  }
  if (process.argv.includes('--link-visibility-count-only')) {
    await linkVisibilityCountChecks(await create());
    console.log('PASS link visibility hidden-count checks');
    return;
  }
  if (process.argv.includes('--link-render-modes-only')) {
    await linkRenderModesChecks(await create());
    console.log('PASS link render modes checks');
    return;
  }
  if (process.argv.includes('--signal-previews')) return signalPreviews(await create(),output,dev);
  if (process.argv.includes('--meter-bench')) return meterChecks(await create(),true);
  if (process.argv.includes('--studio-tail-only')) return studioTail();
  console.log('START saved mute identity checks');
  await muteIdentityChecks(create);
  console.log('PASS saved mute identity checks');
  if (process.argv.includes('--mute-identity-only')) return;
  console.log('START media checks');
  await mediaChecks(await create({media:true}),fixtures[7].key);
  console.log('PASS media checks');
  if (process.argv.includes('--media-only')) return;
  console.log('START swap checks');
  await swapChecks(await create(),screenshot);
  console.log('PASS swap checks');
  console.log('START device checks');
  await deviceChecks(await create());
  console.log('PASS device checks');
  if (process.argv.includes('--devices-only')) return;
  console.log('START signal checks');
  await signalChecks(await create());
  console.log('PASS signal checks');
  console.log('START numeric entry checks');
  await numericEntryChecks();
  console.log('PASS numeric entry checks');
  console.log('START send preview checks');
  await sendPreviewChecks(await create());
  console.log('PASS send preview checks');
  if (process.argv.includes('--signals-only')) return;
  if (!process.argv.includes('--record-only')) {
    console.log('START workflow');
    await workflow();
    console.log('PASS workflow');
  }
  if (panelMode) return panels();
  if (!process.argv.includes('--record-only')) {
    console.log('START patch checks');
    await sendChecks(await create(),dev);
    await patchChecks(await create());
    console.log('PASS patch checks');
    console.log('START gesture checks');
    await gestureChecks(await create());
    console.log('PASS gesture checks');
    await pointerLossChecks(create);
    console.log('PASS interrupted pointer gestures');
    await viewModeChecks(await create());
    console.log('PASS Select / Hand tools');
    console.log('START anchored draft checks');
    await anchoredDraftChecks(await create());
    console.log('PASS anchored draft checks');
    console.log('START reset view checks');
    await resetViewChecks(await create());
    console.log('PASS reset view checks');
    console.log('START move selection checks');
    await moveSelectionChecks(await create());
    console.log('PASS move selection checks');
    console.log('START link visibility checks');
    await linkVisibilityChecks(await create());
    console.log('PASS link visibility checks');
    console.log('START link visibility hidden-count checks');
    await linkVisibilityCountChecks(await create());
    console.log('PASS link visibility hidden-count checks');
    console.log('START link render modes checks');
    await linkRenderModesChecks(await create());
    console.log('PASS link render modes checks');
    console.log('START node library checks');
    await libraryChecks(await create());
    console.log('PASS node library checks');
    console.log('START find existing nodes checks');
    await findChecks(await create());
    console.log('PASS find existing nodes checks');
    console.log('START canvas tools checks');
    await canvasToolsChecks(await create());
    await frameMembersChecks(await create());
    console.log('PASS canvas tools checks');
    console.log('START template revision checks');
    await templateRevisionChecks(await create());
    console.log('PASS template revision checks');
    console.log('START comfy next checks');
    await comfyNextChecks(create);
    console.log('PASS comfy next checks');
    console.log('START sizing checks');
    await sizingChecks(await create());
    console.log('PASS sizing checks');
    console.log('START interaction checks');
    await interactionChecks(create);
    console.log('PASS interaction checks');
    console.log('START camera checks');
    await fitMotionChecks(await create());
    await cameraChecks(await create());
    console.log('PASS camera checks');
  }
  console.log('START recording');
  await recording();
  console.log('PASS recording');
  if (process.argv.includes('--effects-only') || process.argv.includes('--record-only')) return;
  console.log('START build identity');
  await buildIdentity();
  console.log('PASS build identity');
  console.log('START pairing');
  await pairing();
  console.log('PASS pairing');
  console.log('START interview');
  await interview();
  console.log('PASS interview');
  console.log('START panels');
  await panels();
  console.log('PASS panels');
  await studioTail();
  if (process.argv.includes('--previews')) await previews();
}
try {
  if (process.argv.includes('--imports-only')) await imports();
  else if (process.argv.includes('--numeric-only')) await numericEntryChecks();
  else if (process.argv.includes('--audition-only')) await auditionChecks(await create(),screenshot);
  else if (process.argv.includes('--programme-only')) await programmeChecks(await create(),screenshot);
  else await run();
  assert.deepEqual(errors,[]);
  if (process.argv.includes('--listener-all-only')) console.log('All-listeners UI passed. Trial diff, picker preservation, diff filter, non-Interview honesty, keyboard, 360px viewport and no side effects.');
  else if (process.argv.includes('--version-only')) console.log('Studio build identity passed in both languages.');
  else if (process.argv.includes('--audition-only')) console.log('Interview audition UI passed.');
  else if (process.argv.includes('--programme-only')) console.log('Interview programme meter UI passed.');
  else if (process.argv.includes('--strips-only')) console.log('Studio channel layout and navigation passed.');
  else if (process.argv.includes('--canvas-render-budget-browser')) console.log('Canvas render budget benchmark passed. Observational wall times and next-animation-frame waits on one headless software-rendered machine, candidate checkout only; no hardware fps, DPI, GPU or audio acceptance claim and no speedup comparison.');
  else if (process.argv.includes('--large-graph-only')) console.log('Large-graph minimap check passed: 256 cards / 80 wires, zoom and pan keep minimap layout reads O(1) with identical minimap, wire, card and focus state.');
  else if (process.argv.includes('--studio-tail-only')) console.log('Studio tail segment passed. Meter, programme and audition checks, Linux and macOS host wording, Linux shortcuts, Voicemeeter imports, channel strips and the closing exercise.');
  else if (!process.argv.includes('--meter-bench')) console.log('Studio UI passed. Offline boot, bilingual sizing, devices, scenes, gating, start, stop, read-only Hydra, Linux and macOS wording.');
} catch (error) {
  console.error(errors);
  throw error;
} finally { await browser.close(); }
