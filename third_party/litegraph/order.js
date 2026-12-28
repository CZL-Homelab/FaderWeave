// SPDX-License-Identifier: MIT
/*
Copyright (C) 2013 by Javi Agenjo

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in
all copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
THE SOFTWARE.

Adapted 2026-12-28 for FaderWeave by the FaderWeave contributors.
ComfyUI_frontend d78282455512ed8331c5101c9c2a5bda05366f83
src/lib/litegraph/src/LGraph.ts, computeExecutionOrder and arrange.
Use explicit link lists and fixed-size cards. Reject loops and leave notes in place.
*/
export function executionOrder(nodes, links) {
  const ordered=[], starters=[], pending=new Map(), level=new Map(), outgoing=new Map();
  for (const {id} of nodes) {
    pending.set(id,0);
    outgoing.set(id,[]);
    level.set(id,0);
  }
  for (const {from,to} of links) {
    pending.set(to,pending.get(to)+1);
    outgoing.get(from).push(to);
  }
  for (const [id,n] of pending) if (n===0) starters.push(id);
  for (let i=0;i<starters.length;i++) {
    const id=starters[i];
    ordered.push(id);
    pending.delete(id);
    for (const target of outgoing.get(id)) {
      if (level.get(target)<=level.get(id)) level.set(target,level.get(id)+1);
      const left=pending.get(target)-1;
      pending.set(target,left);
      if (!left) starters.push(target);
    }
  }
  if (pending.size) throw Error('Cycle: '+Array.from(pending.keys()).join(', '));
  return {ordered,level};
}

export function placeColumns(nodes, links) {
  const {ordered,level}=executionOrder(nodes,links);
  const columns=[], byId=new Map(nodes.map(n=>[n.id,n]));
  for (const id of ordered) {
    const col=level.get(id);
    columns[col] ||= [];
    columns[col].push(byId.get(id));
  }
  // Reserve the direct lane through a split, otherwise the dry cable
  // can disappear behind every effect on the parallel wet branch.
  const row=new Map(), inputs=new Map(nodes.map(n=>[n.id,[]]));
  for (const {to,from,port} of links) inputs.get(to)[port]=from;
  let lanes=0;
  function place(id,lane) {
    if (row.has(id)) return;
    row.set(id,lane);
    const [a,b]=inputs.get(id);
    if (a) place(a,lane);
    if (b && !row.has(b)) place(b,a===undefined ? lane : lanes++);
  }
  for (const id of [...ordered].reverse()) if (!row.has(id)) place(id,lanes++);
  let x=40;
  for (const column of columns) {
    for (const node of column) {
      node.x=x;
      node.y=160+row.get(node.id)*208;
    }
    x+=280;
  }
}
