// SPDX-License-Identifier: AGPL-3.0-only
import { calculateEdgePanSpeed, STALL_LIMIT_MS, REFERENCE_FRAME_MS } from '../../third_party/comfyui/edgePan.js';
import { DragAndScale, WheelNavigation } from '../../third_party/litegraph/navigation.js';
import { centerViewOn, minimapScale } from '../../third_party/comfyui/minimap.js';

// Keep the world in logical pixels. Native scroll covers the negative part
// of the projected origin. Translation retains the subpixel remainder and
// any empty space to the left or above when zooming out around the pointer.
export function canvasCamera({board,viewport,state,navigation,changed}) {
  const ds=new DragAndScale(viewport);
  const wheel=new WheelNavigation(ds);
  const bounds=board.parentElement;
  let width=0,height=0,motion;
  function stop() {
    if (!motion) return;
    motion.events.abort();
    cancelAnimationFrame(motion.frame);
    ds.stopAnimation();
    motion=undefined;
  }
  function axis(length,origin,span) {
    const scroll=Math.max(0,Math.ceil(-origin-1e-7));
    const start=origin+scroll;
    const extent=Math.ceil(start+length*ds.scale-1e-7);
    return {start,scroll,total:scroll?Math.max(extent,scroll+span):extent};
  }
  function project(left,top) {
    const x=axis(width,left,viewport.offsetWidth),y=axis(height,top,viewport.offsetHeight);
    bounds.style.width=x.total+'px';
    bounds.style.height=y.total+'px';
    board.style.transform='translate('+x.start+'px,'+y.start+'px) scale('+ds.scale+')';
    viewport.scrollTo(x.scroll,y.scroll);
    // Native scroll offsets can be quantized to device pixels on a high-DPI
    // screen. Apply that last fraction in the transform, never in node data.
    const tx=left+viewport.scrollLeft,ty=top+viewport.scrollTop;
    if (tx!==x.start || ty!==y.start) board.style.transform='translate('+tx+'px,'+ty+'px) scale('+ds.scale+')';
    state.camera={tx,ty,scale:ds.scale};
  }
  function present(w,h,scale,fit) {
    stop();
    width=w;
    height=h;
    ds.scale=scale;
    const prior=!fit && state.camera?.scale===scale?state.camera:null;
    const x=prior?prior.tx:Math.max(0,(viewport.offsetWidth-width*scale)/2);
    const y=prior?prior.ty:Math.max(0,(viewport.offsetHeight-height*scale)/2);
    project(x-(prior?viewport.scrollLeft:0),y-(prior?viewport.scrollTop:0));
  }
  function origin() {
    return [state.camera.tx-viewport.scrollLeft,state.camera.ty-viewport.scrollTop];
  }
  function grow(w,h) {
    stop();
    const [x,y]=origin();
    width=w;
    height=h;
    state.extent={w,h};
    project(x,y);
  }
  function sync() {
    const [x,y]=origin();
    ds.offset=[x/ds.scale,y/ds.scale];
  }
  function redraw() {
    project(ds.offset[0]*ds.scale,ds.offset[1]*ds.scale);
    changed(ds.scale);
  }
  function apply(op) {
    stop();
    sync();
    op();
    redraw();
  }
  // Native scroll alone cannot centre a point close to a board edge. Use
  // the same camera translation as Hand mode, in one projection per event.
  function navigateMap(u,v,dy) {
    const scale=dy?minimapScale(ds,dy):ds.scale;
    if (!scale || !width || !height || !state.camera) return;
    apply(()=>{
      ds.scale=scale;
      centerViewOn(ds,u*width,v*height,{width:viewport.offsetWidth,height:viewport.offsetHeight});
    });
  }
  function panBy(dx,dy) {
    stop();
    const [x,y]=origin();
    project(x+dx,y+dy);
    changed(ds.scale);
  }
  // ComfyUI_frontend f139c90 `Comfy.Canvas.ResetView`: 100% zoom at the
  // origin. View state only — set the scale and project (0,0) through the
  // same `project()` as every other camera move. Never touches
  // `state.extent`, node positions, selection or any audio state.
  function reset() {
    stop();
    if (!width || !height || !state.camera) return;
    ds.scale=1;
    project(0,0);
    changed(ds.scale);
  }
  // A command owns at most one pending frame. A new gesture takes control
  // immediately, including drags handled by other tools in the capture phase.
  function fit(target) {
    stop();
    const doc=viewport.ownerDocument,win=doc.defaultView;
    if (doc.hidden || !viewport.isConnected || !state.camera) return;
    const w=viewport.offsetWidth,h=viewport.offsetHeight;
    if (!w || !h) return;
    const options={viewport:[0,0,w,h]};
    const reduced=win.matchMedia('(prefers-reduced-motion: reduce)');
    sync();
    if (reduced.matches) {
      ds.fitToBounds(target,options);
      return redraw();
    }
    const events=new AbortController();
    const capture={capture:true,signal:events.signal};
    doc.addEventListener('pointerdown',stop,capture);
    doc.addEventListener('wheel',stop,{...capture,passive:true});
    doc.addEventListener('keydown',e=>{ if (e.key==='Escape') stop(); },capture);
    doc.addEventListener('visibilitychange',stop,capture);
    win.addEventListener('blur',stop,capture);
    ds.animateToBounds(target,redraw,options);
    // Compare the actual DOM offsets after native scroll quantization.
    // Rebuilding ds.offset each frame would introduce subpixel drift.
    let [left,top]=origin();
    function tick() {
      if (motion?.events!==events) return;
      if (doc.hidden || !viewport.isConnected || state.camera?.scale!==ds.scale ||
          viewport.offsetWidth!==w || viewport.offsetHeight!==h ||
          state.camera.tx-viewport.scrollLeft!==left || state.camera.ty-viewport.scrollTop!==top) return stop();
      ds.advanceAnimation(reduced.matches?Infinity:performance.now());
      if (!ds.animating) return stop();
      [left,top]=origin();
      motion.frame=requestAnimationFrame(tick);
    }
    motion={events,frame:requestAnimationFrame(tick)};
  }
  function zoom(next,point) {
    apply(()=>ds.changeScale(next,point?[point.clientX,point.clientY]:undefined));
  }
  function scroll(e) {
    if (navigation.mode==='standard' && !e.ctrlKey && !e.metaKey && e.target.closest('textarea,select,[contenteditable]')) return;
    apply(()=>wheel.processMouseWheel(e,navigation.mode==='standard'?'pan':'zoom'));
  }
  return {present,grow,fit,panBy,zoom,reset,navigateMap,scroll,minScale:ds.min_scale,maxScale:ds.max_scale,
    dispose(){stop();wheel.dispose();}};
}

// Studio measures click drift in CSS pixels, before zoom or edge panning.
// Once a gesture has left this radius it stays a drag, even on its way back.
export function withinClickDrift(down,event) {
  return Math.hypot(event.clientX-down.clientX,event.clientY-down.clientY)<4;
}

// A second button can keep the pointer active after the primary release.
// Synthetic moves without a button mask give us no release information.
export function lostPrimaryButton(event) {
  return Number.isInteger(event.buttons) && (event.buttons & 1)===0;
}

// One outstanding frame only while a captured pointer is at a scrollable
// edge. Re-evaluate the held pointer in world coordinates after each step.
export function edgePan(viewport,redraw) {
  let pending,event,last,bounds;
  function stop() {
    cancelAnimationFrame(pending);
    pending=event=bounds=undefined;
  }
  function tick() {
    pending=undefined;
    if (!event || document.hidden || !viewport.isConnected) return stop();
    const now=performance.now(),r=bounds=viewport.getBoundingClientRect();
    const speed=15*Math.min(STALL_LIMIT_MS,now-last)/REFERENCE_FRAME_MS;
    last=now;
    const dx=calculateEdgePanSpeed(event.clientX,r.left,r.right,1,speed);
    const dy=calculateEdgePanSpeed(event.clientY,r.top,r.bottom,1,speed);
    const x=viewport.scrollLeft,y=viewport.scrollTop;
    if (dx || dy) viewport.scrollBy(dx,dy);
    if (x===viewport.scrollLeft && y===viewport.scrollTop) return stop();
    redraw(event);
    if (event) pending=requestAnimationFrame(tick);
  }
  function update(e) {
    const r=bounds??=viewport.getBoundingClientRect();
    if (!calculateEdgePanSpeed(e.clientX,r.left,r.right,1,1) &&
        !calculateEdgePanSpeed(e.clientY,r.top,r.bottom,1,1)) {
      if (pending!==undefined) stop();
      return;
    }
    event=e;
    if (pending===undefined) {
      last=performance.now()-REFERENCE_FRAME_MS;
      pending=requestAnimationFrame(tick);
    }
  }
  return {update,stop};
}
