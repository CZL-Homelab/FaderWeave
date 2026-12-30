// SPDX-License-Identifier: AGPL-3.0-only
import { cleanName } from './studio.mjs';

export const snapshotLimit = 16;
const validGain = gain=>Number.isFinite(gain) && gain>=-60 && gain<=12;
const persistent = row=>row.targets.every(id=>/^(?:m:player|[ilo]:[a-f0-9]{64})$/.test(id));
export const temporary = snapshot=>snapshot.rows.some(row=>!persistent(row));

// A snapshot contains only gains and the identities of their endpoints. A
// send binds both ends. Synthetic and app tokens are scoped to this run.
export function levelTargets(mix,state) {
  const result = new Map();
  for (const [index,item] of [...mix.inputs,...mix.buses].entries()) {
    let token=item.target;
    // A send needs both endpoints to be stable. Exclude a changing strip
    // before comparing targets so a late recall cannot follow a replacement.
    if (!token || item.id===state.switching || state.unavailable?.has(item.id)) continue;
    if (mix.probe) token='test/'+state.run+'/'+item.id;
    else if (token.startsWith('a:')) {
      const app=state.apps?.[index];
      if (state.phase!=='running' || !app || app.waiting) continue;
      token='app/'+state.run+'/'+index+'/'+app.review;
    }
    result.set(item.id,{item,targets:[token],parts:[item]});
  }
  for (const item of mix.edges) {
    const from=result.get(item.sourceNode), to=result.get(item.destinationNode);
    if (!item.enabled || !from || !to) continue;
    result.set(item.id,{item,targets:[...from.targets,...to.targets],parts:[from.item,to.item]});
  }
  return result;
}

export function captureLevels(mix,state,title,ids) {
  const targets=levelTargets(mix,state);
  const rows=[];
  for (const id of new Set(ids)) {
    const ref=targets.get(id);
    if (!ref || !validGain(ref.item.gain)) return null;
    rows.push({id,targets:ref.targets,gain:ref.item.gain});
  }
  return rows.length && cleanName(title) ? {title:cleanName(title),rows} : null;
}

export function readLevels(text) {
  if (!text || text.length>400000) return [];
  try {
    const list=JSON.parse(text);
    if (!Array.isArray(list) || list.length>snapshotLimit) return [];
    return list.flatMap(({title,rows})=>{
      if (typeof title!=='string' || !title || title!==cleanName(title) || !Array.isArray(rows) ||
          !rows.length || rows.length>80 || new Set(rows.map(r=>r.id)).size!==rows.length) return [];
      for (const row of rows) {
        const {id,targets,gain}=row;
        if (typeof id!=='string' || !/^(in[1-8](:[AB][1-8])?|bus\.[AB][1-8])$/.test(id) ||
            !Array.isArray(targets) || targets.length!==(id.includes(':')?2:1) ||
            !targets.every(value=>typeof value==='string') || !persistent(row) || !validGain(gain)) return [];
      }
      return [{title,rows:rows.map(({id,targets,gain})=>({id,targets,gain}))}];
    });
  } catch { return []; }
}

export function compareLevels(mix,state,rows) {
  const live=levelTargets(mix,state);
  return rows.map(({id,targets,gain})=>{
    const ref=live.get(id);
    const valid=ref && targets.length===ref.targets.length && targets.every((target,i)=>target===ref.targets[i]);
    return {id,targets,gain,before:valid ? ref.item.gain : null,parts:valid ? ref.parts : []};
  });
}

// Check the entire selection before changing any fader. The reverse patch
// can only undo gains still at the values this patch wrote.
export function putLevels(mix,state,selection) {
  if (!selection.length || new Set(selection.map(row=>row.id)).size!==selection.length) return null;
  const live=levelTargets(mix,state);
  const undo=[];
  for (const {id,targets,gain,before} of selection) {
    const ref=live.get(id);
    if (!ref || !validGain(gain) || !validGain(before) || ref.item.gain!==before ||
        targets.length!==ref.targets.length || targets.some((v,i)=>v!==ref.targets[i])) return null;
    if (gain!==before) undo.push({id,targets,gain:before,before:gain});
  }
  for (const {id,gain} of selection) live.get(id).item.gain=gain;
  return undo;
}
