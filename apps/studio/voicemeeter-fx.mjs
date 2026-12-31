// SPDX-License-Identifier: AGPL-3.0-only
import { arrange, assignRacks, catalog, createNode, emptyGraph, mixSnapshot } from '../../packages/routes/workflow.mjs';

// Only known numeric controls cross the preset boundary. No XML strings, device
// names, commands, or original identifiers go into a graph or a review note.
function check(ok) { if (!ok) throw Error('Invalid effect setting'); }
const clamp=(n,min,max)=>Math.max(min,Math.min(max,n));
const fmt=n=>Number(n.toFixed(4));
const amount=['sendR','postR','sendD','postD','sendFx1','postFx1','sendFx2','postFx2'];
const panel=['ColorPanelx','ColorPanely','ModPanelx','ModPanely','Panel3Dx','Panel3Dy',
  'paneltype','audibility_g','audibility_c','denoiser_g','dn_bypass','dn_learn','EQGain1','EQGain2','EQGain3'];
const returns=['retR','retD','retFx1','retFx2'];
const allowed={
  Strip:[...amount,...panel,'dblimit','EQon','karaoke'],
  StripComp:['gainin','attack','release','knee','comprate','threshold','automakeup','gainout'],
  StripGate:['thresin','damping','bpsidechain','attack','hold','release'],
  StripPitch:['pitchon','drywet','pitchvalue','formantlo','formantmed','formanthigh'],
  Bus:[...returns,'EQon','cross']
};
const flags=new Set(['postR','postD','postFx1','postFx2','EQon','dn_bypass','dn_learn','pitchon',
  'automakeup','freverb','fdelay','fdelayIsC5','mute','tapon']);
const knobs=new Set(['audibility_g','audibility_c','denoiser_g','sendR','sendD','sendFx1','sendFx2',...returns]);
const field=(row,key,number)=> {
  const n=number(row,key);
  if (flags.has(key)) check(n===0 || n===1);
  if (knobs.has(key)) check(n>=0 && n<=10);
  return n;
};
function collect(block,mix,{one,number}) {
  const inputs=mix.inputs.map(()=>({})), buses=mix.buses.map(()=>({}));
  for (const row of block.children) {
    if (!Object.hasOwn(allowed,row.tag)) continue;
    const keys=allowed[row.tag].filter(k=>row.attrs.has(k));
    if (!keys.length) continue;
    const k=number(row,'index');
    const item=(row.tag==='Bus'?buses:inputs)[k-1];
    check(Number.isInteger(k) && item);
    const group=item[row.tag]??={};
    for (const key of keys) {
      check(!Object.hasOwn(group,key));
      group[key]=field(row,key,number);
    }
  }
  // The active bank is separate from saved A/B memories. Read each cell
  // once. Channel 1 may stand for both sides only if channel 2 agrees.
  for (const [list,key,tag] of [[inputs,'VoiceMeeterStripEQ','Strip'],[buses,'VoiceMeeterBUSEQ','Bus']]) {
    for (const row of one(block,key)?.children??[]) {
      if (row.tag!==tag || !row.attrs.has('channel')) continue;
      const k=number(row,'index'), channel=number(row,'channel');
      check(Number.isInteger(k) && list[k-1] && Number.isInteger(channel) && channel>=1 && channel<=8);
      const target=list[k-1];
      const side=(target.eq??=[])[channel-1]??=[];
      if (!row.attrs.has('cell')) {
        if (number(row,'trim',0) || number(row,'delay',0)) target.offset=true;
        continue;
      }
      const i=number(row,'cell')-1;
      check(Number.isInteger(i) && i>=0 && i<6 && !side[i]);
      side[i]=[field(row,'EQon',number),number(row,'EQtype'),number(row,'freq'),number(row,'dblevel'),number(row,'Q')];
    }
  }
  const fx=one(block,'FXSection');
  const read=(node,keys)=>Object.fromEntries(keys.filter(k=>node?.attrs.has(k)).map(k=>[k,field(node,k,number)]));
  const verb=fx && one(fx,'VoiceMeeterReverb'), echo=fx && one(fx,'VoiceMeeterDelay');
  const general=verb && one(verb,'ReverbGeneral'), room=verb && one(verb,'ReverbParam');
  const delay=echo && one(echo,'MultiTapGeneral'), timing=echo && one(echo,'MultiTapDelay');
  const taps=echo?.children.filter(x=>x.tag==='MultiTapParam' && field(x,'tapon',number))??[];
  return {inputs,buses,fx:{
    ...read(fx,['freverb','fdelay','fdelayIsC5']),
    reverb:{...read(general,['mute','nuPreset','wet']),...read(room,['predelay','decay','EarlyRefAmount'])},
    echo:{...read(delay,['mute','wet']),...read(timing,['feedback','timeratio']),...read(taps[0],['delay','gain']),taps:taps.length}
  }};
}

function chain() {
  const graph=emptyGraph(), reasons=new Set(), notes=[];
  graph.links=[];
  let last='src', count=0, histories=0;
  function add(kind,values,off=false,branch) {
    const n=createNode(graph,kind,0,0);
    n.bypass=off;
    n.values=catalog[kind].params.map(({min,max},i)=>{
      const value=values[i];
      check(Number.isFinite(value));
      if (value<min || value>max) reasons.add('clipped');
      return clamp(value,min,max);
    });
    graph.nodes.push(n);
    graph.links.push({from:branch??last,to:n.id,port:0});
    if (branch) graph.links.push({from:last,to:n.id,port:1});
    last=n.id;
    count++;
    if (['reverb','delay','chorus'].includes(kind)) histories++;
  }
  function finish() {
    if (!count) return {};
    if (count>16) return {overflow:true};
    graph.links.push({from:last,to:'out',port:0});
    const result=arrange(graph);
    // Keep the original numbers local. Notes never emit DSP instructions.
    const groups=[];
    for (const part of notes) {
      check(part.length<=640);
      if (groups.length && groups.at(-1).length+part.length<170) groups[groups.length-1]+='\n'+part;
      else groups.push(part);
    }
    if (groups.length>12) return {overflow:true};
    for (const [i,part] of groups.entries()) {
      const note=createNode(result,'note',40+i*280,-38);
      note.color='mint';
      note.text=part;
      result.nodes.push(note);
    }
    return {graph:result,count,histories};
  }
  function parallel(kind,params,send,ret,on) {
    const dry=last;
    if (on && ret>0) {
      add(kind,[...params,100]);
      add('mix',[0,fmt(20*Math.log10(Math.max(0.001,send*ret/100)))],false,dry);
    } else {
      add(kind,[...params,fmt(send*10)],true);
      reasons.add('noReturn');
    }
  }
  return {add,parallel,finish,reasons,notes};
}

function equalize(chain,item,control) {
  const {add,notes,reasons}=chain;
  if (item.offset) reasons.add('offset');
  if (!item.eq) return;
  const [left=[],right,...surround]=item.eq;
  const changed=row=>row?.some(cell=>cell && (cell[1] || cell[3]));
  if (surround.some(changed)) reasons.add('channels');
  if (!changed(left) && !changed(right)) return;
  const describe=cells=>cells.map(c=>c?.join('/')).join(' ');
  notes.push('EQ '+(control.EQon?'ON':'OFF')+' · 1 '+describe(left)+(right?' · 2 '+describe(right):''));
  if (right && JSON.stringify(left)!==JSON.stringify(right)) {
    reasons.add('channels');
    return;
  }
  for (const cell of left) {
    if (!cell) continue;
    const [enabled,type,hz,db,q]=cell;
    if (type!==0) { reasons.add('shape'); continue; }
    if (db!==0) add('eq',[hz,db,q],!enabled || !control.EQon);
  }
}

function inputEffects(chain,item) {
  const {add,reasons,notes}=chain;
  const {Strip:s={},StripGate:g,StripComp:c,StripPitch:p}=item;
  const detail=Object.hasOwn(s,'denoiser_g') || Object.hasOwn(s,'ColorPanelx') || Object.hasOwn(s,'ColorPanely') ||
    (c && s.audibility_c>0);
  const moved=[];
  if (s.ColorPanelx!==undefined || s.ColorPanely!==undefined) {
    const x=s.ColorPanelx??0, y=s.ColorPanely??0;
    add('voiceColor',[x,y],!x && !y);
    notes.push('Color XY '+x+' / '+y+' · Panel '+(s.paneltype??0));
  }
  if (s.Panel3Dx || s.Panel3Dy) {
    if (s.Panel3Dx) add('pan',[fmt(200*s.Panel3Dx)]);
    notes.push('3D '+(s.Panel3Dx??0)+' / '+(s.Panel3Dy??0));
    reasons.add('surround');
  }
  if (s.ModPanelx || s.ModPanely) {
    const {ModPanelx:x=0,ModPanely:y=0}=s;
    add('chorus',[fmt(0.1+3*(x+0.5)),fmt(10*y),fmt(45*y)],y<=0);
    notes.push('Mod XY '+x+' / '+y);
  }
  if (s.denoiser_g!==undefined) {
    const off=!!s.dn_bypass || !s.denoiser_g;
    add('denoise',[-45,fmt(3.6*s.denoiser_g)],off);
    notes.push('Denoiser '+s.denoiser_g+' · Bypass '+(s.dn_bypass??0)+' · Learn '+(s.dn_learn??0));
  }
  if (detail && s.audibility_g!==undefined) {
    const v=g?[g.thresin,g.attack,g.hold,g.release,g.damping]:[-45,6,100,180,-60];
    if (v.every((n,i)=>Number.isFinite(n) && n>=catalog.gate.params[i].min && n<=catalog.gate.params[i].max)) {
      add('gate',v,!s.audibility_g);
      moved.push('gate');
    } else reasons.add('stripGate');
    notes.push('Gate '+s.audibility_g+' · '+v.join(' / ')+' · BP '+(g?.bpsidechain??100));
  }
  if (detail && s.audibility_c!==undefined) {
    const knob=s.audibility_c, off=!knob;
    const ratio=c?.comprate>1 ? c.comprate : 1+knob;
    const incoming=c?.gainin??0, outgoing=c?.gainout??0;
    if (incoming) add('gain',[incoming],off);
    add('compressor',[c?.threshold??-18,ratio,c?.attack??10,c?.release??120,
      Math.max(0,outgoing),fmt(12*(c?.knee??0.5))],off);
    if (outgoing<0) add('gain',[outgoing],off);
    moved.push('compressor');
    notes.push('Comp '+knob+' · In '+incoming+' · Out '+outgoing+' · Auto '+(c?.automakeup??0)+
      ' · Ratio '+(c?.comprate??ratio)+' · Knee '+(c?.knee??0.5));
    if (!off && c?.automakeup) reasons.add('makeup');
  }
  if (s.dblimit!==undefined && s.dblimit<12) {
    if (s.dblimit>=-24 && s.dblimit<=0) add('limiter',[s.dblimit,120]);
    else reasons.add('limit');
    notes.push('Limit '+s.dblimit);
  }
  if (p?.pitchon || s.karaoke) {
    reasons.add('pitch');
    notes.push('Pitch '+(p?.pitchvalue??0)+' · Karaoke '+(s.karaoke??0));
  }
  if (s.EQGain1!==undefined || s.EQGain2!==undefined || s.EQGain3!==undefined) {
    const gains=[s.EQGain1??0,s.EQGain2??0,s.EQGain3??0];
    add('lowshelf',[120,gains[0]],!gains[0]);
    add('eq',[1000,gains[1],1],!gains[1]);
    add('highshelf',[8000,gains[2]],!gains[2]);
    notes.push('EQ 1 / 2 / 3 · '+gains.join(' / '));
  }
  equalize(chain,item,s);
  return moved;
}

// Recreate an internal wet return only inside an already enabled send. A
// zero return or a disabled master leaves an editable, bypassed effect.
// No FX send, external patch, or XML note can create another destination.
function sends(chain,{Strip:s={}},{Bus:b={}},fx) {
  const {parallel,notes,reasons}=chain;
  const r=fx.reverb,d=fx.echo;
  if (s.sendR>0) {
    const active=fx.freverb && !r.mute && (r.wet??1)>0;
    // A feedback loop of about 37 ms needs gain 10^(-3*0.037/T60).
    // Invert Studio's 0.25 + 0.69*room model for the displayed room size.
    const size=clamp(fmt(100*((10**(-0.11/Math.max(0.01,r.decay??0.7)))-0.25)/0.69),0,100);
    parallel('reverb',[size,55],s.sendR,(b.retR??0)*(r.wet??1),active);
    notes.push('Reverb '+s.sendR+' × '+(b.retR??0)+' · '+(s.postR?'Post':'Pre')+' · #'+(r.nuPreset??0)+
      ' · Pre '+(r.predelay??0)+' · Decay '+(r.decay??0)+' · Early '+(r.EarlyRefAmount??0));
    if (active && b.retR>0 && !s.postR) reasons.add('post');
  }
  if (s.sendD>0) {
    const active=fx.fdelay && !fx.fdelayIsC5 && !d.mute && (d.wet??1)>0 && d.taps;
    parallel('delay',[fmt(1000*(d.delay??0.26)*(d.timeratio??1)),d.feedback??0],s.sendD,
      (b.retD??0)*(d.wet??1)*(d.gain??100)/100,active);
    notes.push('Delay '+s.sendD+' × '+(b.retD??0)+' · '+(s.postD?'Post':'Pre')+' · Taps '+d.taps+
      ' · Time '+(d.delay??0)+' · Feedback '+(d.feedback??0));
    if (active && b.retD>0 && !s.postD) reasons.add('post');
    if (fx.fdelayIsC5 || d.taps>1) reasons.add('taps');
  }
  if (s.sendFx1 || s.sendFx2 || b.retFx1 || b.retFx2) {
    notes.push('External FX 1 '+(s.sendFx1??0)+' × '+(b.retFx1??0)+' · FX 2 '+(s.sendFx2??0)+' × '+(b.retFx2??0));
    reasons.add('external');
  }
}

export function deriveEffects(block,mix,parser) {
  const {inputs,buses,fx}=collect(block,mix,parser);
  const rows=[], racks={}, controls=new Map(), migrated=new Map(), warnings=new Set();
  let nodes=0, histories=0, overflow=false;
  const record=(id,chain)=>{
    const {graph,count,histories:cost,overflow:large}=chain.finish();
    for (const reason of chain.reasons) warnings.add(reason);
    if (large) overflow=true;
    if (graph) {
      racks[id]=graph;
      nodes+=count;
      histories+=cost;
    }
    if (chain.notes.length || chain.reasons.size || graph || large) rows.push({id,notes:chain.notes});
  };
  mix.inputs.forEach((input,i)=>{
    const item=inputs[i];
    const edges=mix.edges.filter(e=>e.enabled && e.sourceNode===input.id);
    const legacy=['gate','compressor'].filter(k=>input[k]);
    if (legacy.length) controls.set(input.id,legacy);
    if (!edges.length) {
      const chain=chainForInput(item);
      if (chain.notes.length || amount.some(k=>k.startsWith('send') && item.Strip?.[k])) {
        if (amount.some(k=>k.startsWith('send') && item.Strip?.[k]))
          chain.notes.push('FX · '+amount.filter(k=>k.startsWith('send')).map(k=>item.Strip[k]??0).join(' / '));
        rows.push({id:input.id,notes:chain.notes});
        warnings.add('unrouted');
      }
    }
    for (const edge of edges) {
      const parts=chainForInput(item);
      sends(parts,item,buses[mix.buses.findIndex(b=>b.id===edge.destinationNode)],fx);
      record(edge.id,parts);
      migrated.set(input,parts.moved);
    }
  });
  mix.buses.forEach((bus,j)=>{
    const item=buses[j], b=item.Bus??{}, parts=chain();
    equalize(parts,item,b);
    if (b.cross) parts.reasons.add('surround');
    if (returns.some(k=>b[k])) {
      parts.notes.push('FX return · '+returns.map(k=>b[k]??0).join(' / '));
      if (b.retFx1 || b.retFx2) parts.reasons.add('external');
    }
    record(bus.id,parts);
  });
  if (overflow || Object.keys(racks).length>16 || nodes>64 || histories>8) {
    // Never import half a chain, silently omit a gate, or consume a partial
    // history budget. Leave the stopped legacy mapping available for review.
    warnings.add('budget');
    return {rows,controls,warnings:[...warnings],nodes:0};
  }
  if (nodes) assignRacks(mix,racks);
  for (const [input,moved] of migrated) {
    for (const key of moved) {
      input[key]=false;
      if (key==='gate') delete input.gateParams;
    }
  }
  return {rows,controls,warnings:[...warnings],nodes};
}

function chainForInput(item) {
  const c=chain();
  c.moved=inputEffects(c,item);
  return c;
}

// An effects-only update is an explicit local edit of the stopped draft.
// Require the same topology and named slots, never match by a device title.
// Replace an input's inserts together or skip the whole input, so a shared
// legacy gate cannot be removed from an unrelated path.
export function reviewEffects(current,preset) {
  const {mix:source,effects}=preset;
  const unavailable=reason=>({mix:null,scopes:[],conflicts:[],reason});
  if (current.probe || !current.layout || current.layout!==source.layout ||
      current.inputs.length!==source.inputs.length || current.buses.length!==source.buses.length)
    return unavailable('layout');
  if (effects.warnings.includes('budget')) return unavailable('budget');
  const mix=mixSnapshot(current);
  const racks={...mix.racks}, scopes=[], conflicts=[];
  const same=(a,b)=>a.id===b.id && a.alias===b.alias;
  const matches=(item,i)=>same(item,source.buses[i]);
  const allowed=item=>!item.rackClosed && !racks[item.id]?.nodes.some(n=>n.kind==='recorder');
  const replace=id=>{
    racks[id]=source.racks[id];
    scopes.push(id);
  };
  for (const [i,item] of mix.inputs.entries()) {
    const controls=effects.controls.get(item.id)??[];
    const paths=mix.edges.filter(e=>e.sourceNode===item.id);
    const updates=paths.filter(e=>source.racks?.[e.id]);
    if (!updates.length && !controls.length) continue;
    const matchesRoutes=paths.every((edge,j)=>{
      const imported=source.edges[i*source.buses.length+j];
      return edge.id===imported.id && edge.enabled===imported.enabled &&
        (!edge.enabled || (matches(mix.buses[j],j) && allowed(edge)));
    });
    // A strip-only preset cannot describe an existing cross-send tap.
    if (!same(item,source.inputs[i]) || !matchesRoutes || !paths.some(e=>e.enabled) ||
        paths.some(e=>racks[e.id]?.feed)) {
      conflicts.push(item.id);
      continue;
    }
    for (const key of controls) {
      item[key]=source.inputs[i][key];
      if (key==='gate') {
        if (source.inputs[i].gateParams) item.gateParams={...source.inputs[i].gateParams};
        else delete item.gateParams;
      }
    }
    if (controls.length && !updates.length) scopes.push(item.id);
    for (const e of updates) replace(e.id);
  }
  for (const [j,bus] of mix.buses.entries()) {
    if (!source.racks?.[bus.id]) continue;
    const compatible=mix.inputs.every((item,i)=>{
      const index=i*mix.buses.length+j;
      return source.edges[index].enabled===mix.edges[index].enabled &&
        (!mix.edges[index].enabled || same(item,source.inputs[i]));
    });
    if (compatible && matches(bus,j) && allowed(bus)) replace(bus.id);
    else conflicts.push(bus.id);
  }
  if (!scopes.length) return {...unavailable('noMatch'),conflicts};
  try { assignRacks(mix,racks); }
  catch { return unavailable('budget'); }
  return {mix,scopes,conflicts};
}
