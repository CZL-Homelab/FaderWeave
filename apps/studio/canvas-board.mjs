// SPDX-License-Identifier: AGPL-3.0-only
import { bypassBlocked, catalog } from '../../packages/routes/workflow.mjs';
import { canvasWires } from './canvas-wires.mjs';
import { canvasWidget, widgetHeight } from './canvas-widget.mjs';

import { defaultWidth, sizeHandles } from './canvas-sizing.mjs';
import { wireGeometryBudget } from './canvas-render-budget.mjs';
const move=(el,x,y)=>{
  const left=Math.round(x)+'px', top=Math.round(y)+'px';
  if (el.style.left!==left) el.style.left=left;
  if (el.style.top!==top) el.style.top=top;
};
const point=(x,y)=>({x,y});
export { wirePath as spline } from './canvas-knots.mjs';

// Draw every processor once, with the compiler's actual fan-out and mix
// inputs. The layout has no influence on the graph or on the device matrix.
function rows(graph,scope,visual,layout) {
  const nodes=graph.nodes.filter(n=>Object.hasOwn(catalog,n.kind));
  const depth=new Map([['src',-1]]);
  const column=id=>{
    if (!depth.has(id)) depth.set(id,Math.max(-1,...graph.links.filter(l=>l.to===id).map(l=>column(l.from)))+1);
    return depth.get(id);
  };
  const sizes=[], widths=[], offsets=new Map();
  for (const n of nodes) {
    const i=column(n.id);
    offsets.set(n.id,sizes[i] || 0);
    const key=scope+'/'+n.id;
    const collapsed=visual.get(key).collapse;
    const size=collapsed?null:layout.laneSizes.get(key);
    widths[i]=Math.max(widths[i] || 0,(size?.[0] || defaultWidth)+44);
    sizes[i]=(sizes[i] || 0)+Math.max(size?.[1] || 0,widgetHeight(n,collapsed))+32;
  }
  const h=Math.max(108,...sizes);
  const left=[0];
  for (const w of widths) left.push(left.at(-1)+w);
  return {nodes,h,span:left.at(-1),position:n=>point(left[column(n.id)],(h-sizes[column(n.id)])/2+offsets.get(n.id))};
}

// Auto placement is a one-time initial position, just like a node's pos in
// LiteGraph. Only a new card has to find space. The map holds logical pixels
// and is independent of selection, viewport dimensions and wire activity.
export function canvasOrigins(state,mix,layout,positions) {
  const saved=state.origins ??= new Map();
  layout.origins=saved;
  const valid=new Set([...mix.inputs,...mix.buses].map(n=>'@'+n.id));
  for (const [scope,graph] of Object.entries(mix.racks || {})) {
    for (const n of graph.nodes) valid.add(scope+'/'+n.id);
    valid.add('Σ'+scope);
  }
  const occupied=new Map();
  const manual=id=>id.startsWith('@')?positions.get(id.slice(1)):layout.points.get(id);
  for (const [id,box] of saved) {
    if (!valid.has(id)) saved.delete(id);
    else occupied.set(id,{...box,...manual(id)});
  }
  const extending=saved.size>0;
  return function origin(id,x,y,w,h) {
    let p=saved.get(id);
    if (!p) {
      p={x:Math.round(x),y:Math.round(y),w,h};
      if (extending && !manual(id)) {
        const column=[...occupied.values()].filter(r=>p.x<r.x+r.w+10 && p.x+w+10>r.x);
        for (const r of column.sort((a,b)=>a.y-b.y)) {
          if (p.y+h+10<=r.y) break;
          p.y=Math.max(p.y,r.y+r.h+10);
        }
      }
      saved.set(id,p);
    }
    p.w=w;
    p.h=h;
    const actual={...p,...manual(id)};
    occupied.set(id,actual);
    return actual;
  };
}

export function canvasBoard({origin=(_id,x,y)=>({x,y}),board,racks,edge,zh,command,title,state,inspect,session,canPanel,visual,layout,beginBend,selectKnot}) {
  const layer=document.createElementNS('http://www.w3.org/2000/svg','svg');
  layer.classList.add('fx-links');
  board.querySelector('.nodes').before(layer);
  const cards=new Map(), sums=new Map(), tracks=new Map(), links=[];
  let sendWidth=0,busWidth=0,top=62;
  const shared=new Set([...racks.values()].filter(g=>g.feed).map(g=>g.feed.scope));
  const visibleIds=new Set(session.nodes.map(n=>n.id));
  for (const [scope,graph] of racks) {
    const send=edge(scope);
    const data=rows(graph,scope,visual,layout);
    if (!data.span && !graph.feed && (!send || graph.links.some(l=>l.to==='out'))) continue;
    if (send) sendWidth=Math.max(sendWidth,data.span);
    else busWidth=Math.max(busWidth,data.span);
    tracks.set(scope,{...data,top,send,feed:graph.feed});
    top+=data.h+42;
    if (!send) {
      const sum=document.createElement('button');
      sum.className='fx-sum';
      sum.dataset.scope=scope;
      sum.textContent='Σ '+title(scope);
      sum.onclick=()=>inspect(scope);
      board.append(sum);
      sums.set(scope,sum);
    }
    const blocked=bypassBlocked(graph);
    for (const node of data.nodes) {
      const key=scope+'/'+node.id;
      const style=visual.get(key);
      const el=canvasWidget({scope,node,zh,canPanel,collapsed:!!style.collapse,pinned:!!style.pin,blocked,muted:!!node.muted,bypassed:graph.bypass,
        change:(index,value)=>command('change',[key],{index,value}),
        action:(op,value)=>command(op==='bypass'?'toggle-bypass':op,[key],{value})});
      el.title=title(scope);
      if (!style.pin && !style.collapse) sizeHandles(el,'node',zh);
      el.classList.toggle('fx-lines-off',!!style.lines);
      el.dataset.scope=scope;
      el.dataset.fxKey=key;
      el.classList.toggle('fx-offline',!!send && !send.enabled && !shared.has(scope));
      board.append(el);
      cards.set(key,el);
    }
    for (const link of graph.links) {
      if (link.to==='rec' || (link.to==='out' && send && !visibleIds.has(send.destinationNode))) continue;
      const group=document.createElementNS(layer.namespaceURI,'g');
      group.classList.add('wire','fx-arc');
      group.dataset.scope=scope;
      group.dataset.from=link.from;
      group.dataset.to=link.to;
      group.dataset.port=String(link.port);
      group.innerHTML='<title></title><path class="under"/><path class="line"/><path class="hit"/>';
      group.firstChild.textContent=title(scope);
      layer.append(group);
      const feed=link.from==='src' ? graph.feed : null;
      if (feed) group.dataset.feed=feed.scope+'/'+feed.from;
      links.push({scope,group,link,feed});
    }
  }
  const has=tracks.size>0;
  // Keep a clear lane for the first three processors even on a bare patch.
  const minWidth=Math.max(740+3*(defaultWidth+44),740+sendWidth+busWidth+(busWidth?130:0));
  const alignments=new Map();
  // Align channel endpoints to their first insert lane. Additional endpoints
  // occupy clear rows below it so a dry wire need not cross unrelated cards.
  let bottom=top;
  if (!has) {
    // Leave a full-height insert lane for the initial route. Its first
    // dynamics card and the selection frame should clear the next strip.
    for (const side of [true,false]) {
      const bank=session.nodes.filter(n=>(n.kind==='input')===side);
      bank.forEach((n,i)=>alignments.set(n.id,i?380+(i-1)*122:156));
      bottom=Math.max(bottom,alignments.get(bank.at(-1)?.id) || 0);
    }
    bottom+=64;
  } else {
    for (const [scope,row] of tracks) {
      const middle=row.top+row.h/2-16;
      if (row.send) {
        if (!alignments.has(row.send.sourceNode)) alignments.set(row.send.sourceNode,middle);
        if (!alignments.has(row.send.destinationNode)) alignments.set(row.send.destinationNode,middle);
      } else alignments.set(scope,middle);
    }
    for (const side of [true,false]) {
      let y=top+36;
      for (const n of session.nodes.filter(n=>(n.kind==='input')===side)) {
        if (alignments.has(n.id)) continue;
        alignments.set(n.id,y);
        y+=122;
        bottom=Math.max(bottom,y-50);
      }
    }
  }
  const minHeight=Math.max(420,bottom+10);
  const align=(id,h,size)=>(h-minHeight)/2+alignments.get(id)-size/2;
  let view;
  // Cable geometry only depends on the inputs the budget signature covers.
  // A render that changes none of them keeps the last measured paths exact.
  const budget=wireGeometryBudget();
  const source=(id,out)=>point(view.locations[id].x+(out?view.locations[id].w:0),view.locations[id].y+view.locations[id].h/2);
  const target=id=>{
    const sum=sums.get(id);
    return sum?point(sum.offsetLeft,sum.offsetTop+16):source(id,false);
  };
  function anchor(scope,id,out,port=0) {
    const {send,feed}=tracks.get(scope);
    if (id==='src') {
      if (feed) return anchor(feed.scope,feed.from,true);
      if (send) return source(send.sourceNode,true);
      const el=sums.get(scope);
      return point(el.offsetLeft+el.offsetWidth,el.offsetTop+16);
    }
    if (id==='out') return send?target(send.destinationNode):source(scope,false);
    const card=cards.get(scope+'/'+id);
    return point(card.offsetLeft+(out?card.offsetWidth:0),card.offsetTop+(out && card.dataset.kind==='mix'?57:46)+port*22);
  }
  const wires=canvasWires({board,layer,anchor,visual,links,beginBend,selectKnot,zh});
  const terminals=new Map();
  const index=(id,key)=>{
    if (!terminals.has(id)) terminals.set(id,[]);
    terminals.get(id).push(key);
  };
  for (const [scope,{send}] of tracks) {
    if (send) {
      index(send.sourceNode,scope+'/src');
      if (!sums.has(send.destinationNode)) index(send.destinationNode,scope+'/out');
    } else index(scope,scope+'/out');
  }
  function channelMoved(id) {
    if (view && terminals.has(id)) wires.redraw(terminals.get(id));
  }
  function redraw(changed) {
    if (view) wires.redraw(changed);
  }
  function place(paths,locations,width,height,w,h) {
    if (!has) return;
    const reset=view?.w!==w || view?.h!==h;
    view={locations,width,height,w,h};
    const drawn=new Map(paths.map(p=>[p.id,p]));
    const changes=new Map();
    let hiddenChanged=false, sumChanged=false;
    for (const [scope,row] of tracks) {
      const {send}=row;
      const visible=!send || !send.enabled || drawn.has(scope) || shared.has(scope);
      const left=370+(send?0:sendWidth+130);
      const y=(h-minHeight)/2+row.top;
      if (!send) {
        const {x,y:top}=origin('Σ'+scope,left-130,y+row.h/2-32,110,32);
        if (budget.sumMoved(scope,x,top)) sumChanged=true;
        move(sums.get(scope),x,top);
      } else changes.set(scope,{replace:true});
      for (const n of row.nodes) {
        const el=cards.get(scope+'/'+n.id);
        if (el.hidden!==!visible) { el.hidden=!visible; hiddenChanged=true; }
        if (reset) {
          const p=row.position(n);
          const key=scope+'/'+n.id, collapsed=visual.get(key).collapse;
          const size=collapsed?null:layout.sizes.get(key);
          const pos=origin(key,left+p.x,y+p.y,size?.[0] || defaultWidth,
            Math.max(size?.[1] || 0,widgetHeight(n,collapsed)));
          move(el,pos.x,pos.y);
        }
      }
    }
    for (const {scope,group} of links) {
      const {send}=tracks.get(scope);
      const path=drawn.get(scope);
      const sharedInput=shared.has(scope) && group.dataset.to!=='out';
      group.style.display=send?.enabled && !path && !sharedInput?'none':'';
      group.classList.toggle('current',scope===state.edge);
      group.classList.toggle('gated',!!send && !path?.open && !sharedInput);
      group.classList.toggle('fx-unpatched',!!send && !send.enabled);
      group.classList.toggle('fx-bus',!send);
    }
    for (const p of paths) {
      if (!tracks.has(p.id) && sums.has(p.destinationNode)) changes.set(p.id,{target:target(p.destinationNode)});
    }
    // Remeasure cables only when a geometry input changed; otherwise the
    // applied paths are already exact and this render costs no layout reads.
    if (budget.redrawNeeded({reset,hiddenChanged,sumChanged,locations,
      bends:visual.bends,flags:visual.flags})) redraw();
    return changes;
  }
  return {cards,layer,tracks,wires,align,minWidth,minHeight,place,redraw,anchor,channelMoved,
    reset(){ view=null; }};
}
