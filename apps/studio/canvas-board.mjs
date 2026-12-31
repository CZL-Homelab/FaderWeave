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

export function canvasBoard({board,racks,edge,zh,command,title,state,inspect,session,canPanel,visual,layout,beginBend}) {
  const layer=document.createElementNS('http://www.w3.org/2000/svg','svg');
  layer.classList.add('fx-links');
  board.querySelector('.nodes').before(layer);
  const cards=new Map(), sums=new Map(), tracks=new Map(), links=[];
  let sendWidth=0,busWidth=0,top=62;
  for (const [scope,graph] of racks) {
    const send=edge(scope);
    const data=rows(graph,scope,visual,layout);
    if (!data.span) continue;
    if (send) sendWidth=Math.max(sendWidth,data.span);
    else busWidth=Math.max(busWidth,data.span);
    tracks.set(scope,{...data,top,send});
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
      el.classList.toggle('fx-offline',!!send && !send.enabled);
      board.append(el);
      cards.set(key,el);
    }
    for (const link of graph.links) {
      if (link.to==='rec') continue;
      const group=document.createElementNS(layer.namespaceURI,'g');
      group.classList.add('wire','fx-arc');
      group.dataset.scope=scope;
      group.dataset.from=link.from;
      group.dataset.to=link.to;
      group.dataset.port=String(link.port);
      group.innerHTML='<title></title><path class="under"/><path class="line"/><path class="hit"/>';
      group.firstChild.textContent=title(scope);
      layer.append(group);
      links.push({scope,group,link});
    }
  }
  const has=tracks.size>0;
  const minWidth=has?740+sendWidth+busWidth+(busWidth?130:0):0;
  const alignments=new Map();
  // Align channel endpoints to their first insert lane. Additional endpoints
  // occupy clear rows below it so a dry wire need not cross unrelated cards.
  let bottom=top;
  if (has) {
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
  const minHeight=has?Math.max(420,bottom+10):0;
  const align=(id,h,size)=>has?(h-minHeight)/2+alignments.get(id)-size/2:undefined;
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
    const {send}=tracks.get(scope);
    if (id==='src') {
      if (send) return source(send.sourceNode,true);
      const el=sums.get(scope);
      return point(el.offsetLeft+el.offsetWidth,el.offsetTop+16);
    }
    if (id==='out') return send?target(send.destinationNode):source(scope,false);
    const card=cards.get(scope+'/'+id);
    return point(card.offsetLeft+(out?card.offsetWidth:0),card.offsetTop+(out && card.dataset.kind==='mix'?57:46)+port*22);
  }
  const wires=canvasWires({board,layer,anchor,visual,links,beginBend});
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
      const visible=!send || !send.enabled || drawn.has(scope);
      const left=(w-minWidth)/2+370+(send?0:sendWidth+130);
      const y=(h-minHeight)/2+row.top;
      if (!send) {
        const x=left-130, top=y+row.h/2-32;
        if (budget.sumMoved(scope,x,top)) sumChanged=true;
        move(sums.get(scope),x,top);
      } else changes.set(scope,{replace:true});
      for (const n of row.nodes) {
        const el=cards.get(scope+'/'+n.id);
        if (el.hidden!==!visible) { el.hidden=!visible; hiddenChanged=true; }
        if (reset) {
          const p=row.position(n);
          move(el,left+p.x,y+p.y);
        }
      }
    }
    for (const {scope,group} of links) {
      const {send}=tracks.get(scope);
      const path=drawn.get(scope);
      group.style.display=send?.enabled && !path?'none':'';
      group.classList.toggle('current',scope===state.edge);
      group.classList.toggle('gated',!!send && !path?.open);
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
