// SPDX-License-Identifier: AGPL-3.0-only
import test from 'node:test';
import assert from 'node:assert/strict';
import { inflateSync } from 'node:zlib';
import { buildIcon, trayIcons } from '../scripts/desktop-icon.mjs';

function entry(icon, size) {
  for (let i=0; i<icon.readUInt16LE(4); ++i) {
    const pos = 6+16*i;
    if (icon[pos]!==size || icon[pos+1]!==size) continue;
    const offset = icon.readUInt32LE(pos+12);
    return icon.subarray(offset, offset + icon.readUInt32LE(pos+8));
  }
  assert.fail('Missing '+size+'px image');
}

// Our tray encoder writes one unfiltered RGBA IDAT. Compare it with the
// bottom-up application DIB without relying on a shell, GUI or system DPI.
function pixels(icon, size) {
  const png = entry(icon,size);
  assert.equal(png.toString('ascii',37,41),'IDAT');
  const rows = inflateSync(png.subarray(41,41+png.readUInt32BE(33)));
  assert.equal(rows.length, size*(size*4+1));
  return (x,y)=>rows.readUInt32BE(y*(size*4+1)+1+x*4);
}

test('Tray badges preserve the app mark, with independent recording and mute corners', () => {
  const app = buildIcon(), variants = Object.fromEntries(trayIcons());
  for (const n of [16,24,32]) {
    const dib = entry(app,n);
    const base = (x,y)=>{
      const p = 40+4*((n-1-y)*n+x);
      return dib.readUIntLE(p,3)*256+dib[p+3];
    };
    const draw = Object.fromEntries(Object.entries(variants).map(([key,icon])=>[key,pixels(icon,n)]));
    const badge = {plain:base,muted:draw.muted,stopped:draw.stopped,failed:draw.failed};
    for (let y=0;y<n;++y) for (let x=0;x<n;++x) {
      const top = x>=Math.floor(n*0.7) && y<Math.ceil(n*0.3);
      const bottom = x>=Math.floor(n*0.6) && y>=Math.floor(n*0.6);
      if (!top) assert.equal(draw.plainRec(x,y),base(x,y));
      for (const [key,read] of Object.entries(badge)) {
        if (!bottom) assert.equal(read(x,y),base(x,y));
        assert.equal(draw[key+'Rec'](x,y), top ? draw.plainRec(x,y) : read(x,y));
      }
    }
    const pixel = (fn,x,y) => fn(Math.floor(x*n/48),Math.floor(y*n/48));
    const red = value => (value>>>24)>210 && (value>>>16&255)<110;
    for (const x of [34,44]) for (const y of [34,44]) assert.ok(red(pixel(draw.muted,x,y)));
    assert.ok(red(pixel(draw.muted,39,39)));
    assert.ok(!red(pixel(draw.muted,39,33)));
    assert.ok(red(pixel(draw.plainRec,41,7)));
    assert.equal(pixel(draw.stopped,40,40),0xe1e7f0ff);
    assert.equal(pixel(draw.failed,35,39),0xffbe45ff);
  }
});
