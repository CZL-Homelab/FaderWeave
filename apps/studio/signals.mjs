// SPDX-License-Identifier: AGPL-3.0-only
import { inputGate, trace } from '../../packages/routes/mix.mjs';
import { db, esc, name, tag } from '../console/ui.mjs';
import { command, panel as frame } from './view.mjs';
import { mountAlignment, alignmentMessages } from './alignment.mjs';
import { mountSnapshots, snapshotMessages } from './snapshots.mjs';
import { mountHolds, holdMessages } from './holds.mjs';
import { mountFollow, followMessages } from './follow.mjs';
import { platform } from './host.mjs';
import { listenerMessages, listenerTable, listenerComparison, listenerAllComparison } from './listener-routes.mjs';
import { previewMessages, previewPage } from './send-preview-panel.mjs';

export const signalMessages = {
  ...previewMessages,
  ...followMessages,...holdMessages,...snapshotMessages,...alignmentMessages,...listenerMessages,
  signals:['信号链','Signal path'], pathTitle:['声音断在哪','Trace a signal'],
  pathRaw:['采集原始峰值','Capture peak'], pathBefore:['噪声门前','Before gate'],
  pathZero:['采集包全零','Zero samples'], pathGap:['未收到新采集包','No capture packets'],
  pathCapture:['输入端点','Input endpoint'], pathCaptureRead:['检查输入静音','Read input mute'],
  capture_muted:['Windows 所选输入源已静音','Windows source muted'],
  capture_unmuted:['Windows 所选输入源未静音','Windows source unmuted'],
  pathSetup:['配置','Setup'], pathInput:['处理后输入','Processed input'], pathSend:['发送','Send'],
  pathBus:['混合总线','Mixed bus'], pathOutput:['播放端点','Playback endpoint'],
  pathGate:['已启用噪声门，弱音可能被衰减。','Noise gate on. Quiet sounds may be attenuated.'],
  pathProof:['电平取最近 1.2 秒内的读数。总线可能包含其他输入，无法证明此路或接收端有声。','Readings expire after 1.2 s. Other inputs can feed this bus. Delivery of this source and sound at the receiver remain unverified.'],
  pathCheck:['检查音源和门限，再检查接收应用的输入。','Check the source and gate, then the receiving app’s input.'],
  pathCheckSource:['先核对该输入的静音、独听和推子。','Check input mute, solo and fader first.'],
  pathCheckSend:['在矩阵中检查这条发送及发送电平。','Check this send and its gain in Matrix.'],
  pathCheckBus:['检查总线的静音和推子。','Check bus mute and fader.'],
  pathCheckFX:['在效果图中检查到输出的连线。','Check the connection to the output on the FX canvas.'],
  pathCheckDevice:['在设备中分配两端，再复核。','Assign both ends in Devices and review.'],
  pathCheckWin:['在 Windows 确认所选设备的静音开关，再刷新。','Check the selected output mute in Windows, then refresh.'],
  pathOther:['其他已接通输入','Other open inputs'], pathUnknown:['无近期读数','No recent reading'],
  pathFloor:['≤ −60 dB · 检查上游','≤ −60 dB · Check upstream'],
  pathAssign:['停止后检查设备分配。','Stop to check device assignments.'],
  pathProbe:['内存测试，无系统端点','Memory test · no system endpoint'],
  pathRefresh:['只读刷新','Read mute'], pathReady:['混音运行后可查 Windows 静音','Run the mix to check Windows mute'],
  pathUnread:['未读取','Unchecked'], pathReading:['读取中…','Reading…'],
  pathLost:['设备已断开，请在通道上重新连接或改选。','Device disconnected. Reconnect or replace it on the strip.'],
  pathChanging:['设备切换中，请等待确认。','Switching device. Wait for confirmation.'],
  pathExpired:['已过期，请刷新','Expired · refresh'], pathTime:['读取时间 · 10 秒有效','Read at · valid for 10 s'],
  path_muted:['Windows 播放端已静音。请检查系统音量。','Windows playback is muted. Check system volume.'],
  path_unmuted:['Windows 播放端未静音','Windows playback is unmuted'],
  path_denied:['读取被拒绝，请检查权限','Access denied · check permissions'],
  path_inactive:['端点不可用，请检查连接','Endpoint inactive · check connection'],
  path_unsupported:['此平台或端点不支持读取','Reading unavailable on this platform or endpoint'],
  path_unknown:['状态未知，请重试','Unknown · retry']
};

export function pathEvidence(mix,i,j) {
  const input = mix.inputs[i], bus = mix.buses[j];
  const routes = trace(mix).filter(path=>path.bus === bus);
  const edge = routes.find(path=>path.input === input);
  const source = inputGate(mix,input);
  const send = !edge.enabled ? 'disconnected' : edge.gain <= -60 ? 'sendOff' : edge.rackClosed ? 'fxClosed' : 'open';
  const output = !bus.target ? 'unassigned' : bus.mute ? 'busMuted' : bus.gain <= -60 ? 'busOff' : bus.rackClosed ? 'fxClosed' : 'open';
  return {input,bus,edge,source,send,output,others:routes.filter(p=>p.open && p.input!==input).length};
}

export function mountSignals(context) {
  const {model,state,post,panel,show,close,render,drawer} = context;
  const el = selector=>panel.querySelector(selector);
  let i=0,j=0,levels,received=0,ticket=0,timeout,reading,opened='';
  let generation=0, selection=0, capture, lastPacket=0;
  function inspect(slot) {
    if (slot===(selection & 15)) return;
    generation=generation%0x7ffffff+1;
    selection=slot ? generation*16+slot : 0;
    capture=null;
    lastPacket=Date.now();
    post({action:'inspectInput',run:state.run,selection});
  }
  const follow = mountFollow(context), holds = mountHolds(context);
  let preview;
  const sections = {pathTitle:{open:diagnose},byListener:{open:audience},sendPreview:{
    open(sourceId) { preview=previewPage(model,state,el('.signal-page'),sourceId); }
  }};
  if (platform.name==='windows') sections.appTitle=follow;
  sections.holdTitle=holds;
  sections.snapshots=mountSnapshots(context);
  sections.alignTitle=mountAlignment(context);
  const active = () => panel.open && panel.dataset.form === 'signals';
  function clear() {
    inspect(0);
    clearTimeout(timeout);
    reading = null;
    preview=undefined;
    opened = '';
  }
  function open(key='pathTitle',sourceId) {
    if (model.live || !Object.hasOwn(sections,key)) return;
    clear();
    opened = key;
    const {mix,t,selected} = model;
    if (key === 'pathTitle') {
      i = Math.max(0,mix.inputs.findIndex(item=>item.id===selected));
      j = Math.max(0,mix.buses.findIndex(item=>item.id===selected));
    }
    const tabs = Object.keys(sections);
    const nav = tabs.length < 2 ? '' : `<nav class="signal-tabs">${tabs.map(id=>
      `<button data-action="signal-tab" data-id="${id}" aria-pressed="${id===key}">${t(id)}</button>`).join('')}</nav>`;
    show('signals',frame(t('signals'),t,nav+'<div class="signal-page"></div>'));
    sections[key].open(sourceId);
    el('[aria-pressed="true"]')?.focus({preventScroll:true});
  }
  const visible = ()=>active() && opened==='pathTitle' && !document.hidden;
  function audience() {
    const {mix,t}=model;
    const options=mix.buses.map(bus=>
      `<option value="${esc(bus.id)}">${esc(bus.code)} · ${name(bus,t)}</option>`).join('');
    el('.signal-page').innerHTML=`<div class="signal-fields listener-fields">
      <label>${t('listenerBus')}<select data-listener-bus>${options}</select></label>
      ${mix.buses.length<2?'':`<label>${t('listenerCompare')}<select data-listener-compare>
        <option value="">${t('listenerSingle')}</option>${options}</select></label>
        <label><input type="checkbox" data-listener-diff disabled>${t('listenerDiff')}</label>
        <label><input type="checkbox" data-listener-all>${t('listenerAll')}</label>
        <span role="status" data-listener-summary></span>`}
      </div><div data-listener-report></div>`;
    el('[data-listener-bus]').selectedIndex=mix.buses[j]?j:0;
    refresh();
  }
  function refreshAudience() {
    if (!active() || document.hidden) return;
    if (opened==='sendPreview') return preview?.refresh();
    if (opened!=='byListener') return;
    // Keep the picker and keyboard focus intact when a host control changes.
    const report=el('[data-listener-report]');
    const primary=el('[data-listener-bus]'), left=primary.value, other=el('[data-listener-compare]');
    // The all-listeners view reads its own checkbox; it never rewrites the
    // primary or compare pickers, so switching modes keeps the selection.
    const showAll=Boolean(el('[data-listener-all]')?.checked);
    let comparison;
    if (other) {
      if (other.value===left) other.value='';
      for (const option of other.options) option.disabled=option.value===left;
      const filter=el('[data-listener-diff]'), status=el('[data-listener-summary]');
      filter.disabled=!other.value && !showAll;
      if (!other.value && !showAll) filter.checked=false;
      comparison=showAll?listenerAllComparison(model,state,filter.checked):
        other.value && listenerComparison(model,state,left,other.value,filter.checked);
      const summary=comparison?comparison.summary:'';
      if (status.textContent!==summary) status.textContent=summary;
    }
    const focused=report.contains(document.activeElement) && document.activeElement.dataset.id;
    report.innerHTML=comparison?comparison.html:listenerTable(model,state,left);
    if (focused) {
      const action=[...report.querySelectorAll('[data-listener-preview]')].find(b=>b.dataset.id===focused);
      (action ?? primary).focus({preventScroll:true});
    }
  }
  const unavailable = item=>model.unavailable?.has(item.id)?'pathLost':model.switching===item.id?'pathChanging':'';
  function diagnose() {
    const {mix,t} = model;
    const picker = (key,bank,index) => `<select aria-label="${t(key)}" data-path="${key}">${bank.map((item,k)=>
      `<option value="${k}" ${index===k?'selected':''}>${tag(item)} · ${name(item,t)}</option>`).join('')}</select>`;
    el('.signal-page').innerHTML = `<div class="signal-pair">
      ${picker('inputs',mix.inputs,i)} → ${picker('buses',mix.buses,j)}</div>
      <div class="signal-route"></div><p>${t('pathProof')} <span data-next></span></p>`;
    refresh();
  }
  function refresh() {
    if (opened==='byListener' || opened==='sendPreview') return refreshAudience();
    if (!visible()) return;
    const {mix,t,inUse} = model;
    const {input,bus,edge,source,send,output,others} = pathEvidence(mix,i,j);
    const setup = (key,item) => `<b class="${key==='open'?'':'blocked'}">${t('pathSetup')} · ${t(key)} · ${db(item.gain)} dB</b>`;
    const jump = (key,item) => command('signal-jump','next',t(key),`data-id="${item}"`);
    const row = (title,body,action) => `<section><div><strong>${t(title)}</strong>${body}</div>${action}</section>`;
    const inputFault=unavailable(input), outputFault=unavailable(bus);
    if (reading && (reading.input ? inputFault : outputFault)) {
      clearTimeout(timeout);
      reading=null;
    }
    inspect(!inputFault && input.target && state.phase==='running' ? i+1 : 0);
    const captureReady = !mix.probe && platform.name==='windows' && /^[il]:/.test(input.target) && state.phase==='running';
    const ready = !outputFault && !mix.probe && platform.name==='windows' && bus.target && state.phase==='running';
    const status = outputFault || (mix.probe ? 'pathProbe' : platform.name!=='windows' ? 'path_unsupported' : !bus.target ?
      'unassigned' : !ready ? 'pathReady' : reading?.input ? 'pathUnread' : reading?.key ?? 'pathUnread');
    const next = !input.target || !bus.target ? (inUse?'pathAssign':'pathCheckDevice') :
      source!=='open' ? 'pathCheckSource' : send==='fxClosed' ? 'pathCheckFX' :
      send!=='open' ? 'pathCheckSend' : output==='fxClosed' ? 'pathCheckFX' :
      output!=='open' ? 'pathCheckBus' : status==='path_muted' ? 'pathCheckWin' : 'pathCheck';
    el('[data-next]').textContent=t(inputFault || outputFault || next);
    const endpoint = reading?.input ? t(status) : `<b role="status" class="${outputFault || status==='path_muted'?'blocked':''}">${t(status)}</b>` +
      (reading?.time ? `<small>${t('pathTime')} · ${esc(reading.time)}</small>` : '');
    const assign = !inUse ? jump('devices','devices') : '';
    const inputStatus=inputFault || (reading?.input ? reading.key : 'pathUnread');
    const busy=reading?.key==='pathReading'?'disabled':'';
    const content = (captureReady ? row('pathCapture',`<small dir="auto">${esc(input.src)}</small>
        <b role="status" class="${inputFault || inputStatus==='capture_muted'?'blocked':''}">${t(inputStatus)}</b>`+
        (reading?.input && reading.time ? `<small>${t('pathTime')} · ${esc(reading.time)}</small>` : ''),
        inputFault ? '' : command('signal-input','reset',t('pathCaptureRead'),busy)) : '')+
      row('pathInput',setup(source,input)+
      '<small data-capture></small>'+
      (state.hold?.slot===i+1 ? '<b data-hold-status>'+t(state.hold.label)+'</b>' : '')+
      (state.apps?.[i]?.waiting ? '<b class="blocked">'+t('appPaused')+'</b>' : '')+'<output data-reading="input"></output>'+
      (input.gate ? `<small>${t('pathGate')} ${input.gateParams?.threshold ?? -45} dB</small>` : ''),
      !input.target && assign || jump('input',input.id)) +
      row('pathSend',setup(send,edge),send==='fxClosed' ? jump('workflows','fx/'+edge.id) : jump('matrix','matrix')) +
      row('pathBus',setup(output,bus)+
        (state.alignment?.[j]?'<small>'+t('alignCurrent')+' · '+state.alignment[j]+' ms</small>':'')+'<output data-reading="bus"></output>'+
        `<small>${t('pathOther')} · ${others}</small>`,output==='fxClosed' ? jump('workflows','fx/'+bus.id) : jump('pathBus',bus.id)) +
      row('pathOutput',`<small dir="auto">${esc(bus.src)}</small>${endpoint}`+
        (!bus.target && inUse ? `<small>${t('pathAssign')}</small>` : ''),
        ready ? command('signal-read','reset',t('pathRefresh'),busy) : assign);
    const route = el('.signal-route');
    const focus = document.activeElement;
    const index = [...route.querySelectorAll('button')].indexOf(focus);
    route.innerHTML = content;
    route.querySelectorAll('button')[index]?.focus({preventScroll:true});
    paint();
  }
  function paint() {
    if (!visible()) return;
    const fresh=selection && capture && Date.now()-lastPacket<1200;
    const showPeak=value=>value<=-60 ? '≤ −60 dB' : db(value)+' dB';
    const detail = el('[data-capture]');
    const label = fresh ? (capture.zero ? model.t('pathZero') :
      model.t('pathRaw')+' '+showPeak(capture.raw)+' · '+model.t('pathBefore')+' '+showPeak(capture.preGate)) :
      selection && levels && Date.now()-lastPacket>=1500 ? model.t('pathGap') : model.t('pathUnknown');
    if (detail.textContent!==label) detail.textContent=label;
    for (const [key,item] of [['input',model.mix.inputs[i]],['bus',model.mix.buses[j]]]) {
      const pair = !unavailable(item) && state.phase==='running' && Date.now()-received < 1200 && levels?.[item.id];
      const peak = key==='input' && selection ? (fresh ? capture.processed : NaN) :
        pair ? Math.max(pair.l,pair.r) : NaN;
      const value = !Number.isFinite(peak) ? model.t('pathUnknown') : peak<=-60 ? model.t('pathFloor') : db(peak)+' dB';
      const output = el('[data-reading="'+key+'"]');
      if (output.textContent!==value) output.textContent=value;
    }
  }
  function read(input=false) {
    if (!visible() || platform.name!=='windows' || state.phase!=='running' || model.mix.probe ||
        unavailable(input ? model.mix.inputs[i] : model.mix.buses[j]) ||
        (input ? !/^[il]:/.test(model.mix.inputs[i].target) : !model.mix.buses[j].target) ||
        reading?.key==='pathReading') return;
    clearTimeout(timeout);
    reading = {input,key:'pathReading',start:Date.now()};
    post({action:input?'captureMute':'playback',run:state.run,slot:(input?i:j)+1,ticket:++ticket});
    timeout = setTimeout(()=>{ reading={input,key:'path_unknown'}; refresh(); },3500);
    refresh();
  }
  function receive(data) {
    if (data.type==='hold') { holds.receive(data); return refreshAudience(); }
    if (data.type==='application') {
      follow.receive(data);
      refreshAudience();
      if (active() && opened==='appTitle') follow.open();
      return;
    }
    if (!visible() || data.run!==state.run || data.ticket!==ticket || data.slot!==(reading?.input?i:j)+1 ||
        unavailable(reading?.input ? model.mix.inputs[i] : model.mix.buses[j]) ||
        data.type!==(reading?.input?'captureMute':'playback') ||
        reading?.key!=='pathReading' || Date.now()-reading.start>=3500) return;
    clearTimeout(timeout);
    const {input}=reading;
    const key = (input && ['muted','unmuted'].includes(data.state)?'capture_':'path_')+data.state;
    reading = {input,key:Object.hasOwn(signalMessages,key)?key:'path_unknown',time:new Date().toLocaleTimeString()};
    timeout = setTimeout(()=>{ reading={input,key:'pathExpired'}; refresh(); },10000);
    refresh();
    el(input?'[data-action="signal-input"]':'[data-action="signal-read"]')?.focus({preventScroll:true});
  }
  panel.addEventListener('change',event=>{
    const {target}=event;
    if (active() && opened==='byListener' &&
        target.matches('[data-listener-bus],[data-listener-compare],[data-listener-diff],[data-listener-all]')) {
      event.stopPropagation();
      if (target.matches('[data-listener-bus]')) j=model.mix.buses.findIndex(bus=>bus.id===target.value);
      return refreshAudience();
    }
    if (!visible() || !target.dataset.path) return;
    if (target.dataset.path==='inputs') i=+target.value;
    else j=+target.value;
    clearTimeout(timeout);
    reading=null;
    refresh();
  });
  document.addEventListener('visibilitychange',()=>{
    if (document.hidden) { inspect(0); levels=null; clearTimeout(timeout); reading=null; }
    else refresh();
  });
  function handle(key,id,button) {
    if (key==='signals') open();
    else if (key==='send-preview') open('sendPreview',id);
    else if (key==='listener-routes') {
      j=model.mix.buses.findIndex(bus=>bus.id===id);
      if (j>=0) open('byListener');
    }
    else if (key==='hold-status') open('holdTitle');
    else if (key==='app-waiting') open('appTitle');
    else if (!active()) return false;
    else if (key==='signal-tab') open(id);
    else if (key==='listener-preview' && opened==='byListener') {
      if (model.live || document.hidden || !panel.contains(button) || !model.mix.inputs.some(input=>input.id===id)) return true;
      const output=el('[data-listener-bus]').value;
      open('sendPreview',id);
      const field=[...panel.querySelectorAll('[data-preview-gain]')].find(item=>item.dataset.previewGain===output);
      (field && !field.disabled?field:el('[data-preview-input]'))?.focus();
    }
    else if (key==='preview-reset' && opened==='sendPreview') preview?.reset();
    else if (sections[opened]?.handle?.(key,id,button)) return true;
    else if (key==='signal-read') read();
    else if (key==='signal-input') read(true);
    else if (key==='signal-jump') {
      close();
      if (id==='matrix' || id==='devices') document.querySelector('#bar [data-action="'+id+'"]')?.click();
      else if (id.startsWith('fx/')) context.workflow(id.slice(3));
      else { model.selected=id; render(); drawer(true); }
    } else return false;
    return true;
  }
  return {handle,clear,receive,refresh,
    rebound() { clear(); levels=capture=null; sections.snapshots.invalidate(); },
    reset() { holds.reset(); sections.snapshots.reset(); },levels(value,stats) {
    levels=value;
    received=Date.now();
    if (!value) capture=null;
    if (selection && stats?.selection===selection && stats.packet &&
        [stats.raw,stats.preGate,stats.processed].every(Number.isFinite)) {
      capture=stats;
      lastPacket=received;
    }
    paint();
  }};
}
