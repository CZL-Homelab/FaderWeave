// SPDX-License-Identifier: AGPL-3.0-only
import { compileGraph, makePreset, presets } from '../../packages/routes/workflow.mjs';
import { programmeDraft } from './submix.mjs';

const copy = {
  zh: {
    title:'同响度对比', note:'固定 3 秒合成片段 · 仅内存分析，无声，不改变输出',
    candidate:'B 候选', prepare:'锁定并匹配', close:'关闭对比',
    idle:'原声只旁路 A2 总线效果。A 保留当前链，B 可选独立子混音或预设。',
    branch:'B 保留所选听众的效果链。各听众的电平草稿在关闭对比时清除。',
    unsafe:'无法核实返听路径，已拒绝预览。仅支持采访演练的直连发送和本地效果链。',
    noDuckPath:'无法压低伴奏。请为这位听众接通播放器和至少一路允许的人声，再重新匹配。',
    noRoomPath:'混响预览已拒绝。请接通人声发送，有发送效果时选用推子后，并为混响和预延迟留出效果槽。',
    noEchoPath:'回声预览已拒绝。请接通人声发送，有发送效果时选用推子后，并为回声保留一个延迟槽。',
    noEarlyPath:'短卷积预览不可用。请检查人声发送，有发送效果时选用推子后。仍无法生成时请关闭短卷积。',
    pending:'正在对齐片段并复测响度…', spread:'最大响度差', envelope:'采样峰值包络',
    names:['原声','A 当前','B 候选'], original:'匹配前', trim:'衰减', matched:'匹配后', peak:'真峰值估计', latency:'补偿', frames:'帧',
    short:'对齐后不足 400 ms，无法匹配。', silent:'至少一路静音或未过响度门限。请检查所选总线的发送和效果。',
    mismatch:'复测未满足 0.5 LU 误差或 −1 dBTP 余量要求。请调整效果。',
    changed:'混音已改变，请重新匹配。', busy:'正在结束上次对比，请稍后重试。',
    invalid:'无法完成对比，请检查效果链并重试。'
  },
  en: {
    title:'Loudness match', note:'Fixed 3 s synthetic clip · Silent in-memory analysis · Outputs unchanged',
    candidate:'B trial', prepare:'Lock & match', close:'Close comparison',
    idle:'Dry bypasses only A2 bus effects. A keeps the current chain. Choose a submix or preset for B.',
    branch:'B keeps this listener’s effects. Closing the comparison clears all listener drafts.',
    unsafe:'Preview refused. Only direct Interview sends and local inserts have verified routing.',
    noDuckPath:'Cannot duck music. Open the player and at least one eligible voice for this listener, then match again.',
    noRoomPath:'Room preview refused. Open a voice send, use post-fader for inserts and keep slots free for reverb and pre-delay.',
    noEchoPath:'Echo preview refused. Open a voice send, use post-fader for inserts and reserve one delay slot.',
    noEarlyPath:'Short IR preview unavailable. Check voice sends and use post-fader for inserts. If this persists, turn off Short IR.',
    pending:'Aligning and remeasuring…', spread:'Max spread', envelope:'Sample peak envelope',
    names:['Dry','A Current','B Trial'], original:'Before', trim:'Trim', matched:'After', peak:'True peak est.', latency:'Aligned', frames:'frames',
    short:'Less than 400 ms after alignment. Cannot match.', silent:'A path is silent or gated. Check this bus and its sends.',
    mismatch:'Remeasurement missed the 0.5 LU or −1 dBTP limit. Adjust the effects.',
    changed:'Mix changed. Match again.', busy:'Closing the previous comparison. Try again shortly.',
    invalid:'Cannot compare. Check the effect chains and try again.'
  }
};
const choices = [{id:'submix',label:['独立子混音','Independent submix']},...presets.filter(({id})=>id!=='empty')];
const failures = new Set(['short','silent','mismatch','changed','busy','invalid','unsafe','noDuckPath','noRoomPath','noEchoPath','noEarlyPath']);

function valid(data) {
  if (data.frames!==144000 || ![1,2,3].includes(data.side) ||
      !Array.isArray(data.bars) || data.bars.length!==48 ||
      !data.bars.every(n=>Number.isInteger(n) && n>=0 && n<=1000) ||
      !Array.isArray(data.rows) || data.rows.length!==3 ||
      !data.rows.every(row=>row && [row.original,row.trim,row.matched,row.peak].every(Number.isFinite) &&
        row.trim<=0 && row.peak<=-1 && Number.isInteger(row.latency) && row.latency>=0 && row.latency<=48000)) return false;
  return spread(data)<=0.500001;
}

function spread(data) {
  const values = data.rows.map(row=>row.matched);
  return Math.max(...values)-Math.min(...values);
}

// No audition state in the scene, undo history, control pad or network protocol.
export function auditionPanel({model,state,post,flush,eligible,anchor}) {
  const root = document.createElement('section');
  root.className = 'audition';
  const open = ()=>anchor.querySelector('[data-action="audition-open"]');
  let id = 0, status = 'idle', candidate = 'stream', result;
  const active = ()=>status==='pending' || status==='ready';
  const send = (op,payload={})=>post({action:'audition',run:state.run,id,op,...payload});
  const branch = programmeDraft(model,edited);

  function paint() {
    const t = copy[model.lang];
    const summary = root.querySelector('[role=status]');
    const area = root.querySelector('.audition-results');
    const focus = root.contains(document.activeElement) && document.activeElement.dataset.side;
    root.dataset.state = status;
    root.querySelector('[data-action="audition-prepare"]').disabled = status==='pending';
    if (!result) {
      summary.textContent = status==='idle' && candidate==='submix' ? t.branch : t[status];
      area.replaceChildren();
      return;
    }
    const {rows,bars,side} = result;
    summary.textContent = t.names[side-1]+' · '+t.envelope+' · '+t.spread+' '+spread(result).toFixed(3)+' LU';
    area.innerHTML = `<div class="audition-envelope" aria-hidden="true">${bars.map(level=>
      `<i style="height:${Math.max(2,Math.sqrt(level/1000)*100)}%"></i>`).join('')}</div>
      <div class="audition-cards">${rows.map((row,i)=>`
        <button data-action="audition-select" data-side="${i+1}" aria-pressed="${side===i+1}">
          <strong>${t.names[i]}</strong>
          <span><b data-matched>${row.matched.toFixed(2)}</b> LUFS</span>
          <small>${t.original} ${row.original.toFixed(2)} LUFS · ${t.trim} ${row.trim.toFixed(2)} dB</small>
          <small>${t.peak} ${row.peak.toFixed(2)} dBTP · ${t.latency} ${row.latency} ${t.frames}</small>
        </button>`).join('')}</div>${candidate==='submix' ? branch.summary(rows[2]) : ''}`;
    if (focus) area.querySelector('[data-side="'+focus+'"]')?.focus({preventScroll:true});
  }
  function sync() {
    if (!root.isConnected) return;
    open().setAttribute('aria-expanded','true');
    const t = copy[model.lang];
    root.setAttribute('aria-label',t.title);
    root.innerHTML = `<div class="audition-head">
      <div><strong>${t.title}</strong><small>${t.note}</small></div>
      <label>${t.candidate} <select data-candidate>${choices.map(({id,label})=>
        `<option value="${id}" ${candidate===id?'selected':''}>${label[model.lang==='zh'?0:1]}</option>`).join('')}</select></label>
      <button data-action="audition-prepare">${t.prepare}</button>
      <button data-action="audition-close">${t.close}</button></div>
      <p role="status"></p><div class="audition-results"></div>`;
    if (candidate==='submix') branch.mount(root.querySelector('.audition-head'));
    paint();
  }
  function reset(next) {
    result = null;
    status = next;
  }
  function clear() {
    branch.clear();
    root.remove();
    reset('idle');
    candidate = 'stream';
  }
  function invalidate() {
    branch.refresh();
    if (!active()) return;
    // The subsequent mix message cancels the native job. Stop accepting replies immediately.
    reset('changed');
    paint();
  }
  function edited() {
    if (active()) send('close');
    reset('idle');
    paint();
  }
  root.addEventListener('change',event=>{
    if (!event.target.matches('[data-candidate]')) return;
    const next = event.target.value;
    if (!eligible() || !choices.some(item=>item.id===next) || candidate===next) return;
    candidate = next;
    edited();
    if (candidate==='submix') branch.mount(root.querySelector('.audition-head'));
    else branch.hide();
  });
  function handle(key,button) {
    if (!eligible()) return;
    if (key==='audition-open' && !root.isConnected) {
      anchor.after(root);
      sync();
      root.querySelector('select').focus({preventScroll:true});
    } else if (!root.isConnected) return;
    else if (key==='audition-open' || key==='audition-close') {
      if (active()) send('close');
      clear();
      open().setAttribute('aria-expanded','false');
      open().focus({preventScroll:true});
    } else if (key==='audition-prepare' && status!=='pending') {
      const payload = candidate==='submix' ? {submix:branch.settings()} : {rack:compileGraph(makePreset(candidate))};
      if (payload.submix===null) {
        if (active()) send('close');
        reset('unsafe');
        paint();
        return;
      }
      const revision = flush();
      ++id;
      reset('pending');
      paint();
      send('prepare',{revision,...payload});
    } else if (key==='audition-select' && result) {
      const side = Number(button.dataset.side);
      if ([1,2,3].includes(side)) send('select',{side});
    }
  }
  function receive(data) {
    if (!active() || !eligible() || data.run!==state.run || data.id!==id) return;
    if (data.state==='ready' && valid(data) && (candidate!=='submix' || branch.valid(data.rows[2]))) {
      result = data;
      status = 'ready';
    } else {
      if (!failures.has(data.state)) send('close');
      reset(failures.has(data.state)?data.state:'invalid');
    }
    paint();
  }
  return {handle,receive,invalidate,clear,sync};
}
