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

const choices={floor:[0,.25,.5],retain:[0,.5,.875],trim:[-12,0,6]};
const defaults={floor:.25,retain:.5,trim:0};

export function micSharingTrial(options={}) {
  if (!options || Object.getPrototypeOf(options)!==Object.prototype ||
      Object.keys(options).some(key=>!Object.hasOwn(choices,key) || !choices[key].includes(options[key])))
    throw RangeError('Invalid mic sharing setting');
  const {floor,retain,trim}={...defaults,...options};
  const minimum=floor*floor, scale=10**(trim/20);
  const detector=[0,0];
  const tones=[300,500].map(hz=>Float64Array.from({length:480},
    (_,n)=>Math.SQRT2*Math.sin(2*Math.PI*hz*n/48000)));
  return blocks.map(([id,a,b,muted])=>{
    const levels=[a,b*scale];
    if (muted!==undefined) levels[muted]=0;
    const before=tones.map((tone,i)=>rms(tone,levels[i]));
    // Immediate attack. Retain a fraction of the previous level each 10 ms.
    // A hard mute also removes that detector from competition immediately.
    for (let i=0;i<2;i++) detector[i]=i===muted?0:Math.max(before[i],detector[i]*retain);
    const [x,y]=detector;
    const gains=[1,1];
    if (x && y) {
      // The floor is a linear gain. Square it before limiting power shares.
      const share=Math.max(minimum,Math.min(1-minimum,x*x/(x*x+y*y)));
      gains[0]=Math.sqrt(share);
      gains[1]=Math.sqrt(1-share);
    }
    const after=tones.map((tone,i)=>rms(tone,levels[i]*gains[i]));
    return {id,before,after};
  });
}

const labels={
  zh:{note:'固定合成信号 · 每行 10 ms · 无声，不读取或改变演练通道',
    floor:'最低线性增益',retain:'每块保留的检测值',trim:'麦 2 输入增益',reset:'恢复示例默认值',
    heading:'每支麦克风的 RMS（dBFS） · 关闭 → 开启（变化 dB）',mic:'麦克风',scenario:'情景',
    solo:'单人',overlap:'同时讲话',quiet:'麦 2 轻声',pause:'同时停顿',muted:'麦 1 静音',reopen:'麦 1 重开'},
  en:{note:'Fixed synthetic tones · 10 ms per row · Silent, independent of the Interview channels',
    floor:'Minimum linear gain',retain:'Detector level kept per block',trim:'Mic 2 input gain',reset:'Reset example',
    heading:'Per-mic RMS (dBFS) · Off → On (change in dB)',mic:'Mic',scenario:'Scenario',
    solo:'One talker',overlap:'Overlap',quiet:'Quiet mic 2',pause:'Pause',muted:'Mic 1 muted',reopen:'Mic 1 reopened'}
};
const db=value=>value===0?'−∞':(20*Math.log10(value)).toFixed(1).replace('-','−');

function readings(rows,t) {
  return rows.map(({id,before,after})=>`<tr data-mic-block="${id}"><th scope="row">${t[id]}</th>${before.map((value,i)=>
    `<td>${db(value)} → ${db(after[i])}${value?` <b>(${db(after[i]/value)})</b>`:''}</td>`).join('')}</tr>`).join('');
}

export function sharingTable(rows,lang,settings=defaults) {
  const t=labels[lang];
  const option=(key,n)=>key==='trim'?(n>0?'+':'')+n+' dB':n*100+'%';
  return `<div data-mic-sharing><small>${t.note}</small>
    <div class="sharing-settings">${Object.entries(choices).map(([key,values])=>
      `<label>${t[key]}<select data-mic-${key}>${values.map(n=>
        `<option value="${n}" ${settings[key]===n?'selected':''}>${option(key,n)}</option>`).join('')}</select></label>`).join('')}
      <button type="button" data-mic-reset>${t.reset}</button></div>
    <table><caption>${t.heading}</caption>
      <thead><tr><th scope="col">${t.scenario}</th><th scope="col">${t.mic} 1</th><th scope="col">${t.mic} 2</th></tr></thead>
      <tbody>${readings(rows,t)}</tbody>
    </table></div>`;
}

// One open example owns its settings and six rows. Meter and language changes
// can replace its DOM without running the detector again or touching the mix.
export function sharingExample(active) {
  let settings=defaults, rows=micSharingTrial();
  return (root,lang)=>{
    root.insertAdjacentHTML('beforeend',sharingTable(rows,lang,settings));
    const panel=root.querySelector('[data-mic-sharing]');
    const controls=Object.keys(choices).map(key=>[key,panel.querySelector('[data-mic-'+key+']')]);
    function update(next) {
      if (!panel.isConnected) return;
      const refresh=active() && !document.hidden;
      if (refresh) settings=next;
      for (const [key,picker] of controls) picker.value=String(settings[key]);
      if (!refresh) return;
      rows=micSharingTrial(settings);
      panel.querySelector('tbody').innerHTML=readings(rows,labels[lang]);
    }
    for (const [key,picker] of controls) picker.onchange=event=>{
      event.stopPropagation();
      const value=choices[key].find(n=>String(n)===picker.value);
      if (value===undefined) picker.value=String(settings[key]);
      else update({...settings,[key]:value});
    };
    panel.querySelector('[data-mic-reset]').onclick=()=>update(defaults);
  };
}
