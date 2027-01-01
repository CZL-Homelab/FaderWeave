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

// Filter only the result of a complete comparison. Part zero is the frame,
// so an unrestricted view must have its own value. Keep note text visible.
const layoutFields=new Set(['x','y','style','color','size']);
export function filterRevision(diff,part=null,hideLayout=false) {
  guard(part===null || (Number.isInteger(part) && part>=0 && part<=16));
  guard(typeof hideLayout==='boolean');
  const matches=row=>part===null || row.part===part;
  return {
    fields:diff.fields.filter(row=>matches(row) && !(hideLayout && layoutFields.has(row.field))),
    wires:diff.wires.filter(matches)
  };
}
