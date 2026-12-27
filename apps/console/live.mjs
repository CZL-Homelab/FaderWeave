// SPDX-License-Identifier: AGPL-3.0-only
// One-way NDJSON with resync on a broken stream. Never fall back to a demo in a live tab.
export function listen(onEvent) {
  const key = 'fw.local';
  let token = location.hash.slice(1);
  try {
    if (token) sessionStorage.setItem(key, token);
    else token = sessionStorage.getItem(key);
  } catch { /* Storage may be disabled. The in-memory key still works. */ }
  history.replaceState(null, '', location.pathname);
  if (!token) {
    onEvent({ type: 'link', phase: 'failed', why: 'session' });
    return;
  }

  let stopped = false, controller, retryTimer;
  async function connect() {
    controller = new AbortController();
    let timer;
    const arm = () => {
      clearTimeout(timer);
      timer = setTimeout(() => controller.abort(), 14000);
    };
    try {
      arm();
      const response = await fetch('/events', {
        signal: controller.signal, headers: { Authorization: 'Bearer ' + token }, redirect: 'error'
      });
      if (response.status === 403) {
        onEvent({ type: 'link', phase: 'failed', why: 'session' });
        return;
      }
      if (!response.ok) throw Error();
      const reader = response.body.pipeThrough(new TextDecoderStream()).getReader();
      let partial = '';
      while (!stopped) {
        const { done, value } = await reader.read();
        if (done) break;
        arm();
        partial += value;
        const lines = partial.split('\n');
        partial = lines.pop();
        for (const line of lines) {
          const event = JSON.parse(line);
          onEvent(event);
          if (event.phase === 'failed') {
            controller.abort();
            return;
          }
        }
      }
    } catch {
      controller.abort();
    } finally {
      clearTimeout(timer);
    }
    if (!stopped) {
      onEvent({ type: 'link', phase: 'retrying', why: 'service' });
      retryTimer = setTimeout(connect, 2000);
    }
  }

  connect();
  window.addEventListener('pagehide', () => {
    stopped = true;
    clearTimeout(retryTimer);
    controller?.abort();
  }, { once: true });
  window.addEventListener('pageshow', event => {
    if (event.persisted) location.reload();
  });
}
