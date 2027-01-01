// SPDX-License-Identifier: AGPL-3.0-only
import { btn, db, esc, icon, name, tag, utilities } from '../console/ui.mjs';
import { channels, trace } from '../../packages/routes/mix.mjs';
import { limits } from '../../packages/routes/studio.mjs';
import { returnsToSelf } from './interview.mjs';
import { platform } from './host.mjs';

export const command = (action, glyph, label, attrs = '') =>
  `<button type="button" data-action="${action}" ${attrs}>${icon(glyph,16)}${label}</button>`;
export const saveLabel = t => icon('save',16) + t('save');

export function tools({ t, lang, live, inUse, mix }, state) {
  const mode = live ? command('leave-hydra','next',t('returnStudio'),'class="observe"') :
    inUse ? `<span class="mode ${mix.probe ? 'testing' : ''}"><i class="dot"></i>${t(mix.probe ? 'silent' : state.phase)}</span>` :
      platform.hydra ? command('hydra','link','Hydra','class="observe" title="' + t('hydra') + '"') : '';
  const imports = !inUse && !live ? btn('import-vm','import','Voicemeeter · '+t('importXml'),t('importXml')) : '';
  const deck = !live ? btn('deck','deck',t('deckTip'),t('deck')) : '';
  const interview = !live && !inUse ? btn('rehearse','mic',t('demoInterview'),t('rehearse')) : '';
  const remote = live || !platform.remote ? '' : btn('remote','phone',t('phoneTitle'),state.remoteLabel || t('phone'),
    `data-enabled="${Boolean(state.remoteLabel)}"`);
  return interview + remote + deck + imports + mode + utilities(t,lang);
}

export function toolbar({ t, mix, inUse, past, future, dirty, switching, strips }, state) {
  const title = mix.rehearsal ? t('rehearse') : mix.probe ? t('silent') : state.title || t('fresh');
  const scene = `<button type="button" class="library" data-action="scenes" title="${t('scenes')}" ${inUse ? 'disabled' : ''}>
    ${icon('layers',18)}<strong>${esc(title)}</strong>${dirty && !mix.probe ? '<i class="changed"></i>' : ''}${inUse ? '' : icon('down',14)}</button>`;
  return `<div class="scene-line">${scene}
      ${!mix.probe ? btn('save','save',t('save') + ' · Ctrl+S','',switching?'disabled':'') : ''}
      <i class="separator"></i>
      ${btn('undo','undo',t('undo'),'',!switching && past.length ? '' : 'disabled')}
      ${btn('redo','redo',t('redo'),'',!switching && future.length ? '' : 'disabled')}
      ${strips?.button() ?? ''}</div>
    <div class="actions">
      ${platform.player && !mix.probe && mix.inputs.some(item=>item.target===platform.player.id)
        ? btn('media-player','music',t('mediaTitle'),t('mediaTitle')) : ''}
      ${btn('signals','pulse',t('signals')+' · '+t('pathTitle'),t('signals'))}
      ${strips?.classic ? btn('workflow','graph',t('workflowTitle'),t('workflows')) :
        btn('workflow','plus',t('addProcessor'),t('addProcessor'))}
      ${btn('macros','spark',t('macros'),t('macros') + (mix.macros?.length ? ' · ' + mix.macros.length : ''))}
      ${btn('matrix','matrix',t('matrix'),t('matrix'))}
      ${mix.probe ? '' : btn(inUse?'pick-device':'devices','cable',t('devices'),t('devices'))}
      <i class="separator"></i>
      ${inUse
        ? command('stop-engine','stop',t(mix.probe ? 'stopTest' : 'stop'), 'class="end-engine" title="' + t('emergency') + '"' + (state.phase === 'closing' ? ' disabled' : ''))
        : btn('probe','pulse',t('probeStart'),t('silent')) + command('run-audio','play',t('start'),'class="primary"')}
    </div>`;
}

export function processing(item, t, pick) {
  const keys = item.kind === 'input' ? ['highPass','gate','compressor','mono'] : ['mono','swap'];
  return `<div class="fx" role="group" aria-label="${t('effects')}">${keys.map(key =>
    `<button data-action="fx" data-id="${item.id}" data-fx="${key}" title="${key === 'gate' && item.gateParams ? item.gateParams.threshold + ' dB' : t(key + 'Tip')}" aria-pressed="${item[key]}">
      <i></i>${t(key)}</button>`).join('')}</div>` +
    (item.kind==='physicalOutput'
      ? command('listener-routes','pulse',t('byListener'),`data-id="${item.id}" class="pick-panel"`) : '') +
    (platform.player && item.target===platform.player.id
      ? command('media-player','music',t('mediaTitle'),'class="pick-panel"') : '') +
    (pick ? command('panel-pick','deck',t('pickPanel'),`data-id="${item.id}" class="pick-panel"`) : '');
}

export function notice(model, state) {
  const { t, mix, live, inUse } = model;
  if (live) return '';
  if (model.switching) return `<div class="guide" role="status">${t('swapChanging')}</div>`;
  if (state.swapError) {
    const item=channels(mix).find(row=>row.id===state.swapSlot);
    return `<div class="warning" role="alert"><b>${tag(item)}</b><span>${t(state.swapError)} ${t('swapRetry')}</span>
      ${command('pick-device','cable',t('devices'),'data-id="'+item.id+'"')}
      ${btn('dismiss-studio','close',t('close'))}</div>`;
  }
  if (model.unavailable?.size) {
    const lost=channels(mix).filter(item=>model.unavailable.has(item.id));
    return `<button class="warning" data-action="pick-device" data-id="${lost[0].id}">
      ${icon('alert',17)}<b>${lost.map(tag).join(' / ')}</b><span>${t('portLost')}</span></button>`;
  }
  if (state.error) {
    const slot = state.slot ? `<b>${esc(state.slot)}</b>` : '';
    return `<div class="warning">${icon('alert',18)}${slot}<span>${t(state.error)} ${esc(state.detail || '')}</span>
      ${btn('dismiss-studio','close',t('close'))}</div>`;
  }
  if (state.busy?.length || state.unassignedKeys) {
    return `<button class="warning" data-action="macros">${icon('alert',17)}
      <b>${esc(state.busy?.join(' · ') ?? '')}</b>${t(state.busy?.length ? 'keyConflict' : 'keyMissing')}</button>`;
  }
  if (state.appWaiting) return command('app-waiting','alert',t('appPaused'),'class="warning"');
  if (state.hold) return `<button class="guide" data-action="hold-status">${icon('mic',16)}
    ${tag(mix.inputs[state.hold.slot-1])} · ${t('holdTitle')}<b data-hold-status>${t(state.hold.label)}</b></button>`;
  if (mix.rehearsal) {
    const risks = returnsToSelf(mix);
    if (risks.length) return `<button class="warning" data-action="matrix">${icon('alert',17)}<span>${t('rehearsalRisk')}</span>
      <b>${risks.map(edge=>edge.id.replace(':',' → ').toUpperCase()).join(' · ')}</b></button>`;
  }
  if (mix.probe) return `<div class="guide trial">${icon('pulse',17)}<span>${t(mix.rehearsal ? 'rehearsalNote' : 'probeNote')}</span><kbd>F8</kbd></div>`;
  if (inUse) return '';
  if (!mix.inputs.some(item => item.target) || !mix.buses.some(item => item.target)) {
    return `<button data-action="devices" class="guide">${icon('cable',17)}<span>${t(mix.layout ? 'vmFirst' : 'first')}</span>
      <b>${t('devices')} ${icon('next',14)}</b></button>`;
  }
  if (!mix.edges.some(edge => edge.enabled)) {
    return `<button data-action="matrix" class="guide">${icon('link',17)}<span>${t('needSend')}</span>
      <b>${t('matrix')} ${icon('next',14)}</b></button>`;
  }
  return '';
}

export function footer({ t, mix, inUse }, state) {
  const status = inUse ? t(state.phase) : t('idle');
  const tag = mix.probe ? t('noDevice') : inUse ? platform.engine : t('privateHint');
  return `<span class="audio-state ${inUse ? 'on' : ''}"><i class="dot"></i>${status}</span>
    <span>${tag}　·　48 kHz${inUse && state.buffer ? '　·　' + state.buffer + ' smp' : ''}</span>
    <span id="limited" title="${t('ceiling')}" hidden></span>
    <span id="sync-count" hidden></span>
    ${state.globalCount ? `<span class="key-count">${t('globalKeys')} ${state.globalCount}</span>` : ''}
    ${inUse ? `<span class="keytip" title="${t('emergency')}">${t('trayHint')}</span>` : `<span class="keytip">${t('ceiling')}</span>`}`;
}

export const panel = (title, t, body, actions = '') =>
  `<div class="modal-title"><h2 id="panel-title">${title}</h2>${btn('cancel-panel','close',t('close'))}</div>
    ${body}<p id="form-error" role="alert" hidden></p>${actions ? `<div class="form-actions">${actions}</div>` : ''}`;

// These are display hints only. No slot, cable label or similarly named
// capture endpoint is a playback key. Never infer an external mixer patch.
export function endpointHints(catalog,t) {
  if (platform.name!=='windows') return {reference:'',hint:()=>''};
  const capture=catalog.filter(d=>d.key.startsWith('i:'));
  const names=new Map();
  const key=text=>text.normalize('NFKC').toLowerCase().trim();
  for (const d of capture) {
    const id=key(d.title);
    names.set(id,names.has(id)?null:d.title);
  }
  const reference=capture.length?`<details class="capture-reference"><summary>${t('captureList')} · ${capture.length}</summary>
    <p>${t('captureNote')}</p><ul>${capture.map(d=>`<li><bdi>${esc(d.title)}</bdi>${d.preferred?' · '+t('preferred'):''}</li>`).join('')}</ul></details>`:'';
  function hint(d) {
    if (!d?.key.startsWith('o:')) return '';
    const title=key(d.title);
    if (/^voicemeeter\s/.test(title)) return t('mixerPeer');
    if (!/^cable(?:-[a-d])? input(?:\s*\(|$)/.test(title)) return '';
    const peer=names.get(title.replace(' input',' output'));
    return peer?t('cablePeer')+' · '+peer:'';
  }
  return {reference,hint};
}

const groups = { i:'inputDevice', a:'processDevice', l:'loopDevice', m:'mediaTitle', o:'outDevice' };
function deviceOptions(item, catalog, t, hint) {
  const options = [];
  const available = catalog.some(entry => entry.key === item.target);
  options.push(`<option value="">${t('unassigned')}</option>`);
  if (item.target && !available) options.push(`<option disabled selected value="${esc(item.target)}">${t('missing')}</option>`);
  for (const prefix of item.kind === 'input' ? ['i','a','l','m'] : ['o']) {
    const entries = catalog.filter(entry => entry.key.startsWith(prefix + ':'));
    if (!entries.length) continue;
    options.push(`<optgroup label="${t(groups[prefix])}">${entries.map(entry =>
      `<option value="${esc(entry.key)}" ${item.target === entry.key ? 'selected' : ''}>${prefix === 'l' ? '↺ ' : ''}${esc(entry.title)}${hint(entry)?' · '+esc(hint(entry)):''}</option>`
    ).join('')}</optgroup>`);
  }
  return options.join('');
}

export function devicePanel(draft, catalog, t) {
  const {reference,hint}=endpointHints(catalog,t);
  const bank = (key, items, max) => `<div class="io-heading">
    <h3>${t(key)}</h3>
    <select data-size="${key}" aria-label="${t(key)}" ${draft.layout ? 'disabled' : ''}>${Array.from({length:max},(_,i) =>
      `<option ${i + 1 === items.length ? 'selected' : ''}>${i+1}</option>`).join('')}</select></div>
    ${key==='buses'?reference:''}
    <div class="io-bank">${items.map(item => {
      const strip = tag(item);
      return `<div class="io-row" data-slot="${item.id}" data-role="${item.role}">
        <b class="tag">${strip}</b>
        <input type="text" maxlength="40" autocomplete="off" spellcheck="false" aria-label="${strip} · ${t('channel')}"
          value="${esc(item.alias)}" placeholder="${esc(t(item.titleKey))}">
        <select title="${esc(catalog.find(d=>d.key===item.target)?.title || t('unassigned'))}" aria-label="${t('slotLabel')} ${strip} · ${t('endpoint')}">${deviceOptions(item,catalog,t,hint)}</select>
      </div>`;
    }).join('')}</div>`;
  return panel(t('configure'), t, `<p>${draft.layout ? t('vmFirst') : t('mapping')}</p>
    ${!catalog.length ? `<p class="warning">${t('emptyList')}</p>` : ''}
    ${bank('inputs',draft.inputs,limits.inputs)}
    ${catalog.some(item=>item.key==='m:player')?`<p>${t('mediaExplain')}</p>`:''}
    <p>${t('processInfo')} ${t('signalInfo')}</p>
    ${bank('buses',draft.buses,limits.outputs)}
    <p>${t('outputInfo')}</p>`,
    command('refresh-devices','reset',t('refresh'),'class="push"')
      + command('cancel-panel','close',t('cancel')) + command('apply-devices','check',t('done'),'class="primary"'));
}

export function reviewPanel(mix,t) {
  const paths = trace(mix);
  const review = item => `<div class="review-row" data-role="${item.role}">
    <b class="tag">${tag(item)}</b><strong>${name(item,t)}</strong><span dir="auto">${esc(item.src)}</span></div>`;
  const input = mix.inputs.filter(item => item.target);
  const caution = input.some(item => item.target.startsWith('l:')) ? t('signalInfo') : '';
  const duplicate = input.some(item => item.target.startsWith('a:')) ? t('appCaution') : '';
  return panel(t('review'), t,
    `<p>${t('startNote')}</p><h3>${t('captures')}</h3>${input.map(review).join('')}
    <h3>${t('destinations')}</h3>${mix.buses.filter(item => item.target).map(bus => {
      const feeds = paths.filter(p => p.bus === bus && p.open);
      return review(bus) + `<p class="review-feeds">${t('reviewPath')}　${feeds.map(p =>
        tag(p.input) + ' (' + db(p.input.gain+p.gain+bus.gain) + ' dB)').join('　') || t('unconnected')}</p>`;
    }).join('')}<p class="warning">${t('caution')} ${duplicate} ${caution}</p>`,
    command('cancel-panel','close',t('cancel')) + command('confirm-start','play',t('confirm'),'class="primary"'));
}

export function scenePanel(scenes, title, t, saveOnly = false) {
  const list = scenes.map((scene, i) => `<div class="saved">
    <strong dir="auto">${esc(scene.title)}</strong>
    <span>${scene.inputs.length} × ${scene.outputs.length}</span>
    ${command('load-scene','layers',t('load'),`data-index="${i}"`)}
    ${command('delete-scene','trash',t('remove'),`data-index="${i}"`)}</div>`).join('');
  return panel(t('scenes'), t, `<p>${t('sceneInfo')}</p>
    <p>${t('sceneApps')}</p>
    <div class="save-bar"><input id="scene-title" aria-label="${t('sceneName')}" maxlength="40" value="${esc(title)}"
      placeholder="${t('scenePlaceholder')}" autocomplete="off" spellcheck="false">
      ${command('save-scene','save',t('save'),'class="primary"')}</div>
    ${saveOnly ? '' : list || `<p class="no-scenes">${t('noScenes')}</p>`}`,
    (saveOnly ? '' : command('new-mix','plus',t('fresh'),'class="push"')) + command('cancel-panel','close',t('close')));
}

export function hydraPanel(t) {
  return panel(t('hydra'), t, `<p>${t('hydraHint')}</p>
    <div class="connect-code">
      <label>${t('accessCode')}<input id="hydra-code" type="password" maxlength="9"
        autocomplete="off" spellcheck="false" placeholder="••••-••••"></label>
      <label>${t('port')}<input id="hydra-port" type="number" min="1" max="65535" value="6981"></label>
    </div><p>${t('hydraPrivacy')}</p>`,
    command('cancel-panel','close',t('cancel')) + command('connect-hydra','lock',t('connect'),'class="primary"'));
}

export function helpPanel({t,live}) {
  // Installed resources only. No runtime Git, network or host messages.
  const build = document.querySelector('meta[name="fw-build"]');
  const {channel,source,commit} = build?.dataset ?? {};
  const edition = channel==='development' ? 'buildDevelopment' : channel==='preview' ? 'buildPreview' :
    channel==='custom' ? 'buildCustom' : 'buildUnknown';
  const origin = source==='modified' ? 'buildModified' : source==='archive' ? 'buildArchive' : 'buildCommit';
  const revision = /^(?:[0-9a-f]{40}|[0-9a-f]{64})$/.test(commit) ? commit : t('buildUnknown');
  return panel('FaderWeave · '+esc(build?.content || t('buildUnknown')),t,`
    <div class="build-details"><strong>${t(edition)}</strong>${t(origin)} <code>${revision}</code></div>
    <h3>${t('controls')}</h3><p>${t(live ? 'helpLive' : 'desktopHelp')}</p>
    <p>${t(live ? 'monitorHint' : 'desktopMute')}</p><p>${t(live ? 'helpGraph' : 'wiring')}</p>
    ${live ? '' : `<p>${t('deckHelp')}</p><p>${t('trayHint')} ${t('emergency')}</p>`}
    ${platform.hydra ? `<h3>${t('setup')}</h3><p>${t('hydraHint')}</p><p>${t('hydraPrivacy')}</p>` : ''}
    <h3>${t('about')}</h3><p>${t('aboutStudio')}</p>
    <div class="links"><a href="https://github.com/CZL-Homelab/FaderWeave" target="_blank" rel="noreferrer">${t('source')}</a>
      <a href="/THIRD_PARTY_NOTICES.md">${t('notices')}</a><a href="/LICENSE">AGPL-3.0</a>
      <a href="/LICENSES/GPL-3.0-only.txt">GPL-3.0</a>${platform.name === 'windows' ? '<a href="/LICENSES/WebView2.txt">WebView2</a>' : ''}</div>`);
}
