// SPDX-License-Identifier: AGPL-3.0-only
import { catalog, createNode, editGraph, onOutputPath, validateGraph } from '../../packages/routes/workflow.mjs';

function requireEdit(ok) {
  if (!ok) throw Error('Invalid canvas edit');
}
const node=(graph,id)=>graph.nodes.find(n=>n.id===id);
const input=(graph,to,port=0)=>graph.links.find(l=>l.to===to && l.port===port);
const outputs=(graph,id)=>graph.links.filter(l=>l.from===id);
const bound=x=>Math.max(-4096,Math.min(8192,x));

function selection(graph,ids,notes=false) {
  requireEdit(Array.isArray(ids) && ids.length && ids.length<=graph.nodes.length && new Set(ids).size===ids.length);
  return ids.map(id=>{
    const n=node(graph,id);
    requireEdit(n && Object.hasOwn(catalog,n.kind) && (notes || n.kind!=='note'));
    return n;
  });
}

// An explicit insertion after a split processes all its destinations.
// To affect only one branch, address its destination port instead.
function insertAfter(graph,after,first,last) {
  for (const link of outputs(graph,after)) link.from=last;
  graph.links.push({from:after,to:first,port:0});
}

function add(graph,{kind,after,to,port=0,x,y,draft=false,branchFrom}) {
  if (draft) requireEdit(after===undefined && to===undefined && branchFrom===undefined);
  const branching=branchFrom!==undefined;
  if (branching) {
    requireEdit(after===undefined && to===undefined && kind!=='note');
    const origin=node(graph,branchFrom);
    requireEdit(branchFrom==='src' || (origin && Object.hasOwn(catalog,origin.kind) &&
      origin.kind!=='note'));
  }
  const before=to ?? 'out';
  const wire=draft ? undefined : input(graph,before,port);
  const left=node(graph,after ?? (branching ? branchFrom : wire?.from)), right=node(graph,before);
  const next=createNode(graph,kind,x ?? bound(left ? left.x+280 : right?.x-280),
    y ?? left?.y ?? right?.y);
  graph.nodes.push(next);
  if (kind==='note' || draft) return;
  if (branching) {
    // A new branch feeds only the new node; existing cables stay untouched.
    graph.links.push({from:branchFrom,to:next.id,port:0});
    return;
  }
  if (after!==undefined && to===undefined) {
    requireEdit(left && left.id===after);
    insertAfter(graph,after,next.id,next.id);
  } else {
    requireEdit(after===undefined || wire?.from===after);
    if (wire) {
      graph.links.push({from:wire.from,to:next.id,port:0});
      wire.from=next.id;
    } else {
      // Inserting before an unplugged port must not reopen a path.
      graph.links.push({from:next.id,to:before,port});
    }
  }
}

function moveLink(graph,{oldTo,oldPort=0,oldFrom,from,to,port=0}) {
  const old=input(graph,oldTo,oldPort);
  requireEdit(old && (oldFrom===undefined || old.from===oldFrom) && node(graph,from) && node(graph,to));
  if (old.to!==to || old.port!==port) requireEdit(old.from===from);
  // Moving a cable never silently drops another cable, especially Mix A/B.
  const occupied=input(graph,to,port);
  requireEdit(!occupied || occupied===old);
  graph.links.splice(graph.links.indexOf(old),1);
  graph.links.push({from,to,port});
}

// The preview describes every destination. If any wire was moved in the
// meantime the entire edit must fail, including a requested disconnection.
function fan(graph,{from,replacement,targets}) {
  const links=outputs(graph,from);
  requireEdit(links.length && links.length===targets?.length && from!=='out' && from!==replacement);
  requireEdit(links.every(link=>targets.some(t=>t.to===link.to && t.port===link.port)));
  if (replacement===null) graph.links=graph.links.filter(l=>l.from!==from);
  else for (const link of links) link.from=replacement;
}

// A shared reroute owns a subset of an output's cables. Resolve every
// original input before changing any of them, including both arms of a mix.
function reroute(graph,{scope,from,replacement,targets}) {
  requireEdit(Array.isArray(targets) && targets.length>1 && targets.length<=graph.links.length &&
    from!==replacement && from!=='out' && node(graph,replacement));
  const links=new Set();
  for (const target of targets) {
    requireEdit(target.scope===scope && target.from===from && target.to!=='rec' &&
      (target.port===0 || target.port===1));
    const link=input(graph,target.to,target.port);
    requireEdit(link && link.from===from && !links.has(link));
    links.add(link);
  }
  for (const link of links) link.from=replacement;
}

function parallel(graph,n) {
  const dry=input(graph,n.id);
  const after=outputs(graph,n.id);
  requireEdit(dry && after.length && n.kind!=='mix');
  const mix=createNode(graph,'mix',bound(n.x+280),n.y);
  n.y=bound(n.y+208);
  graph.nodes.push(mix);
  for (const link of after) link.from=mix.id;
  graph.links.push({from:dry.from,to:mix.id,port:0},{from:n.id,to:mix.id,port:1});
}

function remove(graph,ids) {
  selection(graph,ids,true);
  const gone=new Set(ids), bridge=new Map();
  for (const id of ids) {
    const incoming=graph.links.filter(l=>l.to===id);
    if (node(graph,id).kind!=='mix' && incoming.length===1 && outputs(graph,id).length===1) bridge.set(id,incoming[0].from);
  }
  graph.nodes=graph.nodes.filter(n=>!gone.has(n.id));
  // Resolve entire runs on the original graph, regardless of selection order.
  // Removing a junction leaves its destinations disconnected.
  graph.links=graph.links.filter(link=>{
    if (gone.has(link.to)) return false;
    while (bridge.has(link.from)) link.from=bridge.get(link.from);
    return !gone.has(link.from);
  });
}

function paste(graph,{source,ids,after}) {
  validateGraph(source);
  const chosen=selection(source,ids,true);
  const copy=new Map();
  if (after!==undefined) requireEdit(node(graph,after));
  for (const n of chosen) {
    // A pasted processor is a new instance, even when both IDs happen to match.
    const {id}=createNode(graph,n.kind,n.x,n.y);
    copy.set(n.id,id);
    graph.nodes.push({...structuredClone(n),id,x:bound(n.x+48),y:bound(n.y+208)});
  }
  for (const {from,to,port} of source.links) if (copy.has(from) && copy.has(to))
    graph.links.push({from:copy.get(from),to:copy.get(to),port});
  if (after===undefined) return;
  const audio=chosen.filter(n=>n.kind!=='note').map(n=>copy.get(n.id));
  const first=audio.filter(id=>!input(graph,id) && !input(graph,id,1));
  const last=audio.filter(id=>!outputs(graph,id).length);
  requireEdit(first.length===1 && last.length===1);
  insertAfter(graph,after,first[0],last[0]);
}

// One transaction within a single send/bus graph. The owner applies the
// whole-mix rack budget on commit. Failed edits cannot mutate a live rack.
export function editCanvas(graph,cmd,ids=[],args={}) {
  validateGraph(graph);
  const next=editGraph(graph);
  switch (cmd) {
    case 'chain':
      next.bypass=!graph.bypass;
      if (next.bypass) next.guardBypass=true;
      break;
    case 'add': add(next,args); break;
    case 'parallel': parallel(next,selection(next,ids)[0]); break;
    case 'delete': remove(next,ids); break;
    case 'mute': case 'unmute':
      for (const n of selection(next,ids)) n.muted=cmd==='mute';
      break;
    case 'bypass': case 'enable':
      for (const n of selection(next,ids)) n.bypass=cmd==='bypass';
      break;
    case 'link': case 'unlink': {
      const {from,to,port=0}=args;
      const old=input(next,to,port);
      if (cmd==='unlink') requireEdit(old);
      if (old) next.links.splice(next.links.indexOf(old),1);
      if (cmd==='link') next.links.push({from,to,port});
      break;
    }
    case 'move-link': moveLink(next,args); break;
    case 'fan': fan(next,args); break;
    case 'reroute': reroute(next,args); break;
    case 'paste': paste(next,args); break;
    default: throw Error('Unknown canvas edit');
  }
  // Only adopt guarded bypass for the edited signal path. In particular,
  // pasting a detached island into a legacy rack must preserve its sound.
  if (!next.guardBypass && (cmd==='link' || cmd==='unlink' || cmd==='move-link' ?
    onOutputPath(graph,cmd==='move-link' ? [args.oldTo,args.to] : [args.to]) :
    cmd==='fan' ? onOutputPath(graph,[args.from]) :
    cmd==='reroute' ? onOutputPath(graph,args.targets.map(link=>link.to)) :
    ['mute','unmute','bypass','enable','delete'].includes(cmd) && onOutputPath(graph,ids)))
    next.guardBypass=true;
  validateGraph(next);
  return next;
}
