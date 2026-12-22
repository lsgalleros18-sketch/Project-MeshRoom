const $ = s => document.querySelector(s);
    const sidebar = $('#sidebar');
    const chatPane = $('#chat-pane');
    const messagesStream = $('#messages-stream');
    const searchInput = $('#search-input');
    const sendBtn = $('#send-btn');
    const msgInput = $('#msg-input');
    const byteCounter = $('#byte-counter');
    const error = $('#send-error');
    const statusIndicator = $('#status-indicator');
    const headerName = $('#header-name');
    const backBtn = $('#back-btn');
    const settingsBtn = $('#settings-btn');
    const infoDrawer = $('#info-drawer');
    const closeDrawer = $('#close-drawer');

    let state = {};
    let selected = '*';
    let peers = new Set();
    let drafts = new Map();
    let boot = 0;
    let lastSeq = 0;
    let sending = false;
    const records = new Map();
    msgInput.addEventListener('input', () => {
      drafts.set(selected, msgInput.value);
      countBytes();
      updateByteCounterStyle();
    });

    function countBytes() {
      const n = new TextEncoder().encode(msgInput.value).length;
      byteCounter.textContent = [...msgInput.value].length + ' characters | ' + n + ' / ' + (state.max_message_bytes || 120) + ' UTF-8 bytes';
      sendBtn.disabled = sending || n > (state.max_message_bytes || 120) || !msgInput.value.trim();
    }

    function updateStatus() {
      if (state.radio === 'Ready') {
        statusIndicator.style.background = '#22C55E';
        statusIndicator.title = 'Radio ready';
      } else {
        statusIndicator.style.background = '#F87171';
        statusIndicator.title = 'Radio ' + (state.radio || 'not ready');
      }
    }

    function renderList() {
      const list = $('#chat-list');
      list.replaceChildren();
      const b = document.createElement('div');
      b.className = 'chat-row' + (selected === '*' ? ' active' : '');
      b.textContent = 'MeshRoom';
      b.onclick = () => select('*');
      list.append(b);
      const local = document.createElement('div');
      local.className = 'chat-row' + (selected === 'local' ? ' active' : '');
      local.textContent = 'Local Room';
      local.onclick = () => select('local');
      list.append(local);
      for (const id of [...peers]) {
        const p = document.createElement('div');
        p.className = 'chat-row' + (selected === id ? ' active' : '');
        p.textContent = id.includes('@') ? id : 'Node ' + id;
        p.onclick = () => select(id);
        list.append(p);
      }
    }

    /* Conversations are the nodes and accounts the history mentions. */
    function refreshPeers() {
      for (const m of records.values()) {
        if (isBroadcast(m)) continue;
        if (m.outgoing && m.destination === state.node_id) continue;
        if (!m.outgoing && m.source === state.node_id) continue;
        if (m.to) peers.add(m.to + '@' + (m.outgoing ? m.destination : m.source));
        else peers.add(m.outgoing ? m.destination : m.source);
      }
    }

    function select(id) {
      drafts.set(selected, msgInput.value);
      selected = id;
      renderList();
      msgInput.value = drafts.get(id) || '';
      countBytes();
      renderMessages(true);
    }

    function renderMessages(forceBottom = false) {
      const oldScrollTop = messagesStream.scrollTop;
      const wasAtBottom = messagesStream.scrollHeight - messagesStream.clientHeight < 32;
      messagesStream.replaceChildren();
      const filtered = [...records.values()].filter(inConversation).sort((a, b) => a.seq - b.seq);
      for (const item of filtered) {
        const card = document.createElement('article');
        card.className = 'message' + (item.outgoing ? ' out' : '');
        const who = document.createElement('strong');
        who.textContent = item.name + ' | Node ' + (item.outgoing ? state.node_id : item.source);
        const text = document.createElement('div');
        text.className = 'content';
        text.textContent = item.text;
        const meta = document.createElement('small');
        meta.textContent = item.status || '';
        if (item.to) meta.textContent = '\u2192 ' + item.to + (item.sealed ? ' (sealed)' : '') + (meta.textContent ? ' | ' + meta.textContent : '');
        if (item.origin === 'recovered') meta.textContent += ' | Restored from SD';
        if (item.unconfirmed) meta.textContent += ' | Unconfirmed after restart';
        if (item.outgoing && !item.broadcast && item.status === 'Sent, awaiting confirmation') meta.textContent += ' | No ACK timeout configured';
        card.append(who, text, meta);
        messagesStream.append(card);
      }
      messagesStream.classList.remove('bottom-aligned');
      const fits = messagesStream.scrollHeight <= messagesStream.clientHeight;
      if (fits) messagesStream.classList.add('bottom-aligned');
      if (forceBottom || wasAtBottom) messagesStream.scrollTop = messagesStream.scrollHeight;
      else messagesStream.scrollTop = oldScrollTop;
    }

    function inConversation(m) {
      if (selected === 'local') return m.local === true;
      if (selected === '*') return m.broadcast === true || (m.broadcast === undefined && m.destination === '*');
      if (selected.includes('@')) {
        const at = selected.lastIndexOf('@'), user = selected.slice(0, at), node = selected.slice(at + 1);
        return m.to === user && (m.outgoing ? m.destination === node : m.source === node);
      }
      if (m.outgoing) return m.destination === selected;
      return !isBroadcast(m) && m.source === selected;
    }

    function isBroadcast(m) {
      return m.broadcast === true || (m.broadcast === undefined && m.destination === '*');
    }

    function localRecords() {
      try { return JSON.parse(localStorage.getItem('meshroom-local-room') || '[]'); }
      catch (_) { return []; }
    }

    function saveLocalRecord(item) {
      const rows = localRecords(); rows.push(item);
      localStorage.setItem('meshroom-local-room', JSON.stringify(rows.slice(-100)));
    }

    function updateByteCounterStyle() {
      const n = new TextEncoder().encode(msgInput.value).length;
      byteCounter.classList.toggle('warn', n > (state.max_message_bytes || 120));
    }

    async function api(path, data) {
      const opts = data ? { method: 'POST', headers: { 'Content-Type': 'application/json' }, body: JSON.stringify(data) } : {};
      const r = await fetch(path, opts);
      const j = await r.json();
      if (!r.ok) throw Error(j.error || 'Request failed');
      return j;
    }


    /* SHA-256 and HMAC-SHA256, written out because crypto.subtle is missing on
     * http:// origins. The firmware derives with the same code path: verifier =
     * SHA256^n(salt || password), proof = HMAC(verifier, challenge). */
    const SHA_K = [0x428a2f98,0x71374491,0xb5c0fbcf,0xe9b5dba5,0x3956c25b,0x59f111f1,0x923f82a4,0xab1c5ed5,
      0xd807aa98,0x12835b01,0x243185be,0x550c7dc3,0x72be5d74,0x80deb1fe,0x9bdc06a7,0xc19bf174,
      0xe49b69c1,0xefbe4786,0x0fc19dc6,0x240ca1cc,0x2de92c6f,0x4a7484aa,0x5cb0a9dc,0x76f988da,
      0x983e5152,0xa831c66d,0xb00327c8,0xbf597fc7,0xc6e00bf3,0xd5a79147,0x06ca6351,0x14292967,
      0x27b70a85,0x2e1b2138,0x4d2c6dfc,0x53380d13,0x650a7354,0x766a0abb,0x81c2c92e,0x92722c85,
      0xa2bfe8a1,0xa81a664b,0xc24b8b70,0xc76c51a3,0xd192e819,0xd6990624,0xf40e3585,0x106aa070,
      0x19a4c116,0x1e376c08,0x2748774c,0x34b0bcb5,0x391c0cb3,0x4ed8aa4a,0x5b9cca4f,0x682e6ff3,
      0x748f82ee,0x78a5636f,0x84c87814,0x8cc70208,0x90befffa,0xa4506ceb,0xbef9a3f7,0xc67178f2];
    const rotr = (x, n) => (x >>> n) | (x << (32 - n));

    function sha256(bytes) {
      const padded = new Uint8Array(Math.ceil((bytes.length + 9) / 64) * 64);
      padded.set(bytes); padded[bytes.length] = 0x80;
      const view = new DataView(padded.buffer);
      const bits = bytes.length * 8;
      view.setUint32(padded.length - 8, Math.floor(bits / 0x100000000));
      view.setUint32(padded.length - 4, bits >>> 0);
      let h = [0x6a09e667,0xbb67ae85,0x3c6ef372,0xa54ff53a,0x510e527f,0x9b05688c,0x1f83d9ab,0x5be0cd19];
      const w = new Uint32Array(64);
      for (let off = 0; off < padded.length; off += 64) {
        for (let i = 0; i < 16; i++) w[i] = view.getUint32(off + i * 4);
        for (let i = 16; i < 64; i++) {
          const s0 = rotr(w[i - 15], 7) ^ rotr(w[i - 15], 18) ^ (w[i - 15] >>> 3);
          const s1 = rotr(w[i - 2], 17) ^ rotr(w[i - 2], 19) ^ (w[i - 2] >>> 10);
          w[i] = (w[i - 16] + s0 + w[i - 7] + s1) >>> 0;
        }
        let a = h[0], b = h[1], c = h[2], d = h[3], e = h[4], f = h[5], g = h[6], q = h[7];
        for (let i = 0; i < 64; i++) {
          const t1 = (q + (rotr(e, 6) ^ rotr(e, 11) ^ rotr(e, 25)) + ((e & f) ^ (~e & g)) + SHA_K[i] + w[i]) >>> 0;
          const t2 = ((rotr(a, 2) ^ rotr(a, 13) ^ rotr(a, 22)) + ((a & b) ^ (a & c) ^ (b & c))) >>> 0;
          q = g; g = f; f = e; e = (d + t1) >>> 0; d = c; c = b; b = a; a = (t1 + t2) >>> 0;
        }
        h = [h[0] + a, h[1] + b, h[2] + c, h[3] + d, h[4] + e, h[5] + f, h[6] + g, h[7] + q].map(x => x >>> 0);
      }
      const out = new Uint8Array(32);
      const ov = new DataView(out.buffer);
      for (let i = 0; i < 8; i++) ov.setUint32(i * 4, h[i]);
      return out;
    }

    function concat(a, b) { const out = new Uint8Array(a.length + b.length); out.set(a); out.set(b, a.length); return out; }
    function hmacSha256(key, message) {
      const block = new Uint8Array(64);
      block.set(key.length > 64 ? sha256(key) : key);
      const ipad = new Uint8Array(64), opad = new Uint8Array(64);
      for (let i = 0; i < 64; i++) { ipad[i] = block[i] ^ 0x36; opad[i] = block[i] ^ 0x5c; }
      return sha256(concat(opad, sha256(concat(ipad, message))));
    }
    function kdf(salt, password) {
      const pw = new TextEncoder().encode(password).slice(0, 64);
      let v = sha256(concat(salt, pw));
      for (let i = 1; i < 10000; i++) v = sha256(concat(v, salt));
      return v;
    }
    const toHex = bytes => [...bytes].map(b => b.toString(16).padStart(2, '0')).join('');
    const fromHex = hex => new Uint8Array(hex.match(/../g).map(h => parseInt(h, 16)));

    let auth = { provisioned: false, signed_in: false, admin: false, user: '' };
    let authBusy = false;
    /* The waiting page keeps the credentials the modal collected, so a retry
     * never re-posts the account and never asks the user to type again. */
    let waitUser = '', waitPass = '', waitTimer = 0, waitBusy = false;

    function showSetup(state) {
      const screen = $('#setup-screen');
      if (state.setup_state !== 'unconfigured') { screen.hidden = true; return; }
      screen.hidden = false;
      if (!$('#setup-node-id').value) $('#setup-node-id').value = state.suggested_node_id || '';
      $('#setup-form').onsubmit = async e => {
        e.preventDefault();
        const note = $('#setup-note');
        const node_id = $('#setup-node-id').value.trim(), display_name = $('#setup-display-name').value.trim();
        if (!/^[0-9]{1,4}$/.test(node_id) || Number(node_id) < 1 || Number(node_id) > 9999 || !display_name) { note.textContent = 'Enter a node ID from 1 to 9999 and a node name.'; return; }
        note.textContent = 'Saving setup…';
        try { await api('/api/setup', { node_id, display_name }); note.textContent = 'Saved. Restarting…'; setTimeout(() => location.reload(), 1800); }
        catch (err) { note.textContent = err.message || 'Setup could not be saved.'; }
      };
    }

    function authNote(text) { $('#auth-note').textContent = text; }
    function openAuth() {
      $('#auth-title').textContent = auth.provisioned ? 'Admin sign in' : 'Create admin account';
      $('#auth-submit').textContent = auth.provisioned ? 'Sign in' : 'Create account';
      authNote(auth.provisioned ? 'Chat stays open to everyone. This session is only for admin actions.' : 'First run: hold BOOT on the node for 3 seconds (release before 5) first, then create the account. The password is hashed here and never sent.');
      $('#auth-modal').hidden = false;
      $('#auth-user').focus();
    }
    function closeAuth() { $('#auth-modal').hidden = true; }
    function renderAuth() {
      const label = auth.signed_in ? ('signed in as ' + auth.user + (auth.admin ? ' (admin)' : '')) : 'not signed in';
      $('#info-auth').textContent = label;
      $('#auth-open').textContent = auth.signed_in ? 'Sign out' : 'Sign in';
      $('#admin-users-panel').hidden = !auth.admin;
              $('#info-sessions').textContent = (auth.sessions || 0) + ' of ' + (auth.cap || 7);
        const waiting = state.waiting_retry || 0;
        const stale = (state.storage && state.storage.outbox_stale) || 0;
        $('#info-waiting').textContent = (waiting ? waiting + ' waiting for their node' : 'empty') +
          (stale ? ' \u00b7 ' + stale + ' failing for ' + (state.storage.outbox_stale_hours || 0) + ' h' : '') +
          ((state.storage && state.storage.queue_persist_failed) ? ' \u00b7 not saved to flash' : '');
        const held = (state.storage && state.storage.mailbox_held) || 0;
        $('#info-mailbox').textContent = held ? held + ' held for this node' : 'empty';
      $('#profile-line').textContent = auth.signed_in ? 'Signed in as ' + auth.user + ' on node ' + (state.node_id || '\u2014') +
        ' \u00b7 ' + (auth.sessions || 0) + ' of ' + (auth.cap || 7) + ' sessions' : '';
      const register = $('#auth-register');
      register.hidden = !(auth.provisioned && auth.registration_open);
      register.onclick = registerAccount;
      $('#reg-save').textContent = auth.registration_open ? 'Close self-registration' : 'Allow self-registration';
      $('#reg-save').onclick = toggleRegistration;
    }

    async function toggleRegistration() {
      const note = $('#admin-user-note');
      try { await api('/api/users/registration', { open: !auth.registration_open }); await refresh(); }
      catch (e) { note.textContent = 'Could not change self-registration'; }
    }

    async function registerAccount() {
      if (authBusy) return;
      const user = $('#auth-user').value.trim(), password = $('#auth-pass').value;
      if (!user || password.length < 8) { authNote('Use at least 8 characters.'); return; }
      authBusy = true; authNote('Creating account...');
      try {
        const salt = crypto.getRandomValues(new Uint8Array(16));
        await api('/api/auth/register', { user, salt: toHex(salt), verifier: toHex(kdf(salt, password)) });
        const res = await signIn(user, password);
        if (res.error === 'queued') { startWaiting(user, password, res.position); return; }
        $('#auth-pass').value = ''; closeAuth(); await refresh();
      } catch (e) {
        if (e.message === 'login_queue_full') { startWaiting(user, password, 0); return; }
        authNote(e.message === 'registration_closed' ? 'Self-registration is closed on this node.'
          : e.message === 'user_exists' ? 'That account already exists; sign in instead.'
          : 'Registration failed: ' + (e.message || 'unknown error'));
      } finally { authBusy = false; }
    }

    async function signIn(user, password) {
      const challenge = await api('/api/login/challenge?user=' + encodeURIComponent(user));
      if (challenge.iterations !== 10000) throw Error('this page is out of date; reload it');
      const proof = hmacSha256(kdf(fromHex(challenge.salt), password), fromHex(challenge.challenge));
      return api('/api/login', { user, proof: toHex(proof) });
    }

    function waitMessage(position) {
      if (position) {
        $('#wait-title').textContent = 'All sessions are in use';
        $('#wait-note').textContent = 'Waiting for a session to free up. This page retries on its own, so you can leave it open.';
        $('#wait-position').textContent = 'Queue position ' + position + '.';
      } else {
        $('#wait-title').textContent = 'Waiting queue is full';
        $('#wait-note').textContent = 'Every session and every queue slot is taken. This page keeps trying, less often so it does not crowd the node.';
        $('#wait-position').textContent = '';
      }
    }
    function scheduleWait(position) {
      if (waitTimer) clearTimeout(waitTimer);
      waitMessage(position);
      waitTimer = setTimeout(waitRetry, position ? 3000 : 10000);
    }
    function startWaiting(user, password, position) {
      waitUser = user; waitPass = password;
      closeAuth();
      $('#wait-page').hidden = false;
      scheduleWait(position);
    }
    function closeWait() {
      if (waitTimer) clearTimeout(waitTimer);
      waitTimer = 0; waitBusy = false;
      $('#wait-page').hidden = true;
    }
    async function waitRetry() {
      waitTimer = 0;
      if ($('#wait-page').hidden || waitBusy) return;
      waitBusy = true;
      try {
        const res = await signIn(waitUser, waitPass);
        if (res.error === 'queued') { waitBusy = false; scheduleWait(res.position); return; }
        closeWait(); $('#auth-pass').value = ''; await refresh();
      } catch (e) {
        waitBusy = false;
        if (e.message === 'login_queue_full') { scheduleWait(0); return; }
        closeWait(); $('#auth-pass').value = '';
        if (e.message === 'locked' || e.message === 'invalid_credentials' || e.message === 'unknown_user') {
          openAuth();
          authNote(e.message === 'locked' ? 'Locked after 5 failures. Try again in 5 minutes.' : 'Sign-in was refused. Check the account and password.');
        } else authNote('Stopped waiting: ' + (e.message || 'the node is unreachable') + '.');
      }
    }

    async function submitAuth() {
      if (authBusy) return;
      const user = $('#auth-user').value.trim(), password = $('#auth-pass').value, btn = $('#auth-submit');
      if (!user || password.length < 8) { authNote('Use at least 8 characters.'); return; }
      authBusy = true; btn.disabled = true; authNote(auth.provisioned ? 'Signing in...' : 'Creating account...');
      try {
        if (!auth.provisioned) {
          const salt = crypto.getRandomValues(new Uint8Array(16));
          await api('/api/users', { user, salt: toHex(salt), verifier: toHex(kdf(salt, password)) });
          auth.provisioned = true;
        }
        const res = await signIn(user, password);
        if (res.error === 'queued') { startWaiting(user, password, res.position); return; }
        $('#auth-pass').value = ''; closeAuth(); await refresh();
      } catch (e) {
        if (e.message === 'login_queue_full') { startWaiting(user, password, 0); return; }
        authNote(e.message === 'locked' ? 'Locked after 5 failures. Try again in 5 minutes.'
          : e.message === 'physical_presence_required' ? 'Hold BOOT on the node for 3 seconds (release before 5), then create the account again.'
          : e.message === 'user_exists' ? 'That account already exists; sign in instead.'
          : e.message === 'invalid_credentials' ? 'Wrong user or password.'
          : 'Sign-in failed: ' + (e.message || 'unknown error'));
      } finally { authBusy = false; btn.disabled = false; }
    }

    async function refresh() {
      if (location.protocol === 'file:') {
        state = { node_id: '4242', boot_id: 1, display_name: 'Desktop Preview', ap: 'Preview', radio: 'Ready', max_message_bytes: 120, max_name_bytes: 20,
          storage: { mounted: true, writable: true, state: 'demo storage', preview: true }, waiting_retry: 0 };
        auth = { provisioned: true, signed_in: false, admin: false, user: '', sessions: 0, cap: 7 };
        if (!records.size) {
          records.set('preview:1', { seq: 1, id: 1, handle: 1, source: '7319', destination: '*', broadcast: true,
            outgoing: false, name: 'Field Node', text: 'Desktop preview is running with sample data. Messages here are only simulated.', status: 'Sample message', time_ms: Date.now() });
          lastSeq = 1;
        }
        renderAuth();
        headerName.textContent = 'Node ' + state.node_id + ' / ' + state.display_name;
        updateStatus();
        $('.header-status').lastChild.textContent = 'Desktop preview';
        refreshPeers(); renderList(); renderMessages(); countBytes(); updateByteCounterStyle();
        statusIndicator.title = 'Desktop preview · sample data · no node connected';
        return;
      }
      try {
        state = await api('/api/state');
        showSetup(state);
        auth = await api('/api/auth'); renderAuth();
        let batch = await api('/api/messages?since=' + lastSeq);
        if (batch.reset || boot !== state.boot_id) { records.clear(); lastSeq = 0; boot = state.boot_id; batch = await api('/api/messages?since=0'); }
        for (const item of batch.messages) records.set(item.outgoing ? 'out:' + item.handle : 'in:' + item.seq, item);
        for (const item of localRecords()) records.set('local:' + item.seq, item);
        lastSeq = Math.max(lastSeq, batch.sequence);
        while (batch.more) { batch = await api('/api/messages?since=' + lastSeq); for (const item of batch.messages) records.set(item.outgoing ? 'out:' + item.handle : 'in:' + item.seq, item); lastSeq = Math.max(lastSeq, batch.sequence); }
        headerName.textContent = 'Node ' + state.node_id + ' / ' + (state.display_name || '');
        updateStatus();
        $('.header-status').lastChild.textContent = 'Web connected';
        refreshPeers();
        renderList();
        renderMessages();
        const store = state.storage || {};
        const storeText = store.mounted ? (store.writable ? 'LittleFS history ready' : 'LittleFS history degraded') : (store.state || 'LittleFS unavailable');
        statusIndicator.title = 'Web connected / AP ' + state.ap + ' / LoRa ' + state.radio + ' / ' + storeText;
        if (!infoDrawer.hidden) { showNeighbours(); showRoutes(); }
        if (!infoDrawer.hidden && auth.admin) renderAdminUsers();
      } catch (e) {
        statusIndicator.style.background = '#F87171';
        statusIndicator.title = 'Node disconnected';
        $('.header-status').lastChild.textContent = 'Node offline · retrying';
        if (!records.size) $('#live').textContent = 'Unable to reach the node. Check your connection; retrying automatically.';
      }
    }

    async function sendMessage() {
      if (sending) return;
      const text = msgInput.value;
      if (!text.trim()) { error.textContent = 'Enter a message first'; return; }
      if (new TextEncoder().encode(text).length > (state.max_message_bytes || 120)) { error.textContent = 'Message exceeds ' + (state.max_message_bytes || 120) + ' bytes'; return; }
      sending = true; countBytes();
      if (selected === 'local') {
        const seq = Date.now();
        const item = { seq, local: true, outgoing: true, source: state.node_id, name: 'You', text, status: 'Local', time_ms: seq };
        saveLocalRecord(item); records.set('local:' + seq, item);
        msgInput.value = ''; drafts.set(selected, ''); error.textContent = '';
        renderMessages(true); sending = false; countBytes();
        return;
      }
      if (location.protocol === 'file:') {
        const seq = ++lastSeq;
        records.set('preview:' + seq, { seq, id: seq, handle: seq, source: state.node_id, destination: selected,
          broadcast: selected === '*', outgoing: true, name: 'You', text, status: 'Simulated', time_ms: Date.now() });
        msgInput.value = ''; drafts.set(selected, ''); error.textContent = '';
        refreshPeers(); renderList(); renderMessages(true); sending = false; countBytes();
        return;
      }
      try { await api('/api/send', { destination: selected, text }); msgInput.value = ''; drafts.set(selected, ''); error.textContent = ''; await refresh(); }
      catch (e) {
        const messages = { queue_full: 'Node send queue is full', pending_table_full: 'Message tracking is full',
          history_capacity_full: 'History storage is full', status_capacity_full: 'Status queue is full' };
        error.textContent = e.message === 'unknown_recipient' ? 'That account has not announced itself on that node' : (messages[e.message] || e.message || 'Send failed');
      }
      finally { sending = false; countBytes(); }
    }

    async function showNeighbours() {
      const list = $('#neighbour-list');
      list.replaceChildren();
      if (location.protocol === 'file:') {
        $('#info-neighbours').textContent = '1 simulated neighbour';
        const row = document.createElement('div'); row.className = 'info-row';
        row.textContent = 'Node 7319 / 4 bars / two-way (sample)'; list.append(row);
        return;
      }
      try {
        const rows = await api('/api/neighbours');
        $('#info-neighbours').textContent = rows.length + ' live / ' + rows.filter(nb => nb.two_way).length + ' two-way';
        if (!rows.length) { const none = document.createElement('div'); none.className = 'info-row'; none.textContent = 'Nothing heard yet'; list.append(none); return; }
        for (const nb of rows) {
          const row = document.createElement('div');
          row.className = 'info-row';
          const label = document.createElement('strong');
          label.textContent = 'Node ' + nb.node + (nb.user ? ' / ' + nb.user + (nb.verified ? '' : ' (unverified)') : '') + ' / ' + nb.rssi + ' dBm' + (nb.two_way ? ' / two-way' : '');
          const bars = document.createElement('span');
          bars.textContent = '\u25AE'.repeat(nb.bars) + '\u25AF'.repeat(4 - nb.bars);
          bars.title = nb.bars + ' of 4 bars';
          row.append(label, bars);
          if (nb.user) {
            const open = document.createElement('button');
            open.className = 'name-save secondary';
            open.textContent = 'Message';
            open.onclick = () => { const address = nb.user + '@' + nb.node; peers.add(address); select(address); };
            row.append(open);
          }
          list.append(row);
        }
      } catch (e) { $('#info-neighbours').textContent = 'unavailable'; }
    }

    /* Read-only view of the signed link records the node has stored.
     * /api/routes sends {"destination": <origin>, "links": [[neighbour, cost, flags]]};
     * flags bit 0 is MESH_ROUTE_FLAG_TWO_WAY (0x01) in mesh_route.h. */
    const ROUTE_FLAG_TWO_WAY = 0x01;
    async function showRoutes() {
      const list = $('#route-list');
      list.replaceChildren();
      if (location.protocol === 'file:') {
        $('#info-routes').textContent = '1 simulated node';
        const row = document.createElement('div'); row.className = 'info-row';
        row.textContent = 'Node 7319: 4242 (cost 50, two-way) (sample)'; list.append(row);
        return;
      }
      try {
        const rows = await api('/api/routes');
        $('#info-routes').textContent = rows.length + (rows.length === 1 ? ' node' : ' nodes');
        if (!rows.length) { const none = document.createElement('div'); none.className = 'info-row'; none.textContent = 'No route records yet'; list.append(none); return; }
        for (const node of rows) {
          const row = document.createElement('div');
          row.className = 'info-row';
          const label = document.createElement('strong');
          label.textContent = 'Node ' + node.destination;
          const links = (node.links || []).map(l => 'Node ' + l[0] + ' / cost ' + l[1] + ' / ' + (((l[2] & ROUTE_FLAG_TWO_WAY) === ROUTE_FLAG_TWO_WAY) ? 'two-way' : 'one-way'));
          const text = document.createElement('span');
          text.textContent = links.length ? links.join(', ') : 'no links';
          row.append(label, ' → ', text);
          list.append(row);
        }
      } catch (e) { $('#info-routes').textContent = 'unavailable'; }
    }

    async function renderAdminUsers() {
      const list = $('#admin-users-list');
      try {
        const rows = await api('/api/users');
        list.replaceChildren();
        for (const u of rows.users) {
          const row = document.createElement('div');
          row.className = 'info-row';
          const label = document.createElement('strong');
          label.textContent = u.user + (u.admin ? ' (admin)' : '') + (u.enabled === false ? ' (disabled)' : '') + (u.display ? ' / ' + u.display : '');
          const button = (text, fn, secondary) => { const b = document.createElement('button'); b.className = 'name-save' + (secondary ? ' secondary' : ''); b.textContent = text; b.onclick = fn; return b; };
          row.append(label,
            button('Name', () => setUserDisplay(u.user)),
            button('Password', () => setUserPassword(u.user)),
            button(u.admin ? 'Make user' : 'Make admin', () => setUserRole(u.user, !u.admin)),
            button(u.enabled === false ? 'Enable' : 'Disable', () => setUserEnabled(u.user, u.enabled === false)),
            button('Remove', () => removeUser(u.user), true));
          list.append(row);
        }
        if (!rows.users.length) list.textContent = 'No accounts yet';
        const radio = await api('/api/radio');
        $('#radio-info').textContent = 'Radio ' + (radio.frequency_hz / 1000000).toFixed(3) + ' MHz, ' + radio.power_dbm +
          ' dBm, SF' + radio.spreading_factor + '/BW' + radio.bandwidth_khz + ' kHz · key ' + radio.key_fingerprint;
      } catch (e) { list.textContent = 'unavailable'; }
    }

    async function setUserPassword(user) {
      const note = $('#admin-user-note'), pass = $('#admin-user-pass').value;
      if (pass.length < 8) { note.textContent = 'Use at least 8 characters'; return; }
      try {
        const salt = crypto.getRandomValues(new Uint8Array(16));
        await api('/api/users/password', { user, salt: toHex(salt), verifier: toHex(kdf(salt, pass)) });
        $('#admin-user-pass').value = '';
        note.textContent = 'Password changed for ' + user;
        await refresh();
      } catch (e) { note.textContent = e.message === 'unknown_user' ? 'No such account' : 'Password change failed'; }
    }

    async function setUserDisplay(user) {
      const note = $('#admin-user-note'), display = $('#admin-display').value.trim();
      try {
        await api('/api/users/display', { user, display_name: display });
        $('#admin-display').value = '';
        note.textContent = display ? 'Name set for ' + user : 'Name cleared for ' + user;
        await refresh();
      } catch (e) { note.textContent = e.message === 'invalid_display_name' ? 'Invalid or reserved name' : 'Name change failed'; }
    }

    async function setUserRole(user, admin) {
      const note = $('#admin-user-note');
      try {
        await api('/api/users/role', { user, admin });
        note.textContent = admin ? user + ' is now an admin' : user + ' is now a user';
        await refresh();
      } catch (e) { note.textContent = e.message === 'last_admin' ? 'Keep at least one enabled admin' : 'Role change failed'; }
    }

    async function setUserEnabled(user, enabled) {
      const note = $('#admin-user-note');
      try {
        await api('/api/users/enable', { user, enabled });
        note.textContent = enabled ? user + ' enabled' : user + ' disabled';
        await refresh();
      } catch (e) { note.textContent = e.message === 'last_admin' ? 'Keep at least one enabled admin' : 'Change failed'; }
    }

    async function removeUser(user) {
      const note = $('#admin-user-note');
      try {
        await api('/api/users/remove', { user });
        note.textContent = 'Removed ' + user;
        await refresh();
      } catch (e) {
        note.textContent = e.message === 'last_admin' ? 'Keep at least one admin account'
          : e.message === 'unknown_user' ? 'No such account' : 'Remove failed';
      }
    }

    function nameMaxBytes() { return state.max_name_bytes || 20; }

    function countNameBytes() {
      const btn = $('#name-save');
      if (btn.textContent !== 'Save name' && btn.textContent !== 'Saved') btn.textContent = 'Save name';
      const n = new TextEncoder().encode($('#name-input').value).length;
      $('#name-bytes').textContent = n + ' / ' + nameMaxBytes() + ' bytes';
      $('#name-bytes').classList.toggle('warn', n > nameMaxBytes());
      $('#name-save').disabled = n > nameMaxBytes();
      return n;
    }

    async function saveName() {
      if (!auth.admin) { openAuth(); return; }
      const input = $('#name-input'), btn = $('#name-save');
      if (countNameBytes() > nameMaxBytes()) return; /* the button is disabled; belt and braces */
      btn.disabled = true;
      try {
        await api('/api/name', { display_name: input.value });
        state.display_name = input.value.trim();
        headerName.textContent = 'Node ' + state.node_id + ' / ' + state.display_name;
        btn.textContent = 'Saved';
        countNameBytes();
      } catch (e) {
        btn.textContent = e.message === 'reserved_name' ? 'Reserved name' : e.message === 'rate_limited' ? 'Too often, wait' : 'Invalid name';
      } finally { btn.disabled = false; }
    }

    function showSettings() { infoDrawer.hidden = false; $('#cap-input').value = auth.cap || 7; $('#info-node-id').textContent = state.node_id || '—'; $('#name-input').value = state.display_name || ''; $('#name-save').textContent = 'Save name'; countNameBytes(); $('#info-radio').textContent = state.radio || '—'; $('#info-storage').textContent = state.storage && state.storage.preview ? 'Simulated for desktop preview' : (state.storage && state.storage.mounted) ? (state.storage.writable ? 'LittleFS history ready' : 'LittleFS history degraded') : (state.storage && state.storage.state || 'LittleFS unavailable'); showNeighbours(); showRoutes(); }
    function closeSettings() { infoDrawer.hidden = true; }

    document.addEventListener('DOMContentLoaded', async () => {
      backBtn.style.display = 'none';
      sendBtn.disabled = true;
      byteCounter.textContent = '0 characters';
      settingsBtn.onclick = showSettings;
      $('#name-save').onclick = saveName;
      $('#auth-submit').onclick = submitAuth;
      $('#auth-cancel').onclick = closeAuth;
      $('#auth-pass').onkeydown = e => { if (e.key === 'Enter') submitAuth(); };
      $('#wait-now').onclick = () => { if (waitTimer) { clearTimeout(waitTimer); waitTimer = 0; } waitRetry(); };
      $('#wait-leave').onclick = () => { closeWait(); openAuth(); authNote('Left the queue. The node frees your queue slot within a minute.'); };
      $('#cap-save').onclick = async () => {
        try {
          const res = await api('/api/auth/cap', { cap: Number($('#cap-input').value) });
          $('#admin-user-note').textContent = 'Session cap is now ' + res.cap + '.';
          await refresh();
        } catch (e) { $('#admin-user-note').textContent = e.message === 'cap_out_of_range' ? 'Use 4 to 8 sessions' : 'Cap change failed'; }
      };
      $('#history-clear').onclick = async () => {
        if (!confirm('Clear the chat history on this node? The SD archive is not touched.')) return;
        try {
          await api('/api/history/clear', {});
          records.clear(); lastSeq = 0;
          $('#admin-user-note').textContent = 'History cleared.';
          await refresh(); renderMessages();
        } catch (e) { $('#admin-user-note').textContent = 'Clear failed'; }
      };
      $('#auth-open').onclick = async () => {
        if (!auth.signed_in) { openAuth(); return; }
        try { await api('/api/logout', {}); } catch (e) {}
        auth = { ...auth, signed_in: false, admin: false, user: '', sessions: 0 };
        renderAuth();
      };
      $('#name-input').addEventListener('input', countNameBytes);
      closeDrawer.onclick = closeSettings;
      backBtn.onclick = () => chatPane.classList.remove('mobile-chat');
      sendBtn.onclick = sendMessage;
      msgInput.onkeydown = e => { if (e.key === 'Enter' && !e.shiftKey) { e.preventDefault(); sendMessage(); } };
      searchInput.addEventListener('input', () => { const term = searchInput.value.trim().toLowerCase(); document.querySelectorAll('.chat-row').forEach(row => { row.style.display = row.textContent.toLowerCase().includes(term) ? '' : 'none'; }); });
      try {
        await refresh();
        window.meshPollTimer = setInterval(refresh, 2000);
        if (location.hash === '#settings') showSettings();
      }
      catch (e) {
        console.error('UI initialization failed', e);
        const live = $('#live');
        if (live) live.textContent = 'Unable to reach the node. Check your connection; retrying automatically.';
      }
    });
