// SPDX-License-Identifier: AGPL-3.0-only
import { controlLink, projection } from './control.mjs';
import { esc, icon } from '../console/ui.mjs';
import { panel as layout, command } from './view.mjs';

const deviceId = /^[A-Za-z0-9_-]{16}$/;
const safeOrigin = value=>{
  try {
    const u=new URL(value);
    return value===u.origin && value.length<=200 && (u.protocol==='https:' ||
      (u.protocol==='http:' && u.hostname==='127.0.0.1'));
  } catch { return false; }
};

// No third-party hosting or image request. Keep the invite in memory only.
export async function paintInvite(canvas,url) {
  const {QrCode}=await import('../../third_party/nayuki/qrcodegen.js');
  const code=QrCode.encodeText(url,QrCode.Ecc.MEDIUM);
  const step=6;
  canvas.width=canvas.height=(code.size+8)*step;
  const ctx=canvas.getContext('2d');
  ctx.fillStyle='#fff';
  ctx.fillRect(0,0,canvas.width,canvas.height);
  ctx.fillStyle='#101519';
  for(let y=0;y<code.size;y++) for(let x=0;x<code.size;x++)
    if (code.getModule(x,y)) ctx.fillRect((4+x)*step,(4+y)*step,step,step);
  canvas.dataset.painted='true';
}

export function mountRemote({model,panel,apply,show,post,state,render,editing}) {
  const text=(zh,en)=>model.lang==='zh'?zh:en;
  const send=data=>post('remote:'+JSON.stringify({...data,epoch}));
  const devices=new Map();
  let epoch=0, origin='', run=0, invite, pending, error=false, clock, watching=false, running=false;
  const link=controlLink({model,state,send,apply,editing});
  const valid=()=>model.inUse && !model.live && state.phase==='running';
  const open=()=>panel.open && panel.dataset.form==='remote';
  const watch=value=>{
    if (watching!==value) {
      watching=value;
      post('remote-watch:'+(value?'on':'off'));
    }
  };
  function clear(tellOwner=true) {
    if (run && tellOwner) send({type:'stop'});
    run=0;
    watch(false);
    devices.clear();
    invite=pending=null;
    link.receive('off');
    state.remoteLabel='';
    clearInterval(clock);
  }
  function refresh() {
    state.remoteLabel = !run ? '' : pending ? text('待确认','Review') :
      text('手机','Phone')+(devices.size?' · '+devices.size:'');
    if (open()) draw();
    render();
  }
  function draw() {
    clearInterval(clock);
    const local=origin.startsWith('http:');
    const url=`<small class="remote-origin">${esc(origin)}</small>`;
    const title=icon('phone')+model.t('phoneTitle');
    const start=text('生成配对码','Create invite');
    const about=text('电脑保留设备和接线权限。已配对设备可查看通道名和电平，只有你勾选的通道可以静音或调节增益。停止混音即撤销。',
      'Paired devices see assigned channel names and meters. Select channels to enable mute and gain. Stop the mix to revoke all access.');
    const caution=local ? text('本机演练 · 仅限这台电脑的浏览器。手机接入需使用 HTTPS 局域网启动选项。',
      'Loopback rehearsal · Use a browser on this PC. For a phone, launch with LAN HTTPS options.') :
      text('仅在可信网络上开启。若手机提示证书错误，请停止配对。','Use a trusted network. Stop pairing if the phone shows a certificate warning.');
    let body='',actions='';
    if (!origin) {
      body=`<h3>${text('当前未运行远控服务','The remote companion is off')}</h3><p>${text(
        '使用便携包内的 Start-Remote.cmd 启动本机演练。局域网扫码需要 Node.js 24 以及手机信任的 HTTPS 证书。详见 docs/remote.zh-CN.md。',
        'Use Start-Remote.cmd in the portable folder for a local rehearsal. LAN mode requires Node.js 24 and a certificate trusted by the phone. See docs/remote.md.')}</p>`;
    } else if (!valid()) {
      body=`<p>${text('先在电脑上启动混音或采访演练。此时未监听端口。','Start a mix or Interview first. No port is listening.')}</p>${url}`;
    } else if (!run) {
      body=`<h3>${text('允许本次混音使用遥控','Share controls for this run')}</h3>${url}<p>${about}</p>
        <p class="remote-hint">${caution}</p>${error?'<p class="warning">'+text('无法监听所选地址，请核对网卡和端口。','Cannot listen on this address. Check the adapter and port.')+'</p>':''}`;
      actions=command('remote-start','phone',start,'class="primary"');
    } else {
      if (pending) {
        const rows=projection(model,state).rows;
        body=`<div class="remote-verify"><div><small>${text('核对手机与电脑上的数字','Match both screens')}</small>
          <strong dir="auto">${esc(pending.name)}</strong></div>
          <b>${esc(pending.code)}</b><time></time></div>
          <p>${about}</p>
          <fieldset><legend>${text('勾选允许调节的通道，默认只读','Allow edits on these channels · Read-only by default')}</legend>
          ${rows.map(row=>`<label><input type="checkbox" data-grant="${row.id}">
            <small>${row.tag}</small><span dir="auto">${esc(row.label)}</span></label>`).join('')}</fieldset>
          <div class="remote-choices">${command('remote-deny','close',text('拒绝','Deny'))}
          ${command('remote-approve','check',text('数字一致，允许配对','Codes match · Approve'),'class="primary"')}</div>`;
      } else if (invite) {
        body=`<div class="remote-qr"><canvas aria-label="${text('一次性配对二维码','One-time pairing QR code')}"></canvas>
          <div><h3>${text('扫码配对','Scan to pair')} <time></time></h3><p>${caution}</p>${url}
          <details><summary>${text('手动输入邀请码','Enter invite manually')}</summary>
            <code>${esc(invite.url.split('#')[1])}</code></details></div></div>`;
      } else if (!devices.size) body=`<p>${text('正在准备配对…','Preparing invite…')}</p>`;
      if (devices.size) {
        body+=`<h3>${text('已授权','Paired')} · ${devices.size} / 4</h3>`;
        for (const [id,entry] of devices) {
          const tags=projection(model,state).rows.filter(r=>entry.ids.has(r.id)).map(r=>r.tag);
          body+=`<div class="remote-client"><div><strong dir="auto">${esc(entry.name)}</strong>
            <small>${tags.join(' · ')||text('只读','Read only')}</small></div>
            ${command('remote-revoke','close',text('撤销','Revoke'),'data-id="'+id+'"')}</div>`;
        }
      }
      actions=command('remote-stop','stop',text('关闭遥控','End remote access'),'class="remote-stop"');
      if (!pending && devices.size<4 && (invite || devices.size)) actions+=command('remote-invite','plus',
        invite?text('更换邀请码','Replace invite'):text('添加设备','Add device'));
    }
    show('remote',layout(title,model.t,body,actions));
    if (invite && open()) {
      const canvas=panel.querySelector('canvas');
      if (canvas) paintInvite(canvas,invite.url).catch(()=>{canvas.hidden=true;});
    }
    const timer=panel.querySelector('time');
    if (timer) {
      const expires=(pending||invite).expires;
      const tick=()=>{
        if (!open()) { clearInterval(clock); return; }
        const left=Math.max(0,Math.ceil((expires-Date.now())/1000));
        timer.textContent=left+' s';
        if (!left) {
          clearInterval(clock);
          const accept=panel.querySelector('[data-action=remote-approve]');
          if (accept) accept.disabled=true;
          const qr=panel.querySelector('.remote-qr');
          if (qr) qr.textContent=text('邀请码已过期','Invite expired');
        }
      };
      clock=setInterval(tick,1000);
      tick();
    }
  }
  function handle(key,id) {
    if (key==='remote' && !model.live) { draw(); return true; }
    if (!key?.startsWith('remote-')) return false;
    if (!open() || !origin || !valid()) return true;
    if (key==='remote-start' && !run) {
      epoch++;
      run=state.run;
      error=false;
      send({type:'start',run});
      link.receive('ready');
    } else if (key==='remote-stop') clear();
    else if (key==='remote-invite' && run && !pending && devices.size<4) {
      invite=null;
      send({type:'invite'});
    } else if (key==='remote-revoke' && devices.has(id)) {
      devices.delete(id);
      watch(Boolean(devices.size));
      send({type:'revoke',device:id});
    } else if (pending && (key==='remote-deny' || key==='remote-approve')) {
      const {device,name,expires}=pending;
      pending=null;
      if (key==='remote-approve' && Date.now()<expires) {
        const ids=[...panel.querySelectorAll('[data-grant]:checked')].map(box=>box.dataset.grant);
        devices.set(device,{name,ids:new Set(ids),seq:0});
        send({type:'approve',run,device,ids});
        watch(true);
      } else send({type:'revoke',device});
    }
    refresh();
    return true;
  }
  function receive(raw) {
    if (raw==='attached') { send({type:'ready'}); return; }
    if (raw==='detached') { origin=''; clear(false); refresh(); return; }
    let msg;
    try { msg=JSON.parse(raw); } catch { return; }
    if (!msg || typeof msg.type!=='string') return;
    if (msg.type==='configured' && !run && safeOrigin(msg.origin)) { origin=msg.origin; refresh(); return; }
    if (msg.epoch!==epoch) return;
    if (msg.type==='unavailable') { error=true; clear(false); refresh(); return; }
    if (!run || !origin) return;
    if (msg.type==='stopped') { clear(false); refresh(); return; }
    if (!valid() || run!==state.run) return;
    if (msg.type==='edit') {
      const {device,seq,revision,id,field,value,time}=msg;
      const entry=devices.get(device);
      let ok=false;
      if (entry?.ids.has(id) && id!==model.switching && !model.unavailable?.has(id) &&
          msg.run===run && Number.isSafeInteger(seq) && seq>entry.seq) {
        entry.seq=seq;
        ok=link.receive(JSON.stringify({revision,id,field,value,time}))===true;
      }
      send({type:'ack',device,seq,ok});
      return;
    }
    if (msg.type==='invitation' && !pending && typeof msg.url==='string' && msg.url.startsWith(origin+'/#') &&
        /^[\w-]{32}$/.test(msg.url.slice(origin.length+2)) && Number.isSafeInteger(msg.expires)) invite=msg;
    else if (msg.type==='expired') invite=null;
    else if (msg.type==='pending' && invite && !pending && deviceId.test(msg.device) &&
        typeof msg.name==='string' && msg.name.length<=32 && /^\d{6}$/.test(msg.code) && Number.isSafeInteger(msg.expires)) {
      invite=null;
      pending=msg;
    } else if (msg.type==='removed') {
      if (pending?.device===msg.device) pending=null;
      devices.delete(msg.device);
      watch(Boolean(devices.size));
    } else return;
    refresh();
  }
  return {handle,receive,meters(levels) { if (watching) link.meters(levels); },
    rebound(id) {
      if (!run) return;
      for (const [device,entry] of devices) if (entry.ids.has(id)) {
        devices.delete(device);
        send({type:'revoke',device});
      }
      watch(Boolean(devices.size));
      refresh();
    },
    sync() {
      const changed=running!==valid();
      running=valid();
      if (run && (!valid() || run!==state.run)) {
        clear();
        if (open()) draw();
      } else if (run) link.sync();
      else if (changed && open()) draw();
    }};
}
