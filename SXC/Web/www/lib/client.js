// The link to the running client (kb: web-tools, web-ui): the token, the API, the live events. The store talks only to
// an object of this shape, so a page can run on the stand-in client (fake.js) instead.
//
//   get(path, params) / post(path, params) -> the reply's JSON (throws its error)
//   connect({ tables(events), link(up) })     -> events: { tableName: { generation, changes, undo, redo }, ... }

export function realClient() {
  // The token comes in the page's address (the overlay's "Open in the browser"); kept for the other pages and reloads.
  const fromUrl = new URLSearchParams(location.search).get('token');
  if (fromUrl) localStorage.setItem('sxcToken', fromUrl);
  const token = fromUrl || localStorage.getItem('sxcToken') || '';

  async function call(method, path, params) {
    const body = new URLSearchParams(params || {});
    const response = await fetch(method === 'GET' ? path + '?' + body.toString() : path, {
      method,
      headers: { 'X-SXC-Token': token, ...(method === 'POST' ? { 'Content-Type': 'application/x-www-form-urlencoded' } : {}) },
      body: method === 'POST' ? body : undefined
    });
    const json = await response.json().catch(() => ({ error: 'not JSON (' + response.status + ')' }));
    if (!response.ok || json.error) throw new Error(json.error || response.statusText);
    return json;
  }

  return {
    token,
    get: (path, params) => call('GET', path, params),
    post: (path, params) => call('POST', path, params),
    // The browser reconnects by itself when the client restarts.
    connect(on) {
      const source = new EventSource('/api/events?token=' + encodeURIComponent(token));
      source.addEventListener('open', () => on.link(true));
      source.addEventListener('error', () => on.link(false));
      source.addEventListener('tables', (e) => on.tables(JSON.parse(e.data)));
    },
    // Tells the client the page is gone (its markers off): a beacon survives the page closing.
    beacon(name, arg) {
      navigator.sendBeacon('/api/command?token=' + encodeURIComponent(token) + '&name=' + encodeURIComponent(name) + '&arg=' + encodeURIComponent(arg || ''));
    }
  };
}
