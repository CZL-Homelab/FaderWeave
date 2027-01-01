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
function structuralSignatures(part) {
  const incoming=new Map(), outgoing=new Map();
  for (const node of part.graph.nodes) { incoming.set(node.id,[]); outgoing.set(node.id,[]); }
  for (const link of part.graph.links) {
    incoming.get(link.to).push({port:link.port,from:link.from});
    outgoing.get(link.from).push({port:link.port,to:link.to});
  }
  let sigs=new Map(part.graph.nodes.map(node=>[node.id,JSON.stringify([
    node.kind,
    incoming.get(node.id).map(e=>e.port).sort(),
    outgoing.get(node.id).map(e=>e.port).sort()
  ])]));
  // Refine by neighbour signatures, directed and port-aware, until stable.
  // Bounded by the node count, as in Weisfeiler-Lehman refinement.
  for (let round=0; round<part.graph.nodes.length; round++) {
    const next=new Map();
    for (const node of part.graph.nodes) {
      next.set(node.id,JSON.stringify([sigs.get(node.id),
        incoming.get(node.id).map(e=>e.port+':'+sigs.get(e.from)).sort(),
        outgoing.get(node.id).map(e=>e.port+':'+sigs.get(e.to)).sort()]));
    }
    if (part.graph.nodes.every(node=>next.get(node.id)===sigs.get(node.id))) break;
    sigs=next;
  }
  return sigs;
}
function matchPart(part,left,right) {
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
  // Stage 2: duplicated kinds need a refined directed, port-aware
  // signature that is unique among the still-unmatched nodes on both sides.
  const leftSig=structuralSignatures(left), rightSig=structuralSignatures(right);
  const group=(sigs,matched)=>{ const m=new Map();
    for (const [id,sig] of sigs) if (!matched.has(id)) {
      if (!m.has(sig)) m.set(sig,[]); m.get(sig).push(id); } return m; };
  const leftGroups=group(leftSig,matchedFrom), rightGroups=group(rightSig,matchedTo);
  for (const [sig,before] of leftGroups) {
    const after=rightGroups.get(sig);
    if (before.length===1 && after?.length===1) claim(before[0],after[0]);
  }
  // Stage 3 (last resort): same local ID and same kind, only when the
  // structural evidence above left both sides unmatched. This covers edits
  // of one capture, whose IDs are stable; it is marked so callers can tell
  // it apart from a structural match, and it never fires for renumbered
  // nodes whose IDs do not coincide.
  for (const node of left.graph.nodes) {
    if (matchedFrom.has(node.id)) continue;
    const other=right.graph.nodes.find(n=>n.id===node.id && n.kind===node.kind);
    if (other && !matchedTo.has(other.id)) claim(node.id,other.id,'id');
  }
  matches.sort((x,y)=>idOrder(x.before,y.before) || idOrder(x.after,y.after));
  // Ambiguity is only claimed when the same refined signature survives on
  // both sides with candidates left over; a lone unmatched node is an
  // addition or removal, not a correspondence we failed to guess.
  const ambiguous=[];
  for (const [sig,before] of leftGroups) {
    const after=rightGroups.get(sig);
    if (!after) continue;
    const restBefore=before.filter(id=>!matchedFrom.has(id));
    const restAfter=after.filter(id=>!matchedTo.has(id));
    if (restBefore.length && restAfter.length)
      ambiguous.push({kind:left.graph.nodes.find(node=>node.id===restBefore[0])?.kind,
        before:restBefore.sort(idOrder),after:restAfter.sort(idOrder)});
  }
  ambiguous.sort((x,y)=>idOrder(x.before[0],y.before[0]));
  return {from,to,matches,matchedFrom,matchedTo,ambiguous,
    ambiguousFrom:new Set(ambiguous.flatMap(e=>e.before)),
    ambiguousTo:new Set(ambiguous.flatMap(e=>e.after))};
}
function comparePartStructural(part,left,right,fields,wires,matchesOut,ambiguousOut) {
  if (!left || !right) {
    if (left) for (const id of [...left.graph.nodes.map(n=>n.id)].sort(idOrder))
      fields.push({part,field:'node',before:byId(left).get(id)?.kind,after:undefined,id});
    if (right) for (const id of [...right.graph.nodes.map(n=>n.id)].sort(idOrder))
      fields.push({part,field:'node',before:undefined,after:byId(right).get(id)?.kind,id});
    if (left) for (const link of left.graph.links) wires.push({part,change:'removed',...link});
    if (right) for (const link of right.graph.links) wires.push({part,change:'added',...link});
    return;
  }
  const {from,to,matches,matchedFrom,matchedTo,ambiguous,ambiguousFrom,ambiguousTo}=matchPart(part,left,right);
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
export function compareRevisionsStructural(current,candidate) {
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
    comparePartStructural(part,left,right,fields,wires,matches,ambiguous);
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
