// SPDX-License-Identifier: AGPL-3.0-only
import { catalog, emptyGraph, validateGraph } from '../../packages/routes/workflow.mjs';
import { editCanvas } from './canvas-edit.mjs';

const MAX_NAME=72;
// A tall canvas can span many parallel racks. These are layout units;
// the range of the compiler's legacy coordinates is much smaller.
const MAX_COORD=100000;
const CONTROL=/[\u0000-\u001f\u007f\u202a-\u202e\u2066-\u2069]/u;
const KEYS={
  template:['version','name','graph'],
  graph:['nodes','links']
};

const fail=message=>{ throw Error(message); };
const isPlain=value=>value!==null && typeof value==='object' && !Array.isArray(value) &&
  (Object.getPrototypeOf(value)===Object.prototype || Object.getPrototypeOf(value)===null);
const onlyKeys=(obj,allowed,required=allowed)=>isPlain(obj) &&
  Object.keys(obj).every(key=>allowed.includes(key)) && required.every(key=>Object.hasOwn(obj,key));
const finite=(x,min,max)=>typeof x==='number' && Number.isFinite(x) && min<=x && x<=max;
const validName=name=>{
  if (typeof name!=='string') fail('Template name must be text');
  const clean=name.trim();
  if (!clean || clean.length>MAX_NAME || CONTROL.test(clean)) fail('Invalid template name');
  return clean;
};
const terminal=kind=>kind==='source'||kind==='output'||kind==='recorder';

// Copy only intrinsic effect data. Editor identities, terminal wiring, recorder
// attachments, devices and any executable metadata never leave the local graph.
export function captureTemplate(graph,ids,positions,name){
  validateGraph(graph);
  const cleanName=validName(name);
  if (!Array.isArray(ids) || !ids.length || ids.length>28 || new Set(ids).size!==ids.length)
    fail('Invalid template selection');
  if (!Array.isArray(positions) || positions.length!==ids.length)
    fail('Template positions must match the selection');
  const selected=ids.map(id=>{
    if (typeof id!=='string') fail('Invalid template selection');
    const node=graph.nodes.find(item=>item.id===id);
    if (!node || terminal(node.kind) || !Object.hasOwn(catalog,node.kind))
      fail('Template selection contains a non-effect node');
    return node;
  });
  const coords=positions.map(point=>{
    if (!onlyKeys(point,['x','y'],['x','y']) ||
        !finite(point.x,-MAX_COORD,MAX_COORD) || !finite(point.y,-MAX_COORD,MAX_COORD))
      fail('Invalid template position');
    return {x:point.x,y:point.y};
  });
  const minX=Math.min(...coords.map(point=>point.x));
  const minY=Math.min(...coords.map(point=>point.y));
  const map=new Map(selected.map((node,index)=>[node.id,'n'+(index+1)]));
  const nodes=selected.map((node,index)=>{
    const {x,y}=coords[index];
    const base={id:map.get(node.id),kind:node.kind,x:x-minX,y:y-minY,
      values:[...node.values],bypass:node.bypass};
    if (node.kind==='note') {
      const copy={...base,text:node.text};
      if (node.color!==undefined) copy.color=node.color;
      return copy;
    }
    if (Object.hasOwn(node,'muted')) base.muted=node.muted;
    return base;
  });
  const links=[];
  for (const link of graph.links) {
    if (map.has(link.from) && map.has(link.to))
      links.push({from:map.get(link.from),to:map.get(link.to),port:link.port});
  }
  return validateTemplate({version:1,name:cleanName,graph:{nodes,links}});
}

// Strict decoding for templates arriving from untrusted storage or imports.
// Rebuild the object from explicit fields only; never forward extra properties.
export function validateTemplate(data){
  if (!onlyKeys(data,KEYS.template,KEYS.template)) fail('Invalid template');
  if (data.version!==1) fail('Unsupported template version');
  const name=validName(data.name);
  const graph=data.graph;
  if (!onlyKeys(graph,KEYS.graph,KEYS.graph)) fail('Invalid template graph');
  if (!Array.isArray(graph.nodes) || !graph.nodes.length || graph.nodes.length>28)
    fail('Invalid template nodes');
  if (!Array.isArray(graph.links) || graph.links.length>34)
    fail('Invalid template links');
  const {nodes,links}=graph;
  const ids=new Set();
  for (const n of nodes) {
    if (!isPlain(n) || typeof n.kind!=='string' || !Object.hasOwn(catalog,n.kind) ||
        !finite(n.x,0,MAX_COORD) || !finite(n.y,0,MAX_COORD) ||
        (n.kind!=='note' && Object.hasOwn(n,'text'))) fail('Invalid template node');
    ids.add(n.id);
  }
  if (links.some(link=>!isPlain(link) || !ids.has(link.from) || !ids.has(link.to)))
    fail('External template wire');
  // One source of truth for fields, types, parameter ranges, ports and cycles.
  validateGraph(sourceGraph(graph));
  return {version:1,name,graph:structuredClone({nodes,links})};
}

function sourceGraph({nodes,links}) {
  const source=emptyGraph();
  source.links=links;
  source.nodes.push(...nodes.map(n=>({...n,x:Math.min(n.x,8192),y:Math.min(n.y,8192)})));
  return source;
}

export function instantiateTemplate(graph,template) {
  const clean=validateTemplate(template);
  return editCanvas(graph,'paste',[],{source:sourceGraph(clean.graph),ids:clean.graph.nodes.map(n=>n.id)});
}
