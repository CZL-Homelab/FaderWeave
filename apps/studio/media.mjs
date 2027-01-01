// SPDX-License-Identifier: AGPL-3.0-only
import { name, tag } from '../console/ui.mjs';
import { trace } from '../../packages/routes/mix.mjs';
import { directLinkIssue } from '../../packages/routes/media-source.mjs';
import { platform } from './host.mjs';
import { command, panel as frame } from './view.mjs';

export const mediaMessages = {
  mediaTitle:['媒体输入','Media input'],
  mediaSource:['播放器 · 本地文件或 HTTPS','Player · Local file or HTTPS'],
  mediaExplain:['先核对发送并启动混音，再从「媒体输入」选择音频。场景只保存播放器接线。','Review sends and start the mix, then open Media input to select audio. Scenes keep only the player routing.'],
  mediaFile:['选择本地文件并播放','Choose file and play'],
  mediaLocal:['本地文件','Local file'],
  mediaLocalHint:['在本机文件选择器中确认播放，由 Windows 解码 WAV、MP3 或 FLAC。',
    'Confirm playback in the desktop file picker. Windows decodes WAV, MP3 or FLAC.'],
  mediaLinkHint:['在本机确认主机名后下载。单个文件最大 32 MiB，限时 60 秒，不跟随跳转。',
    'Approve the host on this desktop before download. One file, up to 32 MiB in 60 seconds, with no redirects.'],
  mediaLink:['网络音频直链','Direct audio URL'],
  mediaDownload:['下载并播放','Download and play'],
  mediaPause:['暂停','Pause'], mediaResume:['继续播放','Resume'], mediaStop:['停止播放','Stop playback'],
  mediaWarning:['播放会进入已接通的输出和录音。关闭此面板会继续播放。停止混音会清除音源。','Playback feeds open outputs and recordings. Closing this panel keeps it playing. Stopping the mix clears the source.'],
  mediaFormats:['WAV、MP3、FLAC · 由系统解码。网络文件仅限 HTTPS，最大 32 MiB，下载后播放。不跟随跳转，不保存链接。','WAV, MP3 and FLAC via system codecs. HTTPS files up to 32 MiB play after download. No redirects or saved links.'],
  mediaLink_missing:['请输入 HTTPS 音频直链。','Enter a direct HTTPS audio link.'],
  mediaLink_length:['链接过长，请使用不超过 2,048 个字符的直链。','Use a direct link of 2,048 characters or fewer.'],
  mediaLink_scheme:['仅接受 HTTPS 直链。本地音频请用文件选择器。','Use an HTTPS link. For local audio, use the file picker.'],
  mediaLink_characters:['请用可打印的 ASCII 链接，移除空格、反斜杠、账号和片段标记（@、#）。',
    'Use printable ASCII without spaces, backslashes, credentials, @ or #.'],
  mediaLink_port:['请移除端口号，使用 HTTPS 默认端口。','Remove the port number to use the default HTTPS port.'],
  mediaLink_host:['请检查主机名，使用完整域名。','Check the host name and use a complete domain name.'],
  mediaLink_path:['请在主机名后提供音频文件路径。','Include the audio file path after the host name.'],
  media_idle:['请选择音频','Choose audio'], media_loading:['正在载入…','Loading…'],
  media_playing:['播放中','Playing'], media_paused:['已暂停','Paused'], media_stopping:['正在停止…','Stopping…'],
  media_ended:['播放完毕','Finished'],
  media_failed:['载入失败，请检查文件格式、大小和网络连接。','Could not load. Check format, file size and connection.']
};

export function mediaUrl(value) {
  return !directLinkIssue(value);
}

export function mountMedia({model,state,panel,show,close,post}) {
  const {player}=platform;
  const find=selector=>panel.querySelector(selector);
  const slot=()=>player?model.mix.inputs.findIndex(item=>item.target===player.id)+1:0;
  const visible=()=>panel.open && panel.dataset.form==='media';
  const running=()=>!model.live && !model.mix.probe &&
    model.inUse && state.phase==='running' && !!slot();
  let phase='idle', seconds=0;
  const canChoose=()=>['idle','ended','failed'].includes(phase);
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
    const editable=canChoose();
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
    if (model.live || mix.probe || !slot()) return;
    const item=mix.inputs[slot()-1];
    const title=t('mediaTitle')+' · '+tag(item)+' · '+name(item,t);
    if (!running()) {
      show('media',frame(title,t,`<p>${t('mediaExplain')}</p>
        <dl class="media-sources">
          ${player.file?`<div data-media-source="file"><dt>${t('mediaLocal')}</dt><dd>${t('mediaLocalHint')}</dd></div>`:''}
          ${player.https?`<div data-media-source="https"><dt>${t('mediaLink')}</dt><dd>${t('mediaLinkHint')}</dd></div>`:''}
        </dl>`));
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
        ${player.file?command('media-file','music',t('mediaFile'),'class="primary"'):''}
        ${player.https?`<label for="media-link">${t('mediaLink')}</label>
        <div class="media-link">
          <input id="media-link" type="url" dir="ltr" autocomplete="off" spellcheck="false" maxlength="2049"
            aria-describedby="form-error" placeholder="https://…">
          ${command('media-url','import',t('mediaDownload'))}
        </div>
        <p>${t('mediaFormats')}</p>`:''}
      </div>`));
    const input=find('#media-link');
    if (input) input.oninput=()=>{
      input.removeAttribute('aria-invalid');
      const error=find('#form-error');
      error.hidden=true;
      error.textContent='';
    };
    refresh();
    routes();
  }
  function handle(key) {
    if (key==='media-player') { open(); return true; }
    if (!['media-file','media-url','media-pause','media-resume','media-stop'].includes(key)) return false;
    if (!visible() || !running() || !find('[data-media-status]')) return true;
    const op=key.slice(6);
    if (op==='file' && (!player.file || !canChoose())) return true;
    if (op==='url' && (!player.https || !canChoose())) return true;
    const request={action:'media',op,run:state.run,slot:slot()};
    const input=find('#media-link'), error=find('#form-error');
    error.hidden=true;
    error.textContent='';
    if (op==='url') {
      // One extra character lets a long paste fail instead of submitting
      // a silently clipped 2048-character prefix to the approval dialog.
      const url=input.value.length>2048?input.value:input.value.trim();
      const issue=directLinkIssue(url);
      if (issue) {
        error.textContent=model.t('mediaLink_'+issue);
        error.hidden=false;
        input.setAttribute('aria-invalid','true');
        input.focus();
        return true;
      }
      request.url=url;
    }
    if (input) {
      input.value='';
      input.removeAttribute('aria-invalid');
    }
    post(request);
    return true;
  }
  function receive(data) {
    if (!running() || data.run!==state.run || data.slot!==slot() || typeof data.state!=='string' ||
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
