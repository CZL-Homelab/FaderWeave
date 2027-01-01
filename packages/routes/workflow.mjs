// SPDX-License-Identifier: AGPL-3.0-only
import { executionOrder, placeColumns } from '../../third_party/litegraph/order.js';

const param=(zh,en,min,max,initial,step,unit='')=>({label:[zh,en],min,max,initial,step,unit});
const node=(group,zh,en,tip,hint,...params)=>({group,label:[zh,en],hint:[tip,hint],params});
const trim=(zh='增益',en='Gain',db=0)=>param(zh,en,-60,12,db,0.5,'dB');
const hz=(min,max,initial)=>param('频率','Frequency',min,max,initial,1,'Hz');
const boost=()=>param('增益','Gain',-18,18,0,0.5,'dB');
const threshold=(min,max,initial)=>param('阈值','Threshold',min,max,initial,0.5,'dB');
const ms=(zh,en,min,max,initial)=>param(zh,en,min,max,initial,1,'ms');
const pct=(zh,en,initial)=>param(zh,en,0,100,initial,1,'%');
const feedback=initial=>param('反馈','Feedback',0,85,initial,1,'%');
const echoFeedback=(zh,en,initial)=>param(zh,en,0,45,initial,1,'%');
const wet=initial=>pct('湿声','Wet',initial);
const rate=(max,initial)=>param('速率','Rate',0.1,max,initial,0.1,'Hz');
export const catalog={
  voiceColor:node('tone','人声音色 XY','Voice color XY','水平改变低高频平衡，向上提升明亮度。此近似处理不产生回声。','Move across to balance low and high tones. Move up for brightness. This approximation adds no echo.',
    param('厚重 ↔ 清亮','Warm ↔ bright',-0.5,0.5,0,0.001),param('明亮度','Brightness',0,1,0,0.001)),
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
  eq:node('tone','参数均衡','Parametric EQ','调节一个频段。Q 越高，作用范围越窄。','Shape one band. Higher Q narrows the bell.',hz(40,16000,2200),boost(),param('品质因数','Q',0.2,10,1,0.1)),
  lowshelf:node('tone','低频搁架','Low shelf','整体调整低频厚度。','Adjust the weight below the corner.',hz(40,2000,160),boost()),
  highshelf:node('tone','高频搁架','High shelf','调整高频亮度。','Shape brightness above the corner.',hz(1000,16000,8000),boost()),
  gate:node('dynamics','噪声门','Gate','低于阈值时按保持与释放时间衰减。','Attenuate quiet passages with adjustable hold and release.',threshold(-80,-10,-45),ms('启动','Attack',0,200,6),ms('保持','Hold',0,1000,100),ms('释放','Release',0,2000,180),param('衰减','Floor',-80,0,-60,1,'dB')),
  compressor:node('dynamics','压缩器','Compressor','联动左右声道，收敛较响的片段。','Tame loud passages with stereo-linked detection.',threshold(-60,0,-18),param('压缩比','Ratio',1,20,3,0.1,':1'),ms('启动','Attack',0,200,10),ms('释放','Release',1,2000,120),param('补偿','Makeup',0,18,1,0.5,'dB'),param('拐点','Knee',0,18,6,0.5,'dB')),
  limiter:node('dynamics','峰值限幅','Limiter','限制节点输出峰值。总线安全限幅始终开启。','Limit local peaks. The final bus limiter stays active.',param('上限','Ceiling',-24,0,-3,0.5,'dB'),ms('释放','Release',1,2000,120)),
  deesser:node('dynamics','消齿音','De-esser','减轻过强的嘶声和气声。','Attenuate strong sibilants in the upper band.',hz(2000,12000,6400),threshold(-60,0,-30),param('最大衰减','Range',0,24,6,0.5,'dB')),
  denoise:node('dynamics','三段抑噪','Noise reduction','开始时用半秒环境声估计底噪。仅在内存保留分频统计。','Allow half a second of room tone for learning. Band statistics stay in memory.',threshold(-80,-10,-45),param('最大衰减','Range',0,36,12,0.5,'dB')),
  delay:node('space','回声延迟','Delay','用反馈控制回声的重复次数。','Set echo spacing and regeneration.',ms('延迟','Time',1,1000,260),feedback(28),wet(22)),
  dualEcho:node('space','双抽头回声','Two-tap echo','同侧与对侧分别延迟。仅第二路回声交换左右。','Set two independent delays. Only the second return swaps left and right.',
    ms('同侧延迟','Same-side time',20,500,120),ms('对侧延迟','Cross-side time',20,500,210),
    echoFeedback('同侧反馈','Same-side feedback',30),echoFeedback('对侧反馈','Cross-side feedback',15),wet(20)),
  shortIR:node('space','短卷积混响','Short convolution','内置立体声房间响应，64 个反射点。并联时可设为纯湿声。','Use the built-in stereo room with 64 reflections. Set Wet to 100% for a parallel return.',wet(18)),
  reverb:node('space','空间混响','Reverb','调节空间与反射的明暗。并联时可单独输出湿声。','Set space and damping. Use a fully wet branch in parallel.',pct('空间','Room',54),pct('阻尼','Damping',55),wet(18)),
  chorus:node('space','合唱','Chorus','缓慢改变延迟，增加立体声厚度。','Modulate delay to widen the stereo field.',rate(8,0.7),param('深度','Depth',0,15,6,0.1,'ms'),wet(24)),
  flanger:node('space','镶边','Flanger','短延迟与反馈产生扫动的梳状音色。','Sweep a short, regenerating delay.',rate(5,0.4),param('深度','Depth',0,6,2,0.1,'ms'),feedback(32),wet(35)),
  phaser:node('space','移相','Phaser','扫动相位，产生起伏的音色。','Move phase notches through the spectrum.',rate(5,0.5),pct('深度','Depth',55),wet(40)),
  tremolo:node('space','振幅颤音','Tremolo','按固定频率起伏音量。','Pulse the amplitude at a fixed rate.',rate(20,4),pct('深度','Depth',30)),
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
const terminal=kind=>kind==='source'||kind==='output'||kind==='recorder';

// Editor ids such as n1 are reusable cable addresses. A processor instance
// survives an edit or history snapshot only through an explicit edit copy.
// Scene serialization and fresh copies (paste, presets) keep no such link.
const instances=new WeakMap();
let serial=0;
export function processorId(node) {
  if (!node || !Object.hasOwn(catalog,node.kind) || !catalog[node.kind].params.length) return;
  if (!instances.has(node)) instances.set(node,'x'+(++serial).toString(36));
  return instances.get(node);
}
// A group may contain effects without parameters (mono, swap, invert).
// Give those an editor identity without making them eligible for pad cards.
const canvasOnly=new WeakMap();
let canvasSerial=0;
export function canvasId(node) {
  if (!node || !Object.hasOwn(catalog,node.kind) || node.kind==='note') return;
  if (catalog[node.kind].params.length) return processorId(node);
  if (!canvasOnly.has(node)) canvasOnly.set(node,'c'+(++canvasSerial).toString(36));
  return canvasOnly.get(node);
}
function retainProcessors(graph,copy) {
  for (let i=0;i<graph.nodes.length;i++) {
    const original=graph.nodes[i], id=canvasId(original);
    if (id) (canvasOnly.has(original) ? canvasOnly : instances).set(copy.nodes[i],id);
  }
  return copy;
}
export function editGraph(graph) {
  return retainProcessors(graph,structuredClone(graph));
}
export function sameGraph(a,b) {
  // Pasting an identical preset still replaces every processor.
  return JSON.stringify(a)===JSON.stringify(b) &&
    a.nodes.every((node,i)=>processorId(node)===processorId(b.nodes[i]));
}
export function mixSnapshot(mix) {
  const copy=structuredClone(mix);
  if (mix.racks) for (const [id,graph] of Object.entries(mix.racks)) retainProcessors(graph,copy.racks[id]);
  return copy;
}

// A recorder is a post-limiter observation point. It owns no DSP slot,
// filename or transport state. Only a local action can start a take.
export function withRecorder(graph,position) {
  const next=editGraph(graph);
  if (next.nodes.some(n=>n.id==='rec')) return next;
  const output=next.nodes.find(n=>n.id==='out');
  next.nodes.push({id:'rec',kind:'recorder',x:position?.x??Math.min(8192,output.x+300),y:position?.y??output.y});
  next.links.push({from:'out',to:'rec',port:0});
  check(next);
  return next;
}
export function withoutRecorder(graph) {
  const next=editGraph(graph);
  next.nodes=next.nodes.filter(n=>n.id!=='rec');
  next.links=next.links.filter(l=>l.to!=='rec');
  return next;
}

export function createNode(graph,kind,x,y) {
  requireValue(Object.hasOwn(catalog,kind));
  let num=1;
  while (graph.nodes.some(n=>n.id==='n'+num)) num++;
  return {id:'n'+num,kind,x,y,values:catalog[kind].params.map(p=>p.initial),bypass:false,text:''};
}
function check(graph) {
  requireValue(fields(graph,['nodes','links','bypass','guardBypass','feed']) && typeof graph.bypass==='boolean'
    && (!Object.hasOwn(graph,'guardBypass') || graph.guardBypass===true)
    && Array.isArray(graph.nodes) && graph.nodes.length<=31 && Array.isArray(graph.links) && graph.links.length<=34);
  if (Object.hasOwn(graph,'feed')) {
    const f=graph.feed;
    requireValue(fields(f,['scope','from']) && typeof f.scope==='string' && f.scope.length<=64 &&
      typeof f.from==='string' && /^n[1-9]\d{0,5}$/.test(f.from));
  }
  const ids=new Map(), incoming=new Map();
  let notes=0, count=0;
  for (const n of graph.nodes) {
    requireValue(fields(n,['id','kind','x','y','values','bypass','muted','text','color']) && typeof n.id==='string' &&
      !ids.has(n.id) && finite(n.x,-4096,8192) && finite(n.y,-4096,8192) && typeof n.kind==='string');
    if (terminal(n.kind)) {
      requireValue(n.id===({source:'src',output:'out',recorder:'rec'})[n.kind] && fields(n,['id','kind','x','y']));
    } else {
      requireValue(/^n[1-9]\d{0,5}$/.test(n.id) && Object.hasOwn(catalog,n.kind) && typeof n.bypass==='boolean');
      const {params}=catalog[n.kind];
      requireValue(Array.isArray(n.values) && n.values.length===params.length &&
        params.every(({min,max},i)=>finite(n.values[i],min,max)));
      if (n.kind==='note') {
        requireValue(!Object.hasOwn(n,'muted') && ++notes<=12 && typeof n.text==='string' && n.text.length<=640 &&
          !/[\u0000-\u0008\u000b\u000c\u000e-\u001f\u007f\u202a-\u202e\u2066-\u2069]/u.test(n.text)
          && (n.color===undefined || ['amber','mint','rose','blue'].includes(n.color)));
      } else requireValue(++count<=16 && (!Object.hasOwn(n,'muted') || typeof n.muted==='boolean') &&
        (n.text===undefined || n.text==='') && n.color===undefined);
    }
    ids.set(n.id,n);
    incoming.set(n.id,[]);
  }
  requireValue(ids.has('src') && ids.has('out'));
  for (const edge of graph.links) {
    requireValue(fields(edge,['from','to','port']));
    const {from,to,port}=edge;
    requireValue(ids.has(from) && ids.has(to) && from!==to && from!=='rec' && to!=='src' && (from==='out')===(to==='rec') &&
      ids.get(from).kind!=='note' && ids.get(to).kind!=='note' &&
      (port===0 || (port===1 && ids.get(to).kind==='mix')) && !incoming.get(to)[port]);
    incoming.get(to)[port]=from;
  }
  if (ids.has('rec')) requireValue(incoming.get('rec')[0]==='out');
  const audio=graph.nodes.filter(n=>n.kind!=='note');
  const {ordered}=executionOrder(audio,graph.links);
  return {ids,incoming,audio,ordered};
}
export function validateGraph(graph) {
  check(graph);
  return true;
}
export function arrange(graph) {
  const next=editGraph(graph);
  placeColumns(check(next).audio,next.links);
  return next;
}

// Follow cables backwards, including a branch that is currently muted. A
// detached paste or an edit to a note cannot change a legacy dry comparison.
export function onOutputPath(graph,ids) {
  if (!ids.length) return false;
  const upstream=new Set(['out']);
  for (const to of upstream) {
    if (ids.includes(to)) return true;
    for (const link of graph.links) if (link.to===to) upstream.add(link.from);
  }
  return false;
}

export function bypassBlocked(graph) {
  return graph.bypass && compileGraph(graph)[0]?.[0]==='silence';
}

// Output-driven lowering. Skip disconnected islands and notes. Never turn a
// missing input into dry sound. Slot zero is the single gated stereo source.
export function compileGraph(graph,exit='out') {
  const {ids,incoming,ordered}=check(graph);
  // Keep the dry path explicitly saved by older releases, even if their
  // comparison rack is unfinished. New bypasses and node mutes honor cuts.
  requireValue(exit==='out' || (ids.has(exit) && !terminal(ids.get(exit).kind) && ids.get(exit).kind!=='note'));
  if (exit==='out' && graph.bypass && !graph.guardBypass &&
      !onOutputPath(graph,graph.nodes.filter(n=>n.muted).map(n=>n.id))) return [];
  const active=new Set(), signals=new Map([['src',true]]);
  const parents=id=>incoming.get(id);
  for (const id of ordered) {
    if (id==='src') continue;
    const {kind,values,bypass,muted}=ids.get(id);
    // Bypass routes the dry input. Mute closes the entire node, even if bypassed.
    if (muted) { signals.set(id,false); continue; }
    const [a,b]=parents(id);
    let live=signals.get(a);
    if (!bypass && kind==='gain') live=live && values[0]>-60;
    if (!bypass && kind==='mix') live=(live && values[0]>-60) || (signals.get(b) && values[1]>-60);
    signals.set(id,Boolean(live));
  }
  if (!signals.get(exit)) return [['silence',0,0]];
  if (graph.bypass) return [];
  const visit=id=>{
    if (!signals.get(id) || active.has(id)) return;
    active.add(id);
    const [a,b]=parents(id);
    const n=ids.get(id);
    if (n.bypass || n.kind!=='mix' || n.values[0]>-60) visit(a);
    if (n.kind==='mix' && !n.bypass && n.values[1]>-60) visit(b);
  };
  visit(exit);
  const plan=[], slots=new Map([['src',0]]);
  for (const id of ordered) {
    if (!active.has(id) || id==='src' || id==='out') continue;
    const {kind,bypass,values}=ids.get(id);
    const [a,b]=parents(id).map(key=>slots.get(key));
    // Keep the editable node and its history budget. With no wet signal,
    // send the same program as bypass so an empty rack keeps the fast path.
    if (bypass || ((kind==='dualEcho' || kind==='shortIR') && values.at(-1)===0)) slots.set(id,a);
    else {
      const params=kind==='mix' ? [a===undefined?-60:values[0],b===undefined?-60:values[1]] : values;
      slots.set(id,plan.push([kind,a??0,b??0,...params]));
    }
  }
  return plan;
}

// Rack position of every node the compiler actually emits, by node id.
// Mirrors compileGraph's signal, visit and emission rules exactly, so a
// live reading keyed by (rack, node index) can be attributed to the node
// that produced it. Bypassed, muted or disconnected nodes have no entry.
export function rackPositions(graph,exit='out') {
  const {ids,incoming,ordered}=check(graph);
  requireValue(exit==='out' || (ids.has(exit) && !terminal(ids.get(exit).kind) && ids.get(exit).kind!=='note'));
  if (exit==='out' && graph.bypass && !graph.guardBypass &&
      !onOutputPath(graph,graph.nodes.filter(n=>n.muted).map(n=>n.id))) return new Map();
  const active=new Set(), signals=new Map([['src',true]]);
  const parents=id=>incoming.get(id);
  for (const id of ordered) {
    if (id==='src') continue;
    const {kind,values,bypass,muted}=ids.get(id);
    if (muted) { signals.set(id,false); continue; }
    const [a]=parents(id);
    let live=signals.get(a);
    if (!bypass && kind==='gain') live=live && values[0]>-60;
    if (!bypass && kind==='mix') live=(live && values[0]>-60) || (signals.get(parents(id)[1]) && values[1]>-60);
    signals.set(id,Boolean(live));
  }
  if (!signals.get(exit) || graph.bypass) return new Map();
  const visit=id=>{
    if (!signals.get(id) || active.has(id)) return;
    active.add(id);
    const [a,b]=parents(id);
    const n=ids.get(id);
    if (n.bypass || n.kind!=='mix' || n.values[0]>-60) visit(a);
    if (n.kind==='mix' && !n.bypass && n.values[1]>-60) visit(b);
  };
  visit(exit);
  const positions=new Map();
  let index=0;
  for (const id of ordered) {
    if (!active.has(id) || id==='src' || id==='out') continue;
    const {kind,bypass,values}=ids.get(id);
    if (bypass || ((kind==='dualEcho' || kind==='shortIR') && values.at(-1)===0)) continue;
    positions.set(id,index++);
  }
  return positions;
}

// A cable to a second send shares the editable upstream cards. The engine
// evaluates each destination on its own clock, before its own fader. Remap
// slot zero to the tapped output, including both arms of downstream mixes.
const historyNode=kind=>['delay','dualEcho','shortIR','reverb','chorus','flanger'].includes(kind);
function sendPlan(racks,edges,id,exit,visited) {
  requireValue(!visited.has(id) && Object.hasOwn(racks,id));
  visited.add(id);
  const graph=racks[id], local=compileGraph(graph,exit);
  if (!graph.feed) return local;
  const {scope,from}=graph.feed;
  requireValue(edges.has(id) && edges.get(id).sourceNode===edges.get(scope)?.sourceNode);
  const upstream=sendPlan(racks,edges,scope,from,visited);
  if (local[0]?.[0]==='silence' || upstream[0]?.[0]==='silence') return [['silence',0,0]];
  const offset=upstream.length;
  requireValue(offset+local.length<=16);
  return upstream.concat(local.map(([kind,a,b,...params])=>
    [kind,a+offset,kind==='mix'?b+offset:0,...params]));
}

// Local deletion or rebind must never reconnect a dry microphone or follow a
// recycled address. Imported scenes instead go through strict validation.
export function detachMissingFeeds(mix,racks) {
  for (const [id,graph] of Object.entries(racks)) {
    if (!graph.feed) continue;
    const {scope,from}=graph.feed;
    const previous=mix.racks?.[id]?.feed;
    if (previous?.scope!==scope || previous.from!==from) continue;
    const before=mix.racks?.[scope]?.nodes.find(n=>n.id===from);
    const after=racks[scope]?.nodes.find(n=>n.id===from);
    if (after && canvasId(before)===canvasId(after)) continue;
    const cut=editGraph(graph);
    delete cut.feed;
    cut.links=cut.links.filter(l=>l.from!=='src');
    if (cut.bypass) cut.guardBypass=true;
    racks[id]=cut;
  }
  return racks;
}

// Start at the edited inputs. Earlier taps and sibling branches keep their
// signal. Traverse configured wiring even when muted, bypassed or disabled.
// This is a bounded preview on validated racks, independent of the compiler.
export function affectedOutputs(mix,scope,targets) {
  requireValue(mix && typeof mix==='object' && Array.isArray(mix.buses) &&
    Array.isArray(mix.edges) && typeof scope==='string' && Array.isArray(targets));
  const racks=mix.racks;
  const graph=racks?.[scope];
  if (!graph || !Array.isArray(graph.links)) return [];
  const edges=new Map(mix.edges.map(edge=>[edge.id,edge]));
  // Index every feed once: tapped rack -> tapped node -> the sends it feeds.
  const taps=new Map();
  for (const [id,rack] of Object.entries(racks)) {
    const feed=rack?.feed;
    if (!feed || typeof feed.scope!=='string' || typeof feed.from!=='string') continue;
    let byNode=taps.get(feed.scope);
    if (!byNode) taps.set(feed.scope,byNode=new Map());
    const list=byNode.get(feed.from);
    if (list) list.push(id); else byNode.set(feed.from,[id]);
  }
  const reached=new Set(), seen=new Map(), stack=[];
  const visit=(rackId,nodeId)=>{
    let nodes=seen.get(rackId);
    if (!nodes) seen.set(rackId,nodes=new Set());
    if (nodes.has(nodeId)) return;
    nodes.add(nodeId);
    stack.push([rackId,nodeId]);
  };
  for (const target of targets) {
    if (!target || typeof target!=='object') continue;
    // Only a cable present in this rack can be rewired by the preview.
    if (graph.links.some(link=>link.to===target.to && link.port===target.port)) visit(scope,target.to);
  }
  while (stack.length) {
    const [rackId,nodeId]=stack.pop();
    const rack=racks[rackId];
    if (!rack || !Array.isArray(rack.links)) continue;
    if (nodeId==='out') {
      // A send's output is its edge's destination; a bus rack is the bus itself.
      const edge=edges.get(rackId);
      reached.add(edge?edge.destinationNode:rackId);
      continue; // Anything behind out, the recorder tap, adds no destination.
    }
    for (const link of rack.links) if (link.from===nodeId) visit(rackId,link.to);
    const input=edges.get(rackId)?.sourceNode;
    if (input===undefined) continue;
    for (const fedId of taps.get(rackId)?.get(nodeId) ?? []) {
      if (fedId===rackId) continue;
      const fedEdge=edges.get(fedId);
      // Continue only another send of the same input, from its own src on.
      if (fedEdge && fedEdge.sourceNode===input) visit(fedId,'src');
    }
  }
  return mix.buses.map(bus=>bus.id).filter(id=>reached.has(id));
}

export function rackPlan(mix) {
  const racks=mix.racks;
  if (!racks) return [];
  requireValue(typeof racks==='object' && !Array.isArray(racks) && Object.keys(racks).length<=16);
  const plans=[];
  let count=0, delays=0;
  const edges=new Map(mix.edges.map(edge=>[edge.id,edge]));
  let histories=0;
  const possible=new Set([...mix.buses,...mix.edges].map(item=>item.id));
  for (const [id,graph] of Object.entries(racks)) {
    requireValue(possible.has(id));
    const ops=sendPlan(racks,edges,id,'out',new Set());
    histories+=ops.filter(([kind])=>historyNode(kind)).length;
    for (const n of graph.nodes) {
      if (n.kind==='recorder') requireValue(mix.buses.some(bus=>bus.id===id));
      if (!terminal(n.kind) && n.kind!=='note') count++;
      if (historyNode(n.kind)) delays++;
    }
    if (!ops.length) continue;
    const edge=mix.edges.find(item=>item.id===id);
    const input=edge ? mix.inputs.findIndex(item=>item.id===edge.sourceNode) : -1;
    const bus=mix.buses.findIndex(item=>item.id===(edge?edge.destinationNode:id));
    requireValue(bus>=0 && (!edge || input>=0));
    plans.push([input,bus,ops]);
  }
  requireValue(count<=64 && delays<=8 && histories<=8 && plans.reduce((n,row)=>n+row[2].length,0)<=64);
  return plans;
}

// Persist the graph only. Derived gate status is restored after every scene
// load, device assignment or editor commit, independent of signal meters.
export function assignRacks(mix,racks) {
  const plans=rackPlan({...mix,racks});
  if (Object.keys(racks).length) mix.racks=Object.fromEntries(Object.entries(racks).map(([id,g])=>[id,editGraph(g)]));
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
  ['podcast',['播客 · 近讲','Podcast · Close mic'],[['highpass',78],['denoise',-48,9],['eq',260,-2,1.2],['compressor',-18,3,12,150,2,6],['deesser',6100,-32,6],['limiter',-2,90]]],
  ['speech',['会议 · 清晰通话','Conference · Presence'],[['highpass',100],['gate',-48,4,130,220,-24],['eq',3100,2,1.1],['compressor',-20,2.5,15,200,2,4]]],
  ['sixband',['均衡 · 六段','EQ · Six bands'],[['lowshelf',90,0],['eq',240,0,1.2],['eq',620,0,1.1],['eq',1700,0,1],['eq',3800,0,1.3],['highshelf',9000,0]]],
  ['room',['并行 · 房间混响','Parallel · Room'],[['highpass',150],['reverb',65,58,100],['mix',0,-15]]],
  ['echo',['并行 · 回声','Parallel · Echo'],[['lowpass',4800],['delay',315,30,100],['mix',-1,-12]]],
  ['stage',['舞台 · 合唱','Stage · Chorus'],[['chorus',0.7,7,20],['width',116],['reverb',62,43,12],['limiter',-3,135]]],
  ['stream',['节目 · 母线','Program · Bus'],[['lowshelf',105,-1],['highshelf',8200,1],['compressor',-14,2,20,170,1,8],['limiter',-2,110]]],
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
