/* Minimal stand-in for the firmware HTTP API, serving the real page from
 * src/web/index.html. Each test gets a fresh node; /__control injects the
 * failures a browser test needs (reboot, refused send, refused login). */
import { readFileSync } from 'node:fs';
import { createServer } from 'node:http';

const WEB_DIR = new URL('../../src/web/', import.meta.url);
const PAGE = readFileSync(new URL('index.html', WEB_DIR));

const ERRORS = {
  queue_full: 409,
  pending_table_full: 409,
  history_capacity_full: 409,
  status_capacity_full: 409,
  admin_required: 401,
  unknown_recipient: 422,
  invalid_credentials: 401,
  locked: 423,
  unknown_user: 404,
  physical_presence_required: 403,
  registration_closed: 403,
  user_exists: 409,
  login_queue_full: 409,
};

export async function startMock(overrides = {}) {
  const state = {
    boot_id: 1,
    node_id: '4242',
    display_name: 'Mesh',
    radio: 'Ready',
    ap: 'MeshRoom',
    max_message_bytes: 217,
    max_name_bytes: 20,
    waiting_retry: 0,
    storage: {
      mounted: true,
      writable: true,
      state: 'ready',
      mailbox_held: 0,
      outbox_stale: 0,
      outbox_stale_hours: 0,
      queue_persist_failed: false,
    },
    provisioned: false,
    signed_in: false,
    user: '',
    admin: false,
    sessions: 0,
    cap: 7,
    registration_open: false,
    users: [],
    messages: [],
    seq: 0,
    next_id: 0,
    next_handle: 0,
    send_error: null,
    login_error: null,
    /* >0 answers the next login with a queue position, then clears. */
    login_position: 0,
    read_receipts: true,
    last_read: [],
    neighbours_error: false,
    presence_required: false,
    ...overrides,
  };

  const json = (data, status = 200, headers = {}) =>
    new Response(JSON.stringify(data), {
      status,
      headers: { 'content-type': 'application/json', ...headers },
    });

  function addMessage({ text, outgoing = false, source = '7777', destination = '*', status, recovered = false }) {
    const record = {
      seq: ++state.seq,
      origin_seq: outgoing ? 0 : 1000 + state.seq,
      read: false,
      id: ++state.next_id,
      handle: outgoing ? ++state.next_handle : 0,
      time_ms: Date.now(),
      epoch_ms: 0,
      outgoing,
      source: outgoing ? state.node_id : source,
      destination,
      broadcast: destination === '*',
      to: '',
      sealed: false,
      name: outgoing ? state.display_name : 'Mesh',
      text,
      status: status || (outgoing ? 'Sending' : 'Received'),
      origin: recovered ? 'recovered' : 'ram',
      unconfirmed: false,
    };
    state.messages.push(record);
    return record;
  }

  addMessage({ text: 'hello mesh' });

  function fail(code) {
    return json({ error: code }, ERRORS[code] || 400);
  }

  const server = createServer(async (incoming, outgoing) => {
    try {
      const chunks = [];
      for await (const chunk of incoming) chunks.push(chunk);
      const body = Buffer.concat(chunks);
      const request = new Request(`http://127.0.0.1${incoming.url}`, {
        method: incoming.method,
        headers: incoming.headers,
        body: body.length ? body : undefined,
      });
      const response = await handle(request);
      outgoing.writeHead(response.status, Object.fromEntries(response.headers));
      outgoing.end(Buffer.from(await response.arrayBuffer()));
    } catch (error) {
      outgoing.writeHead(500, { 'content-type': 'application/json' });
      outgoing.end(JSON.stringify({ error: error.message }));
    }
  });

  async function handle(request) {
      const url = new URL(request.url);
      const path = url.pathname;

      if (path === '/' || path === '/index.html')
        return new Response(PAGE, { headers: { 'content-type': 'text/html; charset=utf-8' } });
      if (path === '/app.css' || path === '/src/web/app.css' || path === '/app.js' || path === '/src/web/app.js') {
        const name = path.endsWith('.css') ? 'app.css' : 'app.js';
        const body = readFileSync(new URL(name, WEB_DIR));
        return new Response(body, { headers: {
          'content-type': name.endsWith('.css') ? 'text/css; charset=utf-8' : 'text/javascript; charset=utf-8',
        } });
      }
      if (path === '/favicon.ico') return new Response(null, { status: 204 });

      if (path === '/__control' && request.method === 'POST') {
        const body = await request.json();
        if (body.reboot) {
          state.boot_id += 1;
          state.messages = [];
          state.seq = 0;
          addMessage({ text: body.text || 'node restarted' });
        }
        for (const key of ['send_error', 'login_error', 'login_position', 'neighbours_error',
          'presence_required', 'provisioned', 'registration_open', 'signed_in', 'admin']) {
          if (key in body) state[key] = body[key];
        }
        return json({ ok: true });
      }

      if (path === '/api/groups') return json([]);

      if (path === '/api/state') {
        return json({
          node_id: state.node_id,
          boot_id: state.boot_id,
          display_name: state.display_name,
          radio: state.radio,
          ap: state.ap,
          max_message_bytes: state.max_message_bytes,
          max_name_bytes: state.max_name_bytes,
          waiting_retry: state.waiting_retry,
          read_receipts: state.read_receipts,
          storage: state.storage,
        });
      }

      if (path === '/api/auth') {
        return json({
          provisioned: state.provisioned,
          signed_in: state.signed_in,
          user: state.user,
          admin: state.admin,
          sessions: state.sessions,
          cap: state.cap,
          registration_open: state.registration_open,
        });
      }

      if (path === '/api/messages') {
        const since = Number(url.searchParams.get('since') || 0);
        const messages = state.messages.filter((m) => m.seq > since);
        return json({
          sequence: messages.length ? messages[messages.length - 1].seq : state.seq,
          current_sequence: state.seq,
          reset: since > state.seq,
          more: false,
          messages,
        });
      }

      if (path === '/api/neighbours') {
        if (state.neighbours_error) return json({ error: 'unavailable' }, 500);
        return json([
          { node: 7, rssi: -80, snr: 6, bars: 2, two_way: true, user: 'bob', verified: true },
        ]);
      }

      if (path === '/api/routes') {
        return json([
          { destination: 4242, next_hop: 0, cost: 0, links: [[7, 1, 1]] },
          { destination: 7, next_hop: 7, cost: 1, links: [[4242, 1, 1]] },
        ]);
      }

      if (path === '/api/radio') {
        return json({
          frequency_hz: 433000000,
          power_dbm: 10,
          spreading_factor: 7,
          bandwidth_khz: 125,
          key_fingerprint: 'aabbccdd',
        });
      }

      if (path === '/api/time') return json({ synced: true });

      if (path === '/api/read' && request.method === 'POST') {
        const body = await request.json();
        const wanted = String(body.seq || '').split(',').map(Number).filter(Boolean);
        for (const message of state.messages) {
          if (message.outgoing || !wanted.includes(message.seq) || message.read) continue;
          message.read = true;
          message.seq = ++state.seq;
        }
        state.last_read = wanted;
        return json({ ok: true });
      }

      if (path === '/api/receipts' && request.method === 'POST') {
        const body = await request.json();
        state.read_receipts = !!body.enabled;
        return json({ ok: true, enabled: state.read_receipts });
      }

      if (path === '/api/restore' && request.method === 'POST') {
        if (!state.admin) return fail('admin_required');
        const body = await request.json();
        const record = addMessage({ text: body.text, outgoing: body.direction === 'outgoing',
          source: body.source, destination: body.destination, status: 'Restored', recovered: true });
        record.name = body.name;
        record.to = body.to || '';
        return json({ ok: true, seq: record.seq });
      }

      if (path === '/api/login/challenge') {
        return json({ iterations: 10000, salt: '00'.repeat(16), challenge: '11'.repeat(16) });
      }

      if (path === '/api/login' && request.method === 'POST') {
        const body = await request.json();
        if (state.login_error) return fail(state.login_error);
        if (state.login_position > 0) {
          const position = state.login_position;
          state.login_position = 0;
          return json({ error: 'queued', position }, 202);
        }
        state.signed_in = true;
        state.user = body.user;
        state.admin = body.user === 'admin';
        state.sessions = 1;
        return json({ ok: true }, 200, {
          'set-cookie': `mr_session=${'ab'.repeat(16)}; Path=/; SameSite=Strict`,
        });
      }

      if (path === '/api/logout') {
        state.signed_in = false;
        state.admin = false;
        state.user = '';
        state.sessions = 0;
        return json({ ok: true });
      }

      if (path === '/api/auth/register' && request.method === 'POST') {
        if (!state.registration_open) return fail('registration_closed');
        const body = await request.json();
        if (state.users.some((u) => u.user === body.user)) return fail('user_exists');
        state.users.push({ user: body.user, admin: false, enabled: true, display: '' });
        state.provisioned = true;
        return json({ ok: true });
      }

      if (path === '/api/users' && request.method === 'POST') {
        const body = await request.json();
        if (state.presence_required) return fail('physical_presence_required');
        if (state.users.some((u) => u.user === body.user)) return fail('user_exists');
        state.users.push({ user: body.user, admin: true, enabled: true, display: '' });
        state.provisioned = true;
        return json({ ok: true });
      }

      if (path === '/api/users' && request.method === 'GET') {
        return json({ users: state.users });
      }

      if (path === '/api/users/display' || path === '/api/users/role' || path === '/api/users/enable'
          || path === '/api/users/remove' || path === '/api/users/password') {
        const body = await request.json();
        const user = state.users.find((u) => u.user === body.user);
        if (user && path.endsWith('/role')) user.admin = body.admin;
        if (user && path.endsWith('/enable')) user.enabled = body.enabled;
        if (user && path.endsWith('/display')) user.display = body.display_name;
        if (user && path.endsWith('/remove')) state.users = state.users.filter((u) => u !== user);
        return json({ ok: true });
      }

      if (path === '/api/users/registration') {
        const body = await request.json();
        state.registration_open = !!body.open;
        return json({ open: state.registration_open });
      }

      if (path === '/api/name') {
        if (!state.admin) return fail('admin_required');
        const body = await request.json();
        state.display_name = String(body.display_name || '').trim();
        return json({ ok: true });
      }

      if (path === '/api/auth/cap') {
        const body = await request.json();
        state.cap = body.cap;
        return json({ cap: state.cap });
      }

      if (path === '/api/history/clear') {
        state.messages = [];
        state.seq = 0;
        return json({ ok: true });
      }

      if (path === '/api/send' && request.method === 'POST') {
        if (state.send_error) return fail(state.send_error);
        const body = await request.json();
        const record = addMessage({
          text: body.text,
          outgoing: true,
          destination: body.destination || '*',
        });
        return json({ accepted: true, message_id: record.id, local_handle: record.handle, status: 'Sending' });
      }

      return json({ error: 'not_found' }, 404);
  }

  server.listen(0, '127.0.0.1');
  const port = await new Promise((resolve, reject) => {
    server.once('error', reject);
    server.once('listening', () => resolve(server.address().port));
  });

  return {
    url: `http://127.0.0.1:${port}/`,
    state,
    control(patch) {
      if (patch.reboot) {
        state.boot_id += 1;
        state.messages = [];
        state.seq = 0;
        addMessage({ text: patch.text || 'node restarted' });
      }
      for (const [key, value] of Object.entries(patch)) {
        if (key !== 'reboot' && key !== 'text') state[key] = value;
      }
    },
    stop() {
      server.closeAllConnections?.();
      server.close();
    },
  };
}
