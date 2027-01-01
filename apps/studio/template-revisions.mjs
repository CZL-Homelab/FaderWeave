// SPDX-License-Identifier: AGPL-3.0-only
import { validateTemplate } from './canvas-templates.mjs';
import { validSizePair } from './canvas-sizing.mjs';
import { cleanStyle } from './canvas-style.mjs';

const guard=ok=>{ if (!ok) throw Error('Invalid group'); };
const fields=(obj,allowed)=>obj && typeof obj==='object' && !Array.isArray(obj) &&
  Object.keys(obj).every(k=>allowed.includes(k));
const coordinate=n=>Number.isFinite(n) && n>=0 && n<=100000;

// Parts encode independent racks without storing which send, device or bus
// they came from. A new destination is chosen explicitly for each part.
export function validateGroup(data) {
  guard(fields(data,['version','name','parts','style']) && data.version===1 &&
    Array.isArray(data.parts) && data.parts.length>0 && data.parts.length<=16);
  const {name}=data;
  const parts=data.parts.map(part=>{
    guard(fields(part,['graph','x','y','styles','sizes']) && coordinate(part.x) && coordinate(part.y));
    const {graph}=validateTemplate({version:1,name,graph:part.graph});
    guard(Array.isArray(part.styles) && part.styles.length===graph.nodes.length);
    const value={graph,x:part.x,y:part.y,styles:part.styles.map(cleanStyle)};
    if (Object.hasOwn(part,'sizes')) {
      guard(Array.isArray(part.sizes) && part.sizes.length===graph.nodes.length &&
        part.sizes.every(s=>s===null || validSizePair(s)));
      value.sizes=part.sizes.map(s=>s && s.slice());
    }
    return value;
  });
  return {version:1,name,parts,style:cleanStyle(data.style)};
}

// Local IDs restart in every section. Sizes and styles follow the node array
// on their own side, even if the two revisions store it in different orders.
function byId(part) {
  return new Map(part?.graph.nodes.map((node,i)=>[node.id,{
    ...node,style:part.styles[i],size:part.sizes?.[i] ?? null
  }]));
}

function byWire(part) {
  return new Map(part?.graph.links.map(link=>[link.from+'>'+link.to+'@'+link.port,link]));
}

// Only compare decoded copies. V1 carries neither rack IDs nor revision
// ancestry. Names label the two snapshots and never identify a node.
export function compareRevisions(current,candidate) {
  const a=validateGroup(current),b=validateGroup(candidate);
  const fields=[],wires=[];
  function compare(part,field,before,after,node) {
    // Values are primitives, numeric arrays or canonical cleanStyle records.
    if (JSON.stringify(before)!==JSON.stringify(after))
      fields.push({part,field,before,after,...node});
  }
  compare(0,'style',a.style,b.style);
  for (let part=1;part<=Math.max(a.parts.length,b.parts.length);part++) {
    const left=a.parts[part-1],right=b.parts[part-1];
    if (!left || !right) compare(part,'section',!!left,!!right);
    else for (const field of ['x','y']) compare(part,field,left[field],right[field]);

    const from=byId(left),to=byId(right);
    const ids=new Set([...from.keys(),...to.keys()]);
    for (const id of [...ids].sort((x,y)=>Number(x.slice(1))-Number(y.slice(1)))) {
      const old=from.get(id),next=to.get(id);
      if (!old || !next) compare(part,'node',old?.kind,next?.kind,{id});
      else if (old.kind!==next.kind) {
        // A replacement cannot safely pair the two processors' parameter lists.
        compare(part,'kind',old.kind,next.kind,{id});
      } else {
        const keys=new Set([...Object.keys(old),...Object.keys(next)]);
        for (const field of [...keys].sort())
          compare(part,field,old[field],next[field],{id,kind:old.kind});
      }
    }

    const previous=byWire(left),proposed=byWire(right);
    for (const [source,other,change] of [[previous,proposed,'removed'],[proposed,previous,'added']]) {
      for (const key of [...source.keys()].sort()) {
        if (!other.has(key)) wires.push({part,change,...source.get(key)});
      }
    }
  }
  return {fields,wires};
}


// Conservative structural matching. Local IDs restart in every capture, so
// a renumbered revision must not be compared by ID alone. A pair is claimed
// only when kind plus directed, port-aware topology (including the mix
// node's two input paths) refines to a signature unique on both sides.
// Names and coordinates are never evidence of identity. Anything left with
// more than one candidate on either side is reported as ambiguous instead
// of being guessed. Sections still pair by position: V1 has no section ID.
const idOrder=(x,y)=>{
  const a=/^n(\d+)$/.exec(x), b=/^n(\d+)$/.exec(y);
  if (a && b && a[1]!==b[1]) return Number(a[1])-Number(b[1]);
  return x<y?-1:x>y?1:0;
};
function enrichPart(part) {
  return new Map(part?.graph.nodes.map((node,i)=>[node.id,{
    ...node,style:part.styles[i],size:part.sizes?.[i] ?? null
  }]));
}
function diffPair(part,before,after,identity,fields) {
  // Identity is reported via id/matchedId; a renumbering is not a change.
  const keys=[...new Set([...Object.keys(before),...Object.keys(after)])].filter(k=>k!=='id');
  for (const field of [...keys].sort())
    if (JSON.stringify(before[field])!==JSON.stringify(after[field]))
      fields.push({part,field,before:before[field],after:after[field],...identity});
}
// Joint colour refinement over BOTH sides with one shared dictionary.
// Initial colours come from kind plus the incoming/outgoing port sets.
// Each round maps (old colour, directed port-aware neighbour colours) to a
// fresh small integer through the same dictionary for both sides, so an
// extra node on one side can never shift the other's colours. Colours are
// integers, never nested strings, so memory stays O(V+E) per round and the
// loop is capped at the total node count, stopping when the partition
// (the grouping by colour) stops changing.
function refineColors(left,right) {
  const build=part=>{
    const incoming=new Map(), outgoing=new Map();
    for (const node of part.graph.nodes) { incoming.set(node.id,[]); outgoing.set(node.id,[]); }
    for (const link of part.graph.links) {
      incoming.get(link.to).push({port:link.port,from:link.from});
      outgoing.get(link.from).push({port:link.port,to:link.to});
    }
    return {incoming,outgoing};
  };
  const sides=[{part:left,adj:build(left),prefix:'L:'},
    {part:right,adj:build(right),prefix:'R:'}];
  // Initial colours use port *presence*, not fan-out counts: losing one
  // parallel branch must not recolour the whole graph. Multiplicity is
  // captured by the neighbour tuples in later rounds.
  const portSet=edges=>[...new Set(edges.map(e=>e.port))].sort((a,b)=>a-b);
  const initialKey=(si,node)=>JSON.stringify([node.kind,
    portSet(sides[si].adj.incoming.get(node.id)),
    portSet(sides[si].adj.outgoing.get(node.id))]);
  // Neighbour tuples are sets, not multisets: an extra identical branch
  // on one side must not recolour every node upstream of it.
  const neighbourSet=(edges,colourOf)=>[...new Set(
    edges.map(e=>e.port+':'+colourOf(e)) )].sort().map(k=>k.split(':').map(Number));
  const refinedKey=(si,node,old)=>JSON.stringify([old[si].get(node.id),
    neighbourSet(sides[si].adj.incoming.get(node.id),e=>old[si].get(e.from)),
    neighbourSet(sides[si].adj.outgoing.get(node.id),e=>old[si].get(e.to))]);
  function assign(keyFn) {
    const dictionary=new Map();
    return sides.map(({part},si)=>{
      const map=new Map();
      for (const node of part.graph.nodes) {
        const key=keyFn(si,node);
        if (!dictionary.has(key)) dictionary.set(key,dictionary.size);
        map.set(node.id,dictionary.get(key));
      }
      return map;
    });
  }
  const partitionOf=colours=>{
    const groups=new Map();
    sides.forEach(({prefix},si)=>{
      for (const [id,colour] of colours[si]) {
        if (!groups.has(colour)) groups.set(colour,[]);
        groups.get(colour).push(prefix+id);
      }
    });
    return JSON.stringify([...groups.values()].map(m=>m.sort())
      .sort((a,b)=>a[0]<b[0]?-1:1));
  };
  let colours=assign((si,node)=>initialKey(si,node));
  let previous=partitionOf(colours);
  const maxRounds=left.graph.nodes.length+right.graph.nodes.length;
  for (let round=1; round<=maxRounds; round++) {
    const next=assign((si,node)=>refinedKey(si,node,colours));
    const partition=partitionOf(next);
    colours=next;
    if (partition===previous) break;
    previous=partition;
  }
  return {left:colours[0],right:colours[1]};
}
function matchPart(part,left,right,{assumeSameCapture=false}={}) {
  const from=byId(left), to=byId(right);
  const matches=[], matchedFrom=new Set(), matchedTo=new Set();
  const claim=(before,after,by)=>{
    matches.push(by?{before,after,by}:{before,after});
    matchedFrom.add(before); matchedTo.add(after);
  };
  // Stage 1: a kind occurring exactly once on each side is intrinsic
  // evidence on its own; topology differences then read as wire or
  // parameter changes, not as lost identity.
  const kindsOf=side=>{ const m=new Map();
    for (const node of side.graph.nodes) m.set(node.kind,(m.get(node.kind)??0)+1); return m; };
  const leftKinds=kindsOf(left), rightKinds=kindsOf(right);
  for (const node of left.graph.nodes)
    if (leftKinds.get(node.kind)===1 && rightKinds.get(node.kind)===1)
      claim(node.id, right.graph.nodes.find(n=>n.kind===node.kind).id);
  // Stage 2: duplicated kinds match only when the jointly refined colour
  // is unique among the still-unmatched nodes on both sides.
  const {left:leftColour,right:rightColour}=refineColors(left,right);
  const group=(colours,matched)=>{ const m=new Map();
    for (const [id,colour] of colours) if (!matched.has(id)) {
      if (!m.has(colour)) m.set(colour,[]); m.get(colour).push(id); } return m; };
  const leftGroups=group(leftColour,matchedFrom), rightGroups=group(rightColour,matchedTo);
  for (const [colour,before] of leftGroups) {
    const after=rightGroups.get(colour);
    if (before.length===1 && after?.length===1) claim(before[0],after[0]);
  }
  // Stage 3 is opt-in only: V1 records no ancestry, so a reused local ID
  // plus kind is not evidence by default. Callers that explicitly assume
  // both snapshots came from one capture may claim same-ID pairs here.
  if (assumeSameCapture) for (const node of left.graph.nodes) {
    if (matchedFrom.has(node.id)) continue;
    const other=right.graph.nodes.find(n=>n.id===node.id && n.kind===node.kind);
    if (other && !matchedTo.has(other.id)) claim(node.id,other.id,'id');
  }
  matches.sort((x,y)=>idOrder(x.before,y.before) || idOrder(x.after,y.after));
  // Unmatched nodes of a kind that survives on both sides are ambiguous:
  // the topology changed or duplicates are indistinguishable, and neither
  // addition nor removal may be guessed. A kind left on one side only is
  // a genuine addition or removal.
  const ambiguous=[];
  for (const kind of [...new Set([...leftKinds.keys(),...rightKinds.keys()])].sort()) {
    const before=[...from.keys()].filter(id=>!matchedFrom.has(id) && from.get(id).kind===kind).sort(idOrder);
    const after=[...to.keys()].filter(id=>!matchedTo.has(id) && to.get(id).kind===kind).sort(idOrder);
    if (before.length && after.length) ambiguous.push({kind,before,after});
  }
  ambiguous.sort((x,y)=>idOrder(x.before[0],y.before[0]));
  return {from,to,matches,matchedFrom,matchedTo,ambiguous,
    ambiguousFrom:new Set(ambiguous.flatMap(e=>e.before)),
    ambiguousTo:new Set(ambiguous.flatMap(e=>e.after))};
}
function comparePartStructural(part,left,right,fields,wires,matchesOut,ambiguousOut,options) {
  if (!left || !right) {
    if (left) for (const id of [...left.graph.nodes.map(n=>n.id)].sort(idOrder))
      fields.push({part,field:'node',before:byId(left).get(id)?.kind,after:undefined,id});
    if (right) for (const id of [...right.graph.nodes.map(n=>n.id)].sort(idOrder))
      fields.push({part,field:'node',before:undefined,after:byId(right).get(id)?.kind,id});
    if (left) for (const link of left.graph.links) wires.push({part,change:'removed',...link});
    if (right) for (const link of right.graph.links) wires.push({part,change:'added',...link});
    return;
  }
  const {from,to,matches,matchedFrom,matchedTo,ambiguous,ambiguousFrom,ambiguousTo}=matchPart(part,left,right,options);
  for (const match of matches) {
    const {before,after}=match;
    matchesOut.push({part,before,after,kind:from.get(before).kind,...(match.by?{by:match.by}:{})});
    diffPair(part,from.get(before),to.get(after),{id:before,matchedId:after,kind:from.get(before).kind},fields);
  }
  // Same local ID with a different kind is a replacement, not a match.
  // Otherwise leftovers are removals/additions unless a shared signature
  // already flagged them ambiguous below.
  const removed=[...from.keys()].filter(id=>!matchedFrom.has(id)).sort(idOrder);
  const added=[...to.keys()].filter(id=>!matchedTo.has(id)).sort(idOrder);
  for (const id of [...new Set([...removed,...added])].sort(idOrder)) {
    // Ambiguous leftovers are reported once, as uncertainty, below.
    if (ambiguousFrom.has(id) || ambiguousTo.has(id)) continue;
    const old=from.get(id), next=to.get(id);
    if (old && next && old.kind!==next.kind)
      fields.push({part,field:'kind',before:old.kind,after:next.kind,id});
    else if (old) fields.push({part,field:'node',before:old.kind,after:undefined,id});
    else fields.push({part,field:'node',before:undefined,after:next.kind,id});
  }
  for (const entry of ambiguous) ambiguousOut.push({part,...entry});
  // Wires are compared in matched-identity space, so a pure renumbering
  // produces no wire change while a real port or endpoint change does.
  const matchedKey=new Map();
  for (const {before,after} of matches) {
    matchedKey.set('b:'+before,before);
    matchedKey.set('a:'+after,before);
  }
  const resolve=(side,id)=>'m:'+(matchedKey.get(side+':'+id) ?? 'u:'+side+':'+id);
  const canonical=(side,link)=>resolve(side,link.from)+'>'+resolve(side,link.to)+'@'+link.port;
  // Wires touching an ambiguous node cannot be attributed either; the
  // ambiguous entry is the whole report for those nodes.
  const previous=new Map(left.graph.links
    .filter(link=>!ambiguousFrom.has(link.from) && !ambiguousFrom.has(link.to))
    .map(link=>[canonical('b',link),link]));
  const proposed=new Map(right.graph.links
    .filter(link=>!ambiguousTo.has(link.from) && !ambiguousTo.has(link.to))
    .map(link=>[canonical('a',link),link]));
  for (const [source,other,change] of [[previous,proposed,'removed'],[proposed,previous,'added']])
    for (const key of [...source.keys()].sort())
      if (!other.has(key)) wires.push({part,change,...source.get(key)});
}
export function compareRevisionsStructural(current,candidate,options) {
  guard(options===undefined || (options && typeof options==='object' && !Array.isArray(options) &&
    Object.keys(options).every(k=>k==='assumeSameCapture') &&
    (!Object.hasOwn(options,'assumeSameCapture') || typeof options.assumeSameCapture==='boolean')));
  const a=validateGroup(current),b=validateGroup(candidate);
  const fields=[],wires=[],matches=[],ambiguous=[];
  const frame=(before,after)=>{
    if (JSON.stringify(before)!==JSON.stringify(after))
      fields.push({part:0,field:'style',before,after});
  };
  frame(a.style,b.style);
  for (let part=1;part<=Math.max(a.parts.length,b.parts.length);part++) {
    const left=a.parts[part-1],right=b.parts[part-1];
    if (left && right) {
      for (const field of ['x','y'])
        if (JSON.stringify(left[field])!==JSON.stringify(right[field]))
          fields.push({part,field,before:left[field],after:right[field]});
    } else if (left || right) {
      fields.push({part,field:'section',before:!!left,after:!!right});
    }
    comparePartStructural(part,left,right,fields,wires,matches,ambiguous,options);
  }
  return {fields,wires,matches,ambiguous};
}

// Filter only the result of a complete comparison. Part zero is the frame,
// so an unrestricted view must have its own value. Keep note text visible.
const layoutFields=new Set(['x','y','style','color','size']);
export function filterRevision(diff,part=null,hideLayout=false) {
  guard(part===null || (Number.isInteger(part) && part>=0 && part<=16));
  guard(typeof hideLayout==='boolean');
  const matches=row=>part===null || row.part===part;
  const result={
    fields:diff.fields.filter(row=>matches(row) && !(hideLayout && layoutFields.has(row.field))),
    wires:diff.wires.filter(matches)
  };
  if (Array.isArray(diff.matches)) result.matches=diff.matches.filter(matches);
  if (Array.isArray(diff.ambiguous)) result.ambiguous=diff.ambiguous.filter(matches);
  return result;
}
