// SPDX-License-Identifier: AGPL-3.0-only
// This transport never enters the mix, scene, undo stack or remote controller.
import { recheckStemSelection as recheckStemDiagnostic, reviewStemSelection as reviewStemDiagnostic } from './stem-selection-review.mjs';
export const phases={
  idle:['就绪','Ready'], selecting:['选择新文件','Choosing a file'], opening:['正在打开','Opening'],
  recording:['录音中','Recording'], finishing:['正在收尾','Finishing'], saved:['已保存','Saved'],
  cancelled:['已取消','Cancelled'], failed:['录音未完成','Recording failed']
};
const failures={
  unavailable:['录音不可用，请检查总线状态。','Check the output bus and try again.'],
  exists:['该文件已存在，请换用新的文件名。','Choose a new filename. This file already exists.'],
  destination:['请选择可写的本地 WAV 文件。','Choose a writable local WAV destination.'],
  write:['写入失败。请检查磁盘空间，文件可能不完整。','Write failed. Check free space. The file may be incomplete.'],
  overflow:['写盘速度不够，录音提前结束。','The writer fell behind. The take ended early.'],
  limit:['达到 WAV 大小上限，请新开一段。','WAV size limit reached. Start another take.'],
  interrupted:['录音中断，请检查文件。','Recording interrupted. Check the file.'],
  empty:['未录到任何音频帧。','No audio frames were recorded.']
};
const elapsed=frames=>{
  const seconds=Math.floor(frames/48000);
  return [Math.floor(seconds/3600),Math.floor(seconds/60)%60,seconds%60].map(v=>String(v).padStart(2,'0')).join(':');
};
const hasTap=graph=>!!graph?.nodes.some(n=>n.id==='rec');
const terminal=new Set(['saved','cancelled','failed']);
const put=(el,s)=>{if (el.textContent!==s) el.textContent=s;};
function banner() {
  const el=document.createElement('div');
  el.className='take-status';
  el.hidden=true;
  el.innerHTML='<strong role="status"></strong><time></time><span></span><button type="button"></button>';
  return el;
}
export function recorderTransport({model,state,post,changed,stemSnapshot,planReceipt}) {
  const strip=banner(), badge=banner();
  document.querySelector('#alerts').before(strip);
  let take,root;
  const busy=()=>!!take && !terminal.has(take.phase);
  const tr=pair=>pair[model.lang==='zh'?0:1];
  // Read-only stem-selection diagnostic against this transport's own live
  // state. The mountStudio owner supplies `stemSnapshot`, a side-effect-free
  // closure over its private sendMix revision/queued handle. It is called
  // exactly once per review, never flushed (flushing would post a mix plan),
  // and never authorizes a take: the JS revision only proves a plan was
  // posted, not that native applied it (no revision acknowledgement is
  // returned), and a clear `queued` only means no frame is pending at this
  // instant. Actual recording still needs the existing single-bus path and
  // native foreground approval. Missing/unknown snapshot state, a busy
  // take, a stopped run or any non-local signal fail closed with null.
  function stemDiagnosticInput(selection) {
    try {
      if (typeof stemSnapshot !== 'function' || !model || !state || !model.mix ||
          model.inUse !== true || busy()) return null;
      const snapshot = stemSnapshot();
      if (!snapshot || typeof snapshot !== 'object' || Array.isArray(snapshot) ||
          (Object.keys(snapshot).length !== 2 && Object.keys(snapshot).length !== 3) ||
          !Object.hasOwn(snapshot, 'revision') || !Object.hasOwn(snapshot, 'queued')) return null;
      const hasBinding = Object.hasOwn(snapshot, 'binding');
      if (Object.keys(snapshot).length === 3 &&
          !(hasBinding && Object.hasOwn(snapshot, 'revision') && Object.hasOwn(snapshot, 'queued')))
        return null;
      if (hasBinding && (!Number.isSafeInteger(snapshot.binding) || snapshot.binding < 0)) return null;
      return {
        mix: model.mix,
        run: state.run,
        revision: snapshot.revision,
        // Optional owner binding; required only by the applied
        // preflight, which must match the native receipt to it.
        binding: hasBinding ? snapshot.binding : undefined,
        selection,
        runtime: {
          // Only mountStudio's local desktop owner supplies the snapshot;
          // presence of the closure is the local-owner attestation.
          local: true,
          run: state.run,
          revision: snapshot.revision,
          phase: state.phase,
          // model.live is the only non-local signal this owner has
          // (Hydra observation); treat any truthy value as both remote and
          // live so the stem gate rejects it instead of guessing.
          remote: !!model.live,
          live: !!model.live,
          // Pass through untouched: undefined is unknown, not idle.
          switching: model.switching,
          // busy() above already rejected an active take.
          take: null,
          queued: snapshot.queued,
          // Pass through untouched: undefined is unknown, not available.
          unavailable: model.unavailable
        }
      };
    } catch { return null; }
  }

  // Explicit read-only stem applied preflight. It never calls
  // planReceipt.query(), flushes or posts: it independently rechecks
  // the caller-supplied original WeakMap review against the current
  // snapshot, then reads the mount-owned receipt cache's latest()
  // exactly once and matches run, revision, binding, confirmed,
  // state and query. A caller-supplied receipt is never accepted.
  // The result is a minimal frozen diagnostic (no device target or
  // path) and proves only that a native Mixer apply completed for
  // that revision at that instant; it is not continuous hardware
  // proof and never authorizes a take.
  const appliedPreflightProofs = new WeakMap();
  function appliedReceiptFor(rechecked, binding) {
    try {
      if (typeof planReceipt?.latest !== 'function') return null;
      const receipt = planReceipt.latest();
      if (!receipt || typeof receipt !== 'object' || Array.isArray(receipt)) return null;
      if (receipt.confirmed !== true || receipt.state !== 'applied') return null;
      if (receipt.run !== rechecked.run || receipt.revision !== rechecked.revision) return null;
      if (!Number.isSafeInteger(receipt.binding) || receipt.binding < 0 || receipt.binding !== binding) return null;
      if (!Number.isSafeInteger(receipt.query) || receipt.query < 1 || receipt.query > 2147483647) return null;
      return receipt;
    } catch { return null; }
  }
  function appliedDiagnostic(rechecked, receipt) {
    return Object.freeze({
      run: rechecked.run, revision: rechecked.revision, binding: receipt.binding,
      state: 'applied', confirmed: true, query: receipt.query,
      tracks: Object.freeze(rechecked.tracks.map(track => Object.freeze({ role: track.role, busId: track.busId })))
    });
  }
  function preflightStemApplied(review, selection) {
    const input = stemDiagnosticInput(selection);
    if (!input || input.binding === undefined) return null;
    let rechecked;
    try { rechecked = recheckStemDiagnostic(review, input); } catch { return null; }
    if (!rechecked) return null;
    const receipt = appliedReceiptFor(rechecked, input.binding);
    if (!receipt) return null;
    const diagnostic = appliedDiagnostic(rechecked, receipt);
    appliedPreflightProofs.set(diagnostic, Object.freeze({ review, query: receipt.query, binding: receipt.binding, run: rechecked.run, revision: rechecked.revision }));
    return diagnostic;
  }
  function recheckStemApplied(prior, selection) {
    if (!prior || typeof prior !== 'object' || Array.isArray(prior) || !Object.isFrozen(prior)) return null;
    const proof = appliedPreflightProofs.get(prior);
    if (!proof) return null;
    if (prior.state !== 'applied' || prior.confirmed !== true || prior.query !== proof.query ||
        prior.binding !== proof.binding || prior.run !== proof.run || prior.revision !== proof.revision ||
        !Array.isArray(prior.tracks) || prior.tracks.length !== proof.review.tracks.length ||
        prior.tracks.some((track, index) => track?.role !== proof.review.tracks[index].role ||
          track?.busId !== proof.review.tracks[index].busId)) return null;
    const input = stemDiagnosticInput(selection);
    if (!input || input.binding === undefined) return null;
    let rechecked;
    try { rechecked = recheckStemDiagnostic(proof.review, input); } catch { return null; }
    if (!rechecked) return null;
    const receipt = appliedReceiptFor(rechecked, input.binding);
    if (!receipt || receipt.query !== proof.query) return null;
    const diagnostic = appliedDiagnostic(rechecked, receipt);
    appliedPreflightProofs.set(diagnostic, proof);
    return diagnostic;
  }
  function status(id) {
    const own=take?.id===id;
    const active=own && busy();
    const bus=model.mix?.buses.find(item=>item.id===id);
    const phase=own?take.phase:'idle';
    const online=model.inUse && state.phase==='running' && bus?.target && !model.live &&
      !model.switching && !model.unavailable?.has(id);
    const canStart=!!online && !busy() && hasTap(model.mix.racks?.[id]);
    const canStop=active && (phase==='recording' || phase==='opening') && state.phase==='running';
    const message=phase==='failed'?tr(failures[take.reason]??failures.interrupted):
      !own && busy()?tr(['另一条总线正在录音或收尾。','Another take is in progress.']):
      !active && !online?tr(['请先分配输出并启动混音，或使用采访演练。','Assign an output and start the mix, or use Interview.']):
      model.mix?.probe?tr(['演练仅写入合成信号。','Rehearsal writes synthetic signals only.']):
      tr(['仅录制此总线限幅后的立体声，需确认新文件。','Records this stereo bus after limiting. Choose a new file to confirm.']);
    return {phase,time:elapsed(own?take.frames:0),active,canStart,canStop,label:tr(phases[phase]),message};
  }
  function paint() {
    for (const el of [strip,badge]) {
      el.hidden=!take;
      if (!take) continue;
      const {phase,time,label,message,canStop}=status(take.id);
      const [title,clock,detail,button]=el.children;
      if (el.dataset.phase!==phase) el.dataset.phase=phase;
      put(title,take.code+' · '+label);
      put(clock,time);
      put(detail,phase==='failed'?message:'');
      el.title=phase==='failed'?message:label;
      button.hidden=busy() && !canStop;
      put(button,busy()?tr(['停止录音','Stop WAV']):tr(['关闭','Dismiss']));
    }
    if (root?.open) root.dispatchEvent(new Event('recordchange'));
    changed?.();
  }
  function start(id) {
    if (!status(id).canStart) return;
    const slot=model.mix.buses.findIndex(item=>item.id===id);
    take={id,code:model.mix.buses[slot].code,run:state.run,slot,phase:'selecting',frames:0};
    paint();
    post({action:'record',op:'start',run:take.run,slot});
  }
  function stop(id) {
    if (!take || id!==take.id || !status(id).canStop) return;
    take.phase='finishing';
    paint();
    post({action:'record',op:'stop',run:take.run,slot:take.slot});
  }
  for (const el of [strip,badge]) el.lastChild.onclick=()=>{
    if (!take) return;
    if (busy()) stop(take.id);
    else { take=null; paint(); }
  };
  function receive(data) {
    if (!busy() || data.run!==take.run || data.slot!==take.slot || data.phase==='idle' ||
        !Object.hasOwn(phases,data.phase) || !Number.isSafeInteger(data.frames) || data.frames<0) return;
    if (take.phase==='finishing' && !terminal.has(data.phase) && data.phase!=='finishing') return;
    take.acknowledged=true;
    take.phase=data.phase;
    take.frames=Math.max(take.frames,data.frames);
    take.reason=Object.hasOwn(failures,data.reason)?data.reason:'interrupted';
    paint();
  }
  const allowed=(id,graph)=>!busy() || id!==take.id || hasTap(graph);
  return {status,start,stop,receive,allowed,busy,
    summary(run) {
      if (!take || take.run !== run) return null;
      return {bus:take.code,phase:take.phase,time:elapsed(take.frames)};
    },
    canTravel:mix=>!busy() || allowed(take.id,mix.racks?.[take.id]),
    // Diagnostic only: returns the frozen stem review, or null. Never
    // posts, flushes or starts a take.
    reviewStemSelection(selection) {
      const input = stemDiagnosticInput(selection);
      return input ? reviewStemDiagnostic(input) : null;
    },
    recheckStemSelection(prior, selection) {
      const input = stemDiagnosticInput(selection);
      return input ? recheckStemDiagnostic(prior, input) : null;
    },
    // Diagnostic only: original WeakMap review + independent recheck
    // + mount-owned latest() receipt. Never queries or posts.
    preflightStemApplied,
    // Diagnostic only: requires the exact issued preflight object and
    // the same receipt query; a new query requires a fresh preflight.
    recheckStemApplied,
    // Active read-only plan-receipt diagnostic, delegated to the
    // mountStudio-owned query cache. The stem review above never calls
    // this: it stays snapshot-only. Querying is explicit; nothing here
    // posts automatically, flushes a plan or authorizes a take.
    queryPlanReceipt() {
      return typeof planReceipt?.query === 'function' ? planReceipt.query() : null;
    },
    receivePlanReceipt(data) {
      return typeof planReceipt?.receive === 'function' ? planReceipt.receive(data) : null;
    },
    planReceiptLatest() {
      return typeof planReceipt?.latest === 'function' ? planReceipt.latest() : null;
    },
    mount(dialog) {
      root=dialog;
      dialog.querySelector('.wf-foot').append(badge);
      paint();
    },
    refresh() { if (take || root?.open) paint(); },
    ending() {
      if (!busy()) return;
      // A stop can beat the start request to the host. In that case there
      // is no native take to drain and no later transport event to await.
      if (take.acknowledged) take.phase='finishing';
      else Object.assign(take,{phase:'failed',reason:'interrupted'});
      paint();
    }
  };
}
