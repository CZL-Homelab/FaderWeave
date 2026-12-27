// SPDX-License-Identifier: AGPL-3.0-only
// Rasterize the two strokes of our console mark into 32-bit Windows icon
// resources at build time. No browser, image converter or binary inputs.
function bitmap(n) {
  const scale = n * 4;
  const pixels = new Uint32Array(scale * scale);
  const stamp = (x, y, r, color, w = 0, h = 0) => {
    const unit = scale / 48;
    for (let iy = Math.max(0,Math.floor((y-r-h)*unit)); iy < Math.min(scale,(y+r+h)*unit); ++iy) {
      for (let ix = Math.max(0,Math.floor((x-r-w)*unit)); ix < Math.min(scale,(x+r+w)*unit); ++ix) {
        const dx = Math.max(0,Math.abs((ix+0.5)/unit-x)-w);
        const dy = Math.max(0,Math.abs((iy+0.5)/unit-y)-h);
        if (dx*dx + dy*dy <= r*r) pixels[iy*scale+ix] = color;
      }
    }
  };
  stamp(24,24,11,0xff141b20,12,12);
  const curve = (color, a, b, c, d) => {
    for (let i=0;i<=180;++i) {
      const t=i/180, u=1-t;
      const axis = j => 4 + u**3*a[j]+3*u*u*t*b[j]+3*u*t*t*c[j]+t**3*d[j];
      stamp(axis(0),axis(1),2.2,color);
    }
  };
  const green = 0xff63e1ba, purple = 0xffac9bfa;
  stamp(9,27,2.2,green,0,10);
  curve(green,[5,13],[5,9.6],[7.6,7],[11,7]);
  stamp(27,11,2.2,green,12);
  stamp(15.5,25,2.2,green,6.5);
  curve(green,[18,21],[29,21],[25,7],[35,7]);
  curve(purple,[5,7],[25,7],[15,33],[35,33]);
  stamp(24,31.5,2.2,purple,0,5.5);
  for (const [x,y,color] of [[9,30,0xffabffe1],[24,32,0xffe0d8ff]]) {
    stamp(x,y,1.8,0xff101316,3.3,1.4);
    stamp(x,y,1.2,color,2.9,1.1);
  }
  const buffer = Buffer.alloc(40 + n*n*4 + Math.ceil(n/32)*4*n);
  const view = new DataView(buffer.buffer,buffer.byteOffset);
  view.setUint32(0,40,true);
  view.setUint32(4,n,true);
  view.setUint32(8,2*n,true);
  view.setUint16(12,1,true);
  view.setUint16(14,32,true);
  view.setUint32(20,n*n*4,true);
  for (let y=0;y<n;++y) for (let x=0;x<n;++x) {
    const offset = 40 + ((n-1-y)*n+x)*4;
    const channels = [0,0,0];
    let count = 0;
    for (let i=0;i<16;++i) {
      const pixel = pixels[(y*4+(i>>2))*scale+x*4+(i&3)];
      if (!pixel) continue;
      for (let j=0;j<3;++j) channels[j] += (pixel >>> (8*j)) & 255;
      ++count;
    }
    for (let j=0;j<3;++j) buffer[offset+j] = Math.round(channels[j]/(count || 1));
    buffer[offset+3] = Math.round(255*count/16);
  }
  return buffer;
}

export function buildIcon() {
  const sizes = [16,20,24,32,40,48,64,96,128,256];
  const directory = Buffer.alloc(6 + sizes.length*16);
  directory.writeUInt16LE(1,2);
  directory.writeUInt16LE(sizes.length,4);
  let offset = directory.length;
  const bodies = sizes.map((n,i) => {
    const bytes = bitmap(n);
    const entry = 6+i*16;
    directory[entry] = directory[entry+1] = n & 255;
    directory.writeUInt16LE(1,entry+4);
    directory.writeUInt16LE(32,entry+6);
    directory.writeUInt32LE(bytes.length,entry+8);
    directory.writeUInt32LE(offset,entry+12);
    offset += bytes.length;
    return bytes;
  });
  return Buffer.concat([directory,...bodies]);
}
