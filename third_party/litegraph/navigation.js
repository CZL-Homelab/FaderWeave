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
*/
// ComfyUI_frontend f139c90, src/lib/litegraph/src/{CanvasPointer,DragAndScale,LGraphCanvas}.ts.
// Adapted 2026-12-30 by FaderWeave contributors. Keep wheel detection, pan,
// scale and conversion routines. Supply the viewport, mode and redraw from
// the DOM host and release the Linux wheel buffer on disposal.
export class CanvasPointer {
    static trackpadMaxGap = 500;
    static maxHighResBufferTime = 10;
    detectedDevice = 'mouse';
    lastWheelEventTime = 0;
    hasReceivedWheelEvent = false;
    bufferedLinuxEvent;
    bufferedLinuxEventTime = 0;
    linuxBufferTimeoutId;
    isTrackpadGesture(e) {
        const now = performance.now();
        const timeSinceLastEvent = Math.max(0, now - this.lastWheelEventTime);
        this.lastWheelEventTime = now;
        if (this._isHighResWheelEvent(e, now)) {
            this.detectedDevice = 'mouse';
        } else if (this._isWithinCooldown(timeSinceLastEvent)) {
            if (this._shouldBufferLinuxEvent(e)) {
                this._bufferLinuxEvent(e, now);
            }
        } else {
            this._updateDeviceMode(e, now);
            this.hasReceivedWheelEvent = true;
        }
        return this.detectedDevice === 'trackpad';
    }
    _isHighResWheelEvent(event, now) {
        if (!this.bufferedLinuxEvent || this.bufferedLinuxEventTime <= 0) {
            return false;
        }
        const timeSinceBuffer = now - this.bufferedLinuxEventTime;
        if (timeSinceBuffer > CanvasPointer.maxHighResBufferTime) {
            this._clearLinuxBuffer();
            return false;
        }
        if (event.deltaX === 0 && this._isLinuxWheelPattern(this.bufferedLinuxEvent.deltaY, event.deltaY)) {
            this._clearLinuxBuffer();
            return true;
        }
        return false;
    }
    _isWithinCooldown(timeSinceLastEvent) {
        const isFirstEvent = !this.hasReceivedWheelEvent;
        const cooldownExpired = timeSinceLastEvent >= CanvasPointer.trackpadMaxGap;
        return !isFirstEvent && !cooldownExpired;
    }
    _updateDeviceMode(event, now) {
        if (this._isTrackpadPattern(event)) {
            this.detectedDevice = 'trackpad';
        } else if (this._isMousePattern(event)) {
            this.detectedDevice = 'mouse';
        } else if (this.detectedDevice === 'trackpad' && this._shouldBufferLinuxEvent(event)) {
            this._bufferLinuxEvent(event, now);
        }
    }
    _clearLinuxBuffer() {
        this.bufferedLinuxEvent = undefined;
        this.bufferedLinuxEventTime = 0;
        if (this.linuxBufferTimeoutId !== undefined) {
            clearTimeout(this.linuxBufferTimeoutId);
            this.linuxBufferTimeoutId = undefined;
        }
    }
    _isTrackpadPattern(event) {
        if (event.deltaX !== 0 && event.deltaY !== 0) return true;
        if (event.ctrlKey && Math.abs(event.deltaY) < 10) return true;
        return false;
    }
    _isMousePattern(event) {
        const absoluteDeltaY = Math.abs(event.deltaY);
        if (absoluteDeltaY > 80) return true;
        return absoluteDeltaY >= 60 && event.deltaX === 0 && this.detectedDevice === 'mouse';
    }
    _shouldBufferLinuxEvent(event) {
        const absoluteDeltaY = Math.abs(event.deltaY);
        const isInLinuxRange = absoluteDeltaY >= 10 && absoluteDeltaY < 60;
        const isVerticalOnly = event.deltaX === 0;
        const hasIntegerDelta = Number.isInteger(event.deltaY);
        return this.detectedDevice === 'trackpad' && isInLinuxRange && isVerticalOnly && hasIntegerDelta;
    }
    _bufferLinuxEvent(event, now) {
        if (this.linuxBufferTimeoutId !== undefined) {
            clearTimeout(this.linuxBufferTimeoutId);
        }
        this.bufferedLinuxEvent = event;
        this.bufferedLinuxEventTime = now;
        this.linuxBufferTimeoutId = setTimeout(()=>{
            this._clearLinuxBuffer();
        }, CanvasPointer.maxHighResBufferTime);
    }
    _isLinuxWheelPattern(deltaY1, deltaY2) {
        const absolute1 = Math.abs(deltaY1);
        const absolute2 = Math.abs(deltaY2);
        if (absolute1 === 0 || absolute2 === 0) return false;
        if (absolute1 === absolute2) return true;
        return absolute1 % absolute2 === 0 || absolute2 % absolute1 === 0;
    }
    dispose() {
        this._clearLinuxBuffer();
    }
}
// 2026-12-31: Extracted fitting and transitions from DragAndScale.ts and
// createBounds from measure.ts at f139c90. Offset and scale live on this
// object. Use CSS pixels for the DOM host, which drives the frame loop.
export class DragAndScale {
    scale = 1;
    offset = [
        0,
        0
    ];
    min_scale = 0.01;
    max_scale = 10;
    constructor(element){
        this.element = element;
    }
    convertOffsetToCanvas(pos) {
        return [
            (pos[0] + this.offset[0]) * this.scale,
            (pos[1] + this.offset[1]) * this.scale
        ];
    }
    convertCanvasToOffset(pos, out) {
        out = out || [
            0,
            0
        ];
        out[0] = pos[0] / this.scale - this.offset[0];
        out[1] = pos[1] / this.scale - this.offset[1];
        return out;
    }
    mouseDrag(x, y) {
        this.offset[0] += x / this.scale;
        this.offset[1] += y / this.scale;
        this.onredraw?.(this);
    }
    changeScale(value, zooming_center, roundToScaleOne = true) {
        if (value < this.min_scale) {
            value = this.min_scale;
        } else if (value > this.max_scale) {
            value = this.max_scale;
        }
        if (value == this.scale) return;
        const rect = this.element.getBoundingClientRect();
        zooming_center = zooming_center ?? [
            rect.width * 0.5,
            rect.height * 0.5
        ];
        const normalizedCenter = [
            zooming_center[0] - rect.x,
            zooming_center[1] - rect.y
        ];
        const center = this.convertCanvasToOffset(normalizedCenter);
        this.scale = value;
        if (roundToScaleOne && Math.abs(this.scale - 1) < 0.01) this.scale = 1;
        const new_center = this.convertCanvasToOffset(normalizedCenter);
        const delta_offset = [
            new_center[0] - center[0],
            new_center[1] - center[1]
        ];
        this.offset[0] += delta_offset[0];
        this.offset[1] += delta_offset[1];
        this.onredraw?.(this);
    }
    changeDeltaScale(value, zooming_center) {
        this.changeScale(this.scale * value, zooming_center);
    }
    fitToBounds(bounds, { zoom = 0.75, viewport } = {}) {
        this.stopAnimation();
        const frame = this.framingViewport(viewport);
        if (!frame) return;
        copyState(framingTarget(bounds, frame, {
            zoom,
            scale: this.scale,
            maxScale: this.max_scale
        }), this);
    }
    animateToBounds(bounds, setDirty, { duration = 350, zoom = 0.75, viewport } = {}) {
        if (!(duration > 0)) throw new RangeError('Duration must be greater than 0');
        this.stopAnimation();
        const frame = this.framingViewport(viewport);
        if (!frame) return;
        const anchor = [
            frame[0] + frame[2] * 0.5,
            frame[1] + frame[3] * 0.5
        ];
        this.transition = {
            startTime: performance.now(),
            duration,
            anchor,
            startScale: this.scale,
            startCentre: [
                anchor[0] / this.scale - this.offset[0],
                anchor[1] / this.scale - this.offset[1]
            ],
            targetCentre: [
                bounds[0] + bounds[2] * 0.5,
                bounds[1] + bounds[3] * 0.5
            ],
            target: framingTarget(bounds, frame, {
                zoom,
                scale: this.scale,
                maxScale: this.max_scale
            }),
            written: cloneState(this),
            setDirty
        };
    }
    advanceAnimation(now) {
        const { transition } = this;
        if (!transition) return;
        if (!statesEqual(this, transition.written)) return this.stopAnimation();
        const progress = Math.min((now - transition.startTime) / transition.duration, 1);
        copyState(progress < 1 ? cameraAt(transition, easeInOutQuad(progress)) : transition.target, this);
        copyState(this, transition.written);
        if (progress >= 1) this.stopAnimation();
        transition.setDirty();
    }
    stopAnimation() {
        this.transition = undefined;
    }
    get animating() {
        return !!this.transition;
    }
    framingViewport(viewport) {
        if (!viewport) {
            const { width, height } = this.element.getBoundingClientRect();
            viewport = [0, 0, width, height];
        }
        return viewport[2] > 0 && viewport[3] > 0 ? viewport : undefined;
    }
}
function framingTarget(bounds, [vx, vy, vw, vh], { zoom, scale: currentScale, maxScale }) {
    const scale = zoom > 0 ? Math.min(zoom * vw / Math.max(bounds[2], 300), zoom * vh / Math.max(bounds[3], 300), maxScale) : currentScale;
    return {
        scale,
        offset: [
            (vx + vw * 0.5) / scale - bounds[0] - bounds[2] * 0.5,
            (vy + vh * 0.5) / scale - bounds[1] - bounds[3] * 0.5
        ]
    };
}
function cameraAt({ anchor, startScale, startCentre: startCenter, targetCentre: targetCenter, target }, t) {
    const scale = startScale * (target.scale / startScale) ** t;
    return {
        scale,
        offset: [
            anchor[0] / scale - (startCenter[0] + (targetCenter[0] - startCenter[0]) * t),
            anchor[1] / scale - (startCenter[1] + (targetCenter[1] - startCenter[1]) * t)
        ]
    };
}
function easeInOutQuad(t) {
    return t < 0.5 ? 2 * t * t : -1 + (4 - 2 * t) * t;
}
function cloneState({ offset, scale }) {
    return {
        offset: [
            offset[0],
            offset[1]
        ],
        scale
    };
}
function statesEqual(a, b) {
    return a.scale === b.scale && a.offset[0] === b.offset[0] && a.offset[1] === b.offset[1];
}
function copyState(from, to) {
    to.scale = from.scale;
    to.offset[0] = from.offset[0];
    to.offset[1] = from.offset[1];
}
export function createBounds(objects, padding = 10) {
    const bounds = [
        Infinity,
        Infinity,
        -Infinity,
        -Infinity
    ];
    for (const obj of objects){
        const rect = obj.boundingRect;
        bounds[0] = Math.min(bounds[0], rect[0]);
        bounds[1] = Math.min(bounds[1], rect[1]);
        bounds[2] = Math.max(bounds[2], rect[0] + rect[2]);
        bounds[3] = Math.max(bounds[3], rect[1] + rect[3]);
    }
    if (!bounds.every((x)=>isFinite(x))) return null;
    return [
        bounds[0] - padding,
        bounds[1] - padding,
        bounds[2] - bounds[0] + 2 * padding,
        bounds[3] - bounds[1] + 2 * padding
    ];
}
export class WheelNavigation {
    zoom_speed = 1.1;
    pointer = new CanvasPointer();
    constructor(ds){
        this.ds = ds;
    }
    processMouseWheel(e, mouseWheelScroll) {
        let { scale } = this.ds;
        const isTrackpad = this.pointer.isTrackpadGesture(e);
        const isCtrlOrMacMeta = e.ctrlKey || e.metaKey && navigator.platform.includes('Mac');
        const isZoomModifier = isCtrlOrMacMeta && !e.altKey && !e.shiftKey;
        if (isZoomModifier || mouseWheelScroll === 'zoom') {
            if (isTrackpad) {
                scale *= 1 + e.deltaY * (1 - this.zoom_speed) * 0.18;
                this.ds.changeScale(scale, [
                    e.clientX,
                    e.clientY
                ], false);
            } else {
                if (e.deltaY < 0) {
                    scale *= this.zoom_speed;
                } else if (e.deltaY > 0) {
                    scale *= 1 / this.zoom_speed;
                }
                this.ds.changeScale(scale, [
                    e.clientX,
                    e.clientY
                ]);
            }
        } else {
            const factor = isTrackpad ? 0.18 : 0.008_333;
            if (!isTrackpad && e.shiftKey && e.deltaX === 0) {
                this.ds.offset[0] -= e.deltaY * (1 + factor) * (1 / scale);
            } else {
                this.ds.offset[0] -= e.deltaX * (1 + factor) * (1 / scale);
                this.ds.offset[1] -= e.deltaY * (1 + factor) * (1 / scale);
            }
        }
        e.preventDefault();
    }
    dispose() {
        this.pointer.dispose();
    }
}
