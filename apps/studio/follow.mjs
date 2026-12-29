// SPDX-License-Identifier: AGPL-3.0-only
import { esc, name, tag } from '../console/ui.mjs';
import { platform } from './host.mjs';

export const followMessages = {
  appTitle:['跟随应用','Follow app'],
  appNote:['只在本轮混音有效。允许重启后接回同一程序的唯一可信实例及子进程。应用仍会正常播放。取消会停止跟随及接回的采集。','For this run only. Allow the same program’s unique verified instance and its children to return. Original playback continues. Cancel ends follow and any replacement capture.'],
  appReady:['请在 Windows 分配一个正在播放的应用，再复核并开始混音。','On Windows assign a playing app, review and start the mix.'],
  appEnable:['允许本轮跟随','Allow for this run'], appStop:['取消跟随','Cancel follow'],
  appFind:['查找并复核','Find and review'], appPick:['仅接回此次','Reconnect once'],
  appOnce:['仅此次接回 · 下次退出后静候','Reconnected once · wait on next exit'],
  appOnceNote:['选择“仅接回此次”后自动跟随将关闭。','Reconnecting once turns off automatic follow.'],
  appAuth:['已授权','Allowed'], appPaused:['等待应用 · 点此复核','App waiting · review'],
  app_original:['原实例','Original instance'], app_waiting:['原实例已退出，此路静候','App exited · this input is waiting'],
  app_search:['正在核验实例…','Verifying instance…'], app_returned:['已接回 · 保留原通道设置','Reconnected · strip settings retained'],
  app_review:['请复核实例，再选择一项。','Review and select one instance.'],
  app_denied:['无法打开应用。检查权限后重试。','Could not open app. Check access and retry.'],
  app_missing:['找不到可信的同一程序。请启动播放并重新查找。','No verified match. Start playback and search again.'],
  app_identity:['无法验证程序身份，请停止后重选。','Identity unavailable. Stop and reassign.'],
  app_overlap:['其他应用或桌面回环可能重复采集。请停止后仅保留一个应用且不使用回环。','Other app or desktop capture can overlap. Stop and keep one app without loopback.']
};

export function mountFollow({model,state,panel,post,render}) {
  const apps = () => model.mix.inputs.flatMap((item,i)=>item.target?.startsWith('a:') ? [{item,i}] : []);
  function open() {
    const {t} = model;
    const rows = apps().map(({item,i})=>{
      const data = state.apps?.[i];
      if (!data || state.phase!=='running') return '';
      const button = (op,key)=>`<button data-action="follow-${op}" data-id="${i}">${t(key)}</button>`;
      const blocked = ['overlap','identity'].includes(data.state);
      const buttons = blocked ? '' :
        (data.enabled || ['returned','search','review'].includes(data.state) ? button('cancel','appStop') : button('enable','appEnable')) +
        (data.waiting && data.state!=='search' ? button('scan','appFind') : '');
      const review = !data.choices.length ? '' : `<select aria-label="${t('appTitle')}" data-review="${i}">
        ${data.choices.map((title,k)=>`<option value="${k+1}">${esc(title)}</option>`).join('')}</select>${button('pick','appPick')}`;
      return `<h3>${tag(item)} · ${name(item,t)}</h3><small>${t('app_original')} · ${esc(item.src)}</small>
        <p role="status" class="${data.waiting?'blocked':''}">${data.enabled?t('appAuth')+' · ':''}${t(data.state==='returned' && !data.enabled?'appOnce':'app_'+data.state)}</p>
        ${data.enabled && data.choices.length?'<p>'+t('appOnceNote')+'</p>':''}
        <div class="signal-actions">${buttons}${review}</div>`;
    }).join('');
    panel.querySelector('.signal-page').innerHTML = `<p>${t('appNote')}</p>${rows || '<p>'+t('appReady')+'</p>'}`;
  }
  function handle(key,id) {
    if (!key.startsWith('follow-') || state.phase!=='running') return false;
    const data = state.apps?.[id];
    if (!data) return true;
    const op = key.slice(7);
    const request = {action:'application',run:state.run,slot:Number(id)+1,op};
    if (op==='pick') {
      request.review = data.review;
      request.choice = Number(panel.querySelector('[data-review="'+id+'"]').value);
    }
    post(request);
    return true;
  }
  function receive(data) {
    if (platform.name!=='windows' || state.phase!=='running' || data.run!==state.run ||
        !apps().some(({i})=>i+1===data.slot) || !Object.hasOwn(followMessages,'app_'+data.state)) return;
    state.apps ??= {};
    state.apps[data.slot-1] = data;
    const waiting = Object.values(state.apps).some(value=>value.waiting);
    const changed = waiting !== Boolean(state.appWaiting);
    state.appWaiting = waiting;
    if (changed) render();
  }
  return {open,handle,receive};
}
