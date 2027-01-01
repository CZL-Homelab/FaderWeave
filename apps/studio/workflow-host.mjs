// SPDX-License-Identifier: AGPL-3.0-only
import { tag } from '../console/ui.mjs';
import { emptyGraph, assignRacks, detachMissingFeeds, withoutRecorder, editGraph, processorId, rackPositions, sameGraph } from '../../packages/routes/workflow.mjs';
import { mountWorkflow, positionRecorder } from './workflow.mjs';

export function workflowHost({model,apply,render,recorder,openCard}) {
  const root=document.createElement('dialog');
  root.id='workflow';
  document.body.append(root);
  let dispose, scope, api, copied, meter, busId, frameTime=0;
  const past=[], future=[];
  const current=()=>model.mix.racks?.[scope]??emptyGraph();
  function scopes() {
    const {mix,t}=model;
    const name=item=>tag(item)+' · '+(item.alias || t(item.titleKey));
    const inputs=new Map(mix.inputs.map(input=>[input.id,input]));
    const buses=new Map(mix.buses.map(bus=>[bus.id,bus]));
    const used=id=>Boolean(mix.racks?.[id]);
    const sends=mix.edges.map(edge=>{
      const source=name(inputs.get(edge.sourceNode)), output=name(buses.get(edge.destinationNode));
      return {kind:'send',id:edge.id,label:source+' → '+output,source,output,active:edge.enabled,used:used(edge.id)};
    });
    return [...sends,...mix.buses.map(bus=>({kind:'bus',id:bus.id,label:name(bus),
      source:model.lang==='zh'?'总线合计':'Bus sum',output:name(bus),active:Boolean(bus.target),used:used(bus.id)}))];
  }
  // Only restore the graph on undo. Never undo a simultaneous microphone
  // mute from the tray, a shortcut or another controller.
  function replace(graph) {
    const racks={...model.mix.racks};
    if (graph.nodes.length===2 && graph.links.length===1 && !graph.bypass &&
        JSON.stringify(graph)===JSON.stringify(emptyGraph())) delete racks[scope];
    else racks[scope]=graph;
    apply(()=>assignRacks(model.mix,detachMissingFeeds(model.mix,racks)),true);
  }
  function travel(from,to) {
    if (!root.open || !from.length) return;
    const old=from.at(-1);
    if (!recorder.allowed(old.scope,old.graph)) return;
    from.pop();
    scope=old.scope;
    to.push({scope,graph:current()});
    replace(old.graph);
    mount();
  }
  function mount() {
    dispose?.();
    root.replaceChildren();
    api={lang:model.lang,scopes:scopes(),scope,graph:editGraph(current()),close,
      mixer:model.strips ? ()=>{ const id=scope; close(); model.strips.showMixer(id); } : undefined,
      pick:model.inUse && openCard ? node=>openCard(processorId(node)) : undefined,
      record:()=>recorder.status(scope), startRecord:()=>recorder.start(scope), stopRecord:()=>recorder.stop(scope),
      canUndo:!!past.length,canRedo:!!future.length,
      select(id) {
        if (!root.open || !api.scopes.some(row=>row.id===id)) return;
        scope=id;
        mount();
      },
      save(graph,id=scope) {
        if (!root.open || id!==scope || model.live || !recorder.allowed(scope,graph)) return false;
        const before=current();
        if (sameGraph(before,graph)) return true;
        try { replace(graph); } catch { return false; }
        past.push({scope,graph:before});
        if (past.length>64) past.shift();
        future.length=0;
        api.canUndo=true;
        api.canRedo=false;
        api.scopes.find(s=>s.id===scope).used=Boolean(model.mix.racks?.[scope]);
        return true;
      },
      undo:()=>travel(past,future),redo:()=>travel(future,past)};
    dispose=mountWorkflow(root,api);
    busId=model.mix.edges.find(row=>row.id===scope)?.destinationNode || scope;
    const zh=model.lang==='zh';
    const tools=document.createElement('div');
    tools.className='rack-transfer';
    const copy=document.createElement('button'), paste=document.createElement('button');
    copy.dataset.rack='copy';
    paste.dataset.rack='paste';
    copy.textContent=zh?'复制整图':'Copy FX';
    paste.textContent=zh?'粘贴':'Paste';
    copy.title=zh?'在这次编辑中复制到其他发送或总线':'Copy this graph to another send or bus in this editor';
    paste.title=zh?'替换此图，可撤销':'Replace this graph. Undo available.';
    paste.disabled=!copied;
    copy.onclick=()=>{
      copied=withoutRecorder(current());
      paste.disabled=false;
      copy.textContent=zh?'已复制':'Copied';
    };
    paste.onclick=()=>{
      if (!copied) return;
      const rec=current().nodes.find(n=>n.id==='rec');
      // Each paste creates new processor instances, even back into its source.
      const fresh=structuredClone(copied);
      if (api.save(rec?positionRecorder(fresh,rec):fresh,scope)) mount();
      else paste.textContent=zh?'容量已满':'Limit reached';
    };
    tools.append(copy,paste);
    root.querySelector('.wf-stage').append(tools);
    if (model.inUse) {
      const widget=document.createElement('div');
      widget.className='rack-level';
      const name=model.mix.buses.find(bus=>bus.id===busId).code;
      const title=name+(zh?' · 总线输出':' · Bus output');
      widget.title=title;
      widget.innerHTML='<span></span><meter min="-60" max="0"></meter><output>—</output>';
      widget.firstChild.textContent=title;
      root.querySelector('.wf-count').after(widget);
      meter=widget.querySelector('meter');
      meter.setAttribute('aria-label',title);
      frameTime=0;
    }
    recorder.mount(root);
  }
  // Actual post-limiter bus peak, including all other sends on that bus.
  function levels(data, fx) {
    if (!meter || !root.open || document.hidden) return;
    const now=performance.now(), pair=data?.[busId];
    if (pair && now-frameTime<80) return;
    frameTime=now;
    const peak=pair?Math.max(pair.l,pair.r):null;
    const label=peak===null?'—':(peak<=-60?'≤−60':peak.toFixed(1))+' dB';
    if (meter.nextSibling.textContent!==label) {
      if (peak===null) meter.removeAttribute('value');
      else meter.value=peak;
      meter.nextSibling.textContent=label;
    }
    updateReduction(fx);
  }
  // Read-only per-node gain reduction from real DSP state. Bypassed,
  // muted, disconnected or not-yet-processed compressors show No data.
  function updateReduction(fx) {
    const slots=[...root.querySelectorAll('[data-gr]')];
    if (data_null(fx)) { for (const el of slots) el.textContent=''; return; }
    const edge=model.mix.edges.find(row=>row.id===scope);
    const source=edge ? model.mix.inputs.indexOf(model.mix.inputs.find(i=>i.id===edge.sourceNode)) : model.mix.inputs.length;
    const output=edge ? model.mix.buses.indexOf(model.mix.buses.find(b=>b.id===edge.destinationNode))
                      : model.mix.buses.indexOf(model.mix.buses.find(b=>b.id===scope));
    if (source<0 || output<0) return;
    let positions;
    try { positions=rackPositions(current()); } catch { return; }
    for (const node of current().nodes) {
      if (node.kind!=='compressor') continue;
      const el=root.querySelector(`.wf-card[data-wf-node="${node.id}"] [data-gr]`);
      if (!el) continue;
      const pos=positions.get(node.id);
      const entry=pos===undefined ? undefined : fx?.[source]?.[output]?.find(item=>item[2]===pos);
      el.textContent=entry?.[1]===true && Number.isFinite(entry[0]) ? entry[0].toFixed(1)+' dB'
        : model.lang==='zh' ? '无数据' : 'No data';
    }
  }
  function data_null(fx) { return fx===undefined; }
  function open(id,intent) {
    if (root.open || !model.mix || model.live) return;
    const choices=scopes(), own=model.mix.edges.filter(e=>e.sourceNode===model.selected);
    scope=choices.find(item=>item.id===id)?.id ||
      model.mix.buses.find(b=>b.id===model.selected)?.id ||
      own.find(e=>model.mix.racks?.[e.id])?.id || own.find(e=>e.enabled)?.id || own[0]?.id || choices[0].id;
    if (intent && scope!==id) return;
    showScope(scope);
    if (intent) api.enter(intent);
  }
  function showScope(id) {
    scope=id;
    if (!root.open) {
      root.setAttribute('aria-label',model.t('workflowTitle'));
      root.showModal();
    }
    mount();
  }
  function locate(target) {
    if (model.live || !model.inUse) return 'stale';
    const graph=model.mix?.racks?.[target.scope];
    const node=graph?.nodes.find(n=>n.id===target.node);
    if (!node || node.kind!==target.kind || processorId(node)!==target.id ||
        !Number.isFinite(node.values[target.index])) return 'stale';
    if (document.querySelector('dialog[open]:not(#workflow)') || (root.open && api.busy())) return 'busy';
    // No default scope or selection fallback. Reuse the current window and
    // retain the editor's undo/redo stacks across a scope change.
    if (!root.open || scope!==target.scope) showScope(target.scope);
    return api.reveal(target) ? 'located' : 'stale';
  }
  function close() {
    if (!root.open) return;
    root.close();
    dispose?.();
    dispose=null;
    api=null;
    meter=copied=null;
    root.replaceChildren();
    past.length=future.length=0;
    render();
    document.querySelector('#bar [data-action=workflow]')?.focus({preventScroll:true});
  }
  root.addEventListener('cancel',event=>{event.preventDefault();close();});
  // An authorized shortcut can patch a send while a parameter is being
  // edited. Refresh the label without rebuilding the inspector or history.
  function refresh() {
    if (!root.open || !api) return;
    const row=api.scopes.find(item=>item.id===scope);
    if (row.kind!=='send') return;
    const active=!!model.mix.edges.find(edge=>edge.id===scope)?.enabled;
    if (active===row.active) return;
    row.active=active;
    root.dispatchEvent(new Event('routechange'));
  }
  return {open,locate,close,levels,refresh};
}
