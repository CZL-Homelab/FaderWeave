// SPDX-License-Identifier: AGPL-3.0-only
import { tag } from '../console/ui.mjs';
import { emptyGraph, assignRacks } from '../../packages/routes/workflow.mjs';
import { mountWorkflow } from './workflow.mjs';

export function workflowHost({model,apply,render}) {
  const root=document.createElement('dialog');
  root.id='workflow';
  document.body.append(root);
  let dispose, scope, api;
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
    apply(()=>assignRacks(model.mix,racks),true);
  }
  function travel(from,to) {
    if (!root.open || !from.length) return;
    const old=from.pop();
    to.push({scope,graph:current()});
    scope=old.scope;
    replace(old.graph);
    mount();
  }
  function mount() {
    dispose?.();
    root.replaceChildren();
    api={lang:model.lang,scopes:scopes(),scope,graph:structuredClone(current()),close,
      canUndo:!!past.length,canRedo:!!future.length,
      select(id) {
        if (!root.open || !api.scopes.some(row=>row.id===id)) return;
        scope=id;
        mount();
      },
      save(graph,id=scope) {
        if (!root.open || id!==scope || model.live) return false;
        const before=current();
        if (JSON.stringify(before)===JSON.stringify(graph)) return true;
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
  }
  function open(id) {
    if (root.open || !model.mix || model.live) return;
    const choices=scopes(), own=model.mix.edges.filter(e=>e.sourceNode===model.selected);
    scope=choices.find(item=>item.id===id)?.id ||
      model.mix.buses.find(b=>b.id===model.selected)?.id ||
      own.find(e=>model.mix.racks?.[e.id])?.id || own.find(e=>e.enabled)?.id || own[0]?.id || choices[0].id;
    root.setAttribute('aria-label',model.t('workflowTitle'));
    root.showModal();
    mount();
  }
  function close() {
    if (!root.open) return;
    root.close();
    dispose?.();
    dispose=null;
    api=null;
    root.replaceChildren();
    past.length=future.length=0;
    render();
    document.querySelector('#bar [data-action=workflow]')?.focus({preventScroll:true});
  }
  root.addEventListener('cancel',event=>{event.preventDefault();close();});
  return {open,close};
}
