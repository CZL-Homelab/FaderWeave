// SPDX-License-Identifier: AGPL-3.0-only
// Two synthetic local microphones. No Studio slots, sample ingress or audio output.
// Each row is one successive 10 ms block, including a strong muted first input.
const blocks = [
  ['solo',.2,0], ['overlap',.2,.2], ['quiet',.4,.02],
  ['pause',0,0], ['muted',.6,.08,0], ['reopen',.03,.035]
];

function rms(samples,gain=1) {
  let energy=0;
  for (const sample of samples) energy+=(sample*gain)**2;
  return Math.sqrt(energy/samples.length);
}

export function micSharingTrial() {
  const detector=[0,0];
  const tones=[300,500].map(hz=>Float64Array.from({length:480},
    (_,n)=>Math.SQRT2*Math.sin(2*Math.PI*hz*n/48000)));
  return blocks.map(([id,a,b,muted])=>{
    const levels=[a,b];
    if (muted!==undefined) levels[muted]=0;
    const before=tones.map((tone,i)=>rms(tone,levels[i]));
    // Immediate attack, half the previous level per block on release.
    // A hard mute also removes that detector from competition immediately.
    for (let i=0;i<2;i++) detector[i]=i===muted?0:Math.max(before[i],detector[i]/2);
    const [x,y]=detector;
    const gains=[1,1];
    if (x && y) {
      // Split power, reserving at least one quarter of each mic's linear gain.
      const share=Math.max(1/16,Math.min(15/16,x*x/(x*x+y*y)));
      gains[0]=Math.sqrt(share);
      gains[1]=Math.sqrt(1-share);
    }
    const after=tones.map((tone,i)=>rms(tone,levels[i]*gains[i]));
    return {id,before,after};
  });
}

const labels={
  zh:{note:'固定合成信号 · 每行 10 ms · 无声，不读取或改变演练通道',
    heading:'每支麦克风的 RMS（dBFS） · 关闭 → 开启（变化 dB）',mic:'麦克风',scenario:'情景',
    solo:'单人',overlap:'同时讲话',quiet:'麦 2 轻声',pause:'同时停顿',muted:'麦 1 静音',reopen:'麦 1 重开'},
  en:{note:'Fixed synthetic tones · 10 ms per row · Silent, independent of the Interview channels',
    heading:'Per-mic RMS (dBFS) · Off → On (change in dB)',mic:'Mic',scenario:'Scenario',
    solo:'One talker',overlap:'Overlap',quiet:'Quiet mic 2',pause:'Pause',muted:'Mic 1 muted',reopen:'Mic 1 reopened'}
};
const db=value=>value===0?'−∞':(20*Math.log10(value)).toFixed(1).replace('-','−');

export function sharingTable(rows,lang) {
  const t=labels[lang];
  return `<div data-mic-sharing><small>${t.note}</small>
    <table><caption>${t.heading}</caption>
      <thead><tr><th scope="col">${t.scenario}</th><th scope="col">${t.mic} 1</th><th scope="col">${t.mic} 2</th></tr></thead>
      <tbody>${rows.map(({id,before,after})=>`<tr data-mic-block="${id}"><th scope="row">${t[id]}</th>${before.map((value,i)=>
        `<td>${db(value)} → ${db(after[i])}${value?` <b>(${db(after[i]/value)})</b>`:''}</td>`).join('')}</tr>`).join('')}</tbody>
    </table></div>`;
}
