// SPDX-License-Identifier: AGPL-3.0-only
// Offline dependency analysis for the five Interview probes. A bit represents
// one synthetic input. No samples, effect history or device handles enter here.
import { listenerPolicy, listenerVoices } from '../../apps/studio/interview.mjs';
import { trace } from '../../packages/routes/mix.mjs';

const reject = () => { throw Error('Invalid listener path'); };
const kinds = new Map([['sum',2],['delay',1],['shared',1],['duck',1],['meter',1]]);

export function listenerPaths(mix, listener, nodes, output) {
  const policy=listenerPolicy(mix,listener);
  if (!policy || !Array.isArray(nodes) || nodes.length>16) reject();
  const bounded=row=>Number.isFinite(row.gain) && row.gain>=-60 && row.gain<=12 &&
    (row.rackClosed===undefined || typeof row.rackClosed==='boolean');
  if (mix.edges.some(e=>!bounded(e) || typeof e.enabled!=='boolean') ||
      [...mix.inputs,...mix.buses].some(c=>!bounded(c) || c.local!==true || typeof c.mute!=='boolean') ||
      mix.inputs.some(c=>typeof c.solo!=='boolean')) reject();
  const incoming=trace(mix).filter(path=>path.bus===policy.bus);
  const voices=listenerVoices(mix,listener,mix.inputs.map(input=>[input.gain,input.gain]));
  const paths=new Map(incoming.map(({input,open},i)=>{
    const allowed=open && !(policy.excluded & (1<<i));
    return [input.id,{audio:allowed ? 1<<i : 0, triggers:0, blocked:!allowed}];
  }));
  const graph=new Map();
  for (const node of nodes) {
    if (!node || typeof node.id!=='string' || !/^n([1-9]|1[0-6])$/.test(node.id) ||
        graph.has(node.id) || !kinds.has(node.kind) || !Array.isArray(node.inputs) ||
        node.inputs.length!==kinds.get(node.kind) ||
        Object.keys(node).some(k=>!['id','kind','inputs','key'].includes(k)) ||
        (node.kind==='duck')!==Object.hasOwn(node,'key')) reject();
    graph.set(node.id,node);
  }

  const pending=new Set(), closed=[];
  function read(id) {
    if (graph.get(id)?.kind==='meter') reject(); // terminal only
    return visit(id);
  }
  function visit(id) {
    if (paths.has(id)) return paths.get(id);
    const node=graph.get(id);
    if (!node || pending.has(id)) reject();
    pending.add(id);
    let audio=0, triggers=0, blocked=false;
    for (const source of node.inputs) {
      const path=read(source);
      audio|=path.audio;
      triggers|=path.triggers;
      blocked ||= path.blocked;
    }
    if (node.kind==='duck') {
      const key=read(node.key);
      // A key is a dependency, never a summand. An inactive target
      // cannot retain a detector, even if the voice is still present.
      if (audio) triggers|=key.audio & voices;
      blocked ||= key.blocked;
    }
    // A private branch can be rebuilt from allowed sources. A premixed
    // return cannot be separated, including its delay or detector history.
    if (node.kind==='shared' && blocked) {
      audio=triggers=0;
      closed.push(id);
    }
    pending.delete(id);
    const result={audio,triggers,blocked};
    paths.set(id,result);
    return result;
  }
  for (const id of graph.keys()) visit(id); // reject disconnected cycles too
  const {audio,triggers}=read(output);
  return {audio,triggers,closed};
}
