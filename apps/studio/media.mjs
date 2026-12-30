// SPDX-License-Identifier: AGPL-3.0-only
import { name, tag } from '../console/ui.mjs';
import { trace } from '../../packages/routes/mix.mjs';
import { platform } from './host.mjs';
import { command, panel as frame } from './view.mjs';

export const mediaMessages = {
  mediaTitle:['媒体输入','Media input'],
  mediaSource:['播放器 · 本地文件或 HTTPS','Player · Local file or HTTPS'],
  mediaExplain:['先核对发送并启动混音，再从「媒体输入」选择音频。场景只保存播放器接线。','Review sends and start the mix, then open Media input to select audio. Scenes keep only the player routing.'],
  mediaFile:['选择本地文件并播放','Choose file and play'],
  mediaLink:['网络音频直链','Direct audio URL'],
  mediaDownload:['下载并播放','Download and play'],
  mediaPause:['暂停','Pause'], mediaResume:['继续播放','Resume'], mediaStop:['停止播放','Stop playback'],
  mediaWarning:['播放会进入已接通的输出和录音。关闭此面板会继续播放。停止混音会清除音源。','Playback feeds open outputs and recordings. Closing this panel keeps it playing. Stopping the mix clears the source.'],
  mediaFormats:['WAV、MP3、FLAC · 由系统解码。网络文件仅限 HTTPS，最大 32 MiB，下载后播放。不跟随跳转，不保存链接。','WAV, MP3 and FLAC via system codecs. HTTPS files up to 32 MiB play after download. No redirects or saved links.'],
  mediaInvalid:['请输入完整的 HTTPS 文件直链。请勿包含账号、密码、片段或端口。','Enter a direct HTTPS file URL without credentials, a fragment or a port.'],
  media_idle:['请选择音频','Choose audio'], media_loading:['正在载入…','Loading…'],
  media_playing:['播放中','Playing'], media_paused:['已暂停','Paused'], media_stopping:['正在停止…','Stopping…'],
  media_ended:['播放完毕','Finished'],
  media_failed:['载入失败，请检查文件格式、大小和网络连接。','Could not load. Check format, file size and connection.']
};

export function mediaUrl(value) {
  if (typeof value!=='string' || value.length>2048 || /[^!-~]|[\\@#]/.test(value)) return false;
  const host=/^https:\/\/([^/]+)\/.+/.exec(value)?.[1];
  return !!host && host.length<=253 && host.includes('.') && host.split('.').every(label=>
    /^[a-z0-9-]{1,63}$/i.test(label) && !label.startsWith('-') && !label.endsWith('-'));
}

export function mountMedia({model,state,panel,show,close,post}) {
  const find=selector=>panel.querySelector(selector);
  const slot=()=>model.mix.inputs.findIndex(item=>item.target==='m:player')+1;
  const visible=()=>panel.open && panel.dataset.form==='media';
  const running=()=>platform.name==='windows' && !model.live && !model.mix.probe &&
    model.inUse && state.phase==='running' && !!slot();
  let phase='idle', seconds=0;
  function routes() {
    if (!visible() || !running()) return;
    const label=find('[data-media-routes]');
    if (!label) return;
    const input=model.mix.inputs[slot()-1];
    const open=trace(model.mix).filter(p=>p.input===input && p.open && !model.unavailable?.has(p.bus.id));
    const line=open.map(p=>tag(p.bus)).join(' · ') || model.t('unconnected');
    if (label.textContent!==line) label.textContent=line;
  }
  function refresh() {
    if (!visible() || !running() || !find('[data-media-status]')) return;
    const editable=['idle','ended','failed'].includes(phase);
    const paused=phase==='paused', playing=phase==='playing';
    find('[data-media-status]').textContent=model.t('media_'+phase);
    find('[data-media-time]').textContent=Math.floor(seconds/60)+':'+String(seconds%60).padStart(2,'0');
    find('[data-media-choose]').hidden=!editable;
    find('[data-action=media-pause]').hidden=!playing;
    find('[data-action=media-resume]').hidden=!paused;
    const stop=find('[data-action=media-stop]');
    stop.hidden=editable;
    stop.disabled=phase==='stopping';
  }
  function open() {
    const {mix,t}=model;
    if (platform.name!=='windows' || model.live || mix.probe || !slot()) return;
    const item=mix.inputs[slot()-1];
    const title=t('mediaTitle')+' · '+tag(item)+' · '+name(item,t);
    if (!running()) {
      show('media',frame(title,t,`<p>${t('mediaExplain')}</p><p>${t('mediaFormats')}</p>`));
      return;
    }
    show('media',frame(title,t,`
      <p>${t('destinations')}　<strong data-media-routes></strong></p>
      <div class="media-transport">
        <strong data-media-time></strong><span data-media-status role="status"></span>
        <button type="button" data-action="media-pause">${t('mediaPause')}</button>
        ${command('media-resume','play',t('mediaResume'),'class="primary"')}
        ${command('media-stop','stop',t('mediaStop'))}
      </div>
      <p>${t('mediaWarning')}</p>
      <div data-media-choose>
        ${command('media-file','music',t('mediaFile'),'class="primary"')}
        <label for="media-link">${t('mediaLink')}</label>
        <div class="media-link">
          <input id="media-link" type="url" dir="ltr" autocomplete="off" spellcheck="false" maxlength="2048" placeholder="https://…">
          ${command('media-url','import',t('mediaDownload'))}
        </div>
        <p>${t('mediaFormats')}</p>
      </div>`));
    refresh();
    routes();
  }
  function handle(key) {
    if (key==='media-player') { open(); return true; }
    if (!['media-file','media-url','media-pause','media-resume','media-stop'].includes(key)) return false;
    if (!visible() || !running()) return true;
    const op=key.slice(6);
    const request={action:'media',op,run:state.run,slot:slot()};
    const input=find('#media-link'), error=find('#form-error');
    error.hidden=true;
    if (op==='url') {
      const url=input.value.trim();
      if (!mediaUrl(url)) {
        error.textContent=model.t('mediaInvalid');
        error.hidden=false;
        input.focus();
        return true;
      }
      request.url=url;
    }
    input.value='';
    post(request);
    return true;
  }
  function receive(data) {
    if (!running() || data.run!==state.run || data.slot!==slot() ||
        !Object.hasOwn(mediaMessages,'media_'+data.state) ||
        !Number.isSafeInteger(data.seconds) || data.seconds<0) return;
    phase=data.state;
    seconds=data.seconds;
    refresh();
  }
  function reset() {
    phase='idle';
    seconds=0;
    if (visible()) close();
  }
  return {handle,receive,reset,routes};
}
