// SPDX-License-Identifier: AGPL-3.0-only
import { executionOrder, placeColumns } from '../../third_party/litegraph/order.js';

const param=(zh,en,min,max,initial,step,unit='')=>({label:[zh,en],min,max,initial,step,unit});
const node=(group,zh,en,tip,hint,...params)=>({group,label:[zh,en],hint:[tip,hint],params});
const trim=(zh='增益',en='Gain',db=0)=>param(zh,en,-60,12,db,0.5,'dB');
export const catalog={
  gain:node('level','增益','Gain','按分贝调整，最低档完全静音。','Trim the signal. The lowest setting mutes it.',trim()),
  pan:node('space','声像','Pan','负值偏左，正值偏右。','Shift the balance to the left or right.',param('左右平衡','Balance',-100,100,0,1,'%')),
  width:node('space','立体声宽度','Stereo width','从单声道到双倍侧声，100% 为原声。','Scale the side signal. 100% preserves the field.',param('宽度','Width',0,200,100,1,'%')),
  mono:node('utility','合成单声道','Mono','将左右声道等量相加。','Average left and right into both channels.'),
  swap:node('utility','交换左右','Swap L/R','将左右声道对调。','Exchange the left and right channels.'),
  invert:node('utility','极性反转','Polarity','同时反转左右声道的极性。','Reverse the polarity of both channels.'),
  mix:node('mix','双路混音','Mixer','汇合两个分支。旁路时只保留 A。','Sum two branches. Bypass passes A only.',trim('A 路','Input A',-6),trim('B 路','Input B',-6)),
  highpass:node('tone','低切','High pass','滤除低频振动与风噪。','Reduce rumble below the cutoff.',param('频率','Cutoff',20,1000,80,1,'Hz')),
  lowpass:node('tone','高切','Low pass','减弱高频毛刺。','Roll off highs above the cutoff.',param('频率','Cutoff',1000,20000,10500,10,'Hz')),
  softclip:node('tone','软饱和','Soft clip','为强信号加入柔和的饱和感。','Soften strong peaks with saturation.',param('驱动','Drive',0,24,3,0.5,'dB')),
  note:node('utility','便签','Note','留在本机场景的文字，不进入音频链。','Local scene text, excluded from the signal path.')
};

export function emptyGraph() {
  return {nodes:[{id:'src',kind:'source',x:40,y:160},{id:'out',kind:'output',x:880,y:160}],
    links:[{from:'src',to:'out',port:0}],bypass:false};
}
function requireValue(ok) { if (!ok) throw Error('Invalid effect graph'); }
const finite=(x,min,max)=>Number.isFinite(x) && min<=x && x<=max;
const fields=(obj,allowed)=>obj && typeof obj==='object' && !Array.isArray(obj)
  && Object.keys(obj).every(key=>allowed.includes(key));
const terminal=kind=>kind==='source'||kind==='output';
export function createNode(graph,kind,x,y) {
  requireValue(Object.hasOwn(catalog,kind));
  let num=1;
  while (graph.nodes.some(n=>n.id==='n'+num)) num++;
  return {id:'n'+num,kind,x,y,values:catalog[kind].params.map(p=>p.initial),bypass:false,text:''};
}
function check(graph) {
  requireValue(fields(graph,['nodes','links','bypass']) && typeof graph.bypass==='boolean'
    && Array.isArray(graph.nodes) && graph.nodes.length<=30 && Array.isArray(graph.links) && graph.links.length<=33);
  const ids=new Map(), incoming=new Map();
  let notes=0, count=0;
  for (const n of graph.nodes) {
    requireValue(fields(n,['id','kind','x','y','values','bypass','text','color']) && typeof n.id==='string' &&
      !ids.has(n.id) && finite(n.x,-4096,8192) && finite(n.y,-4096,8192) && typeof n.kind==='string');
    if (terminal(n.kind)) {
      requireValue(n.id===(n.kind==='source'?'src':'out') && fields(n,['id','kind','x','y']));
    } else {
      requireValue(/^n[1-9]\d{0,5}$/.test(n.id) && Object.hasOwn(catalog,n.kind) && typeof n.bypass==='boolean');
      const {params}=catalog[n.kind];
      requireValue(Array.isArray(n.values) && n.values.length===params.length &&
        params.every(({min,max},i)=>finite(n.values[i],min,max)));
      if (n.kind==='note') {
        requireValue(++notes<=12 && typeof n.text==='string' && n.text.length<=640 &&
          !/[\u0000-\u0008\u000b\u000c\u000e-\u001f\u007f\u202a-\u202e\u2066-\u2069]/u.test(n.text)
          && (n.color===undefined || ['amber','mint','rose','blue'].includes(n.color)));
      } else requireValue(++count<=16 && (n.text===undefined || n.text==='') && n.color===undefined);
    }
    ids.set(n.id,n);
    incoming.set(n.id,[]);
  }
  requireValue(ids.has('src') && ids.has('out'));
  for (const edge of graph.links) {
    requireValue(fields(edge,['from','to','port']));
    const {from,to,port}=edge;
    requireValue(ids.has(from) && ids.has(to) && from!==to && from!=='out' && to!=='src' &&
      ids.get(from).kind!=='note' && ids.get(to).kind!=='note' &&
      (port===0 || (port===1 && ids.get(to).kind==='mix')) && !incoming.get(to)[port]);
    incoming.get(to)[port]=from;
  }
  const audio=graph.nodes.filter(n=>n.kind!=='note');
  const {ordered}=executionOrder(audio,graph.links);
  return {ids,incoming,audio,ordered};
}
export function validateGraph(graph) {
  check(graph);
  return true;
}
export function arrange(graph) {
  const next=structuredClone(graph);
  placeColumns(check(next).audio,next.links);
  return next;
}

// Output-driven lowering. Skip disconnected islands and notes. Never turn a
// missing input into dry sound. Slot zero is the single gated stereo source.
export function compileGraph(graph) {
  const {ids,incoming,ordered}=check(graph);
  if (graph.bypass) return [];
  const active=new Set(), signals=new Map([['src',true]]);
  const parents=id=>incoming.get(id);
  for (const id of ordered) {
    if (id==='src') continue;
    const {kind,values,bypass}=ids.get(id);
    const [a,b]=parents(id);
    let live=signals.get(a);
    if (!bypass && kind==='gain') live=live && values[0]>-60;
    if (!bypass && kind==='mix') live=(live && values[0]>-60) || (signals.get(b) && values[1]>-60);
    signals.set(id,Boolean(live));
  }
  if (!signals.get('out')) return [['silence',0,0]];
  const visit=id=>{
    if (!signals.get(id) || active.has(id)) return;
    active.add(id);
    const [a,b]=parents(id);
    const n=ids.get(id);
    if (n.bypass || n.kind!=='mix' || n.values[0]>-60) visit(a);
    if (n.kind==='mix' && !n.bypass && n.values[1]>-60) visit(b);
  };
  visit('out');
  const plan=[], slots=new Map([['src',0]]);
  for (const id of ordered) {
    if (!active.has(id) || id==='src' || id==='out') continue;
    const {kind,bypass,values}=ids.get(id);
    const [a,b]=parents(id).map(key=>slots.get(key));
    if (bypass) slots.set(id,a);
    else {
      const params=kind==='mix' ? [a===undefined?-60:values[0],b===undefined?-60:values[1]] : values;
      slots.set(id,plan.push([kind,a??0,b??0,...params]));
    }
  }
  return plan;
}

export function rackPlan(mix) {
  const racks=mix.racks;
  if (!racks) return [];
  requireValue(typeof racks==='object' && !Array.isArray(racks) && Object.keys(racks).length<=16);
  const plans=[];
  let count=0, delays=0;
  const possible=new Set([...mix.buses,...mix.edges].map(item=>item.id));
  for (const [id,graph] of Object.entries(racks)) {
    requireValue(possible.has(id));
    const ops=compileGraph(graph);
    for (const n of graph.nodes) {
      if (!terminal(n.kind) && n.kind!=='note') count++;
      if (['delay','reverb','chorus'].includes(n.kind)) delays++;
    }
    if (!ops.length) continue;
    const edge=mix.edges.find(item=>item.id===id);
    const input=edge ? mix.inputs.findIndex(item=>item.id===edge.sourceNode) : -1;
    const bus=mix.buses.findIndex(item=>item.id===(edge?edge.destinationNode:id));
    requireValue(bus>=0 && (!edge || input>=0));
    plans.push([input,bus,ops]);
  }
  requireValue(count<=64 && delays<=8 && plans.reduce((n,row)=>n+row[2].length,0)<=64);
  return plans;
}

// Persist the graph only. Derived gate status is restored after every scene
// load, device assignment or editor commit, independent of signal meters.
export function assignRacks(mix,racks) {
  const plans=rackPlan({...mix,racks});
  if (Object.keys(racks).length) mix.racks=structuredClone(racks);
  else delete mix.racks;
  for (const item of [...mix.buses,...mix.edges]) delete item.rackClosed;
  for (const [i,j,ops] of plans) if (ops[0][0]==='silence') {
    const target=i<0 ? mix.buses[j] : mix.edges[i*mix.buses.length+j];
    target.rackClosed=true;
  }
}

const recipes=[
  ['voice',['解说 · 清晰人声','Voice · Clarity'],[['highpass',85],['lowpass',16500],['gain',-2]]],
  ['broadcast',['通话 · 对讲机','Voice · Radio'],[['highpass',380],['lowpass',3200],['softclip',6],['mono']]],
  ['headphones',['监听 · 收窄声场','Monitor · Narrow'],[['width',70],['gain',-3]]],
  ['parallel',['并行 · 干声与饱和','Parallel · Warmth'],[['highpass',110],['softclip',8],['mix',-3,-12]]],
  ['empty',['清空 · 原声','Reset · Dry'],[]]
];
export const presets=recipes.map(([id,label])=>({id,label}));
export function makePreset(id) {
  const recipe=recipes.find(row=>row[0]===id);
  requireValue(recipe);
  const graph=emptyGraph();
  if (!recipe[2].length) return graph;
  graph.links=[];
  let prev='src';
  for (const [kind,...values] of recipe[2]) {
    const n=createNode(graph,kind,0,0);
    if (values.length) n.values=values;
    graph.nodes.push(n);
    if (kind==='mix') {
      graph.links.push({from:'src',to:n.id,port:0},{from:prev,to:n.id,port:1});
    } else graph.links.push({from:prev,to:n.id,port:0});
    prev=n.id;
  }
  graph.links.push({from:prev,to:'out',port:0});
  return arrange(graph);
}
