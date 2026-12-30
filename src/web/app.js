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
    const headerOpen = $('#header-open');
    const headerAvatar = $('#header-avatar');
    const connText = $('#conn-text');
    const nearbyRow = $('#nearby-row');

    let state = {};
    let selected = '*';
    let peers = new Set();
    let drafts = new Map();
    let boot = 0;
    let lastSeq = 0;
    let sending = false;
    let filter = 'all';
    let lastListKey = '';
    let lastMsgKey = '';
    let nearbyKey = '';
    let readMap = {};
    try { readMap = JSON.parse(localStorage.getItem('meshroom-read') || '{}') || {}; } catch (_) { readMap = {}; }
    const records = new Map();
    msgInput.addEventListener('input', () => {
      drafts.set(selected, msgInput.value);
      autoGrow();
      countBytes();
      updateByteCounterStyle();
    });

    function autoGrow() {
      msgInput.style.height = 'auto';
      msgInput.style.height = Math.min(msgInput.scrollHeight, 104) + 'px';
    }

    function countBytes() {
      const n = new TextEncoder().encode(msgInput.value).length;
      const max = state.max_message_bytes || 120;
      byteCounter.textContent = [...msgInput.value].length + ' characters | ' + n + ' / ' + max + ' UTF-8 bytes';
      byteCounter.hidden = n < 80;
      sendBtn.disabled = sending || n > max || !msgInput.value.trim();
    }

    function setConn(text) { connText.textContent = text; }

    function updateStatus() {
      if (state.radio === 'Ready') {
        statusIndicator.style.background = '#30D158';
        statusIndicator.title = 'Radio ready';
      } else {
        statusIndicator.style.background = '#FF453A';
        statusIndicator.title = 'Radio ' + (state.radio || 'not ready');
      }
    }

    function initials(text) {
      const words = String(text || '').trim().split(/\s+/).filter(Boolean);
      if (!words.length) return '?';
      if (words.length > 1) return (words[0][0] + words[1][0]).toUpperCase();
      return words[0].slice(0, 2).toUpperCase();
    }

    /* History from a fresh boot or a clock-less node can carry time_ms 0; only real dates get a separator. */
    function believableTime(ms) { return Number.isFinite(ms) && ms > 946684800000 && ms < Date.now() + 86400000; }

    function fmtClock(ms) { return new Date(ms).toLocaleTimeString([], { hour: 'numeric', minute: '2-digit' }); }

    function fmtListTime(ms) {
      if (!believableTime(ms)) return '';
      const d = new Date(ms), now = new Date();
      if (d.toDateString() === now.toDateString()) return fmtClock(ms);
      if (d.getFullYear() === now.getFullYear()) return d.toLocaleDateString([], { month: 'short', day: 'numeric' });
      return d.toLocaleDateString([], { month: 'short', day: 'numeric', year: 'numeric' });
    }

    function fmtSeparator(ms) {
      const d = new Date(ms), now = new Date();
      if (d.toDateString() === now.toDateString()) return fmtClock(ms);
      const yesterday = new Date(now); yesterday.setDate(now.getDate() - 1);
      if (d.toDateString() === yesterday.toDateString()) return 'Yesterday ' + fmtClock(ms);
      const date = d.getFullYear() === now.getFullYear()
        ? d.toLocaleDateString([], { month: 'short', day: 'numeric' })
        : d.toLocaleDateString([], { month: 'short', day: 'numeric', year: 'numeric' });
      return date + ', ' + fmtClock(ms);
    }

    function convIdOf(m) {
      if (m.local) return 'local';
      if (isBroadcast(m)) return '*';
      const user = m.outgoing ? m.to : m.from;
      const node = m.outgoing ? m.destination : m.source;
      return user ? user + '@' + node : node;
    }

    function saveRead() { try { localStorage.setItem('meshroom-read', JSON.stringify(readMap)); } catch (_) {} }

    function markRead(id) {
      let max = 0;
      for (const m of records.values()) if (!m.outgoing && !m.local && convIdOf(m) === id) max = Math.max(max, m.seq);
      if (max > (readMap[id] || 0)) { readMap[id] = max; saveRead(); }
    }

    /* MeshRoom and Local Room stay pinned; other chats sort by newest message. */
    function conversations() {
      const convs = new Map();
      const ensure = id => {
        if (!convs.has(id)) convs.set(id, { id, name: '', detail: '', preview: '', time: 0, seq: -1, maxIn: 0, latest: null, pinned: 0 });
        return convs.get(id);
      };
      ensure('*').pinned = 1;
      ensure('local').pinned = 2;
      for (const id of peers) { const c = ensure(id); if (!c.name) nameConv(c); }
      for (const m of records.values()) {
        const id = m.local ? 'local' : convIdOf(m);
        const c = ensure(id);
        if (!c.name) nameConv(c, m);
        if (!m.outgoing && !m.local) c.maxIn = Math.max(c.maxIn, m.seq);
        if (m.seq >= c.seq) { c.seq = m.seq; c.latest = m; c.time = m.time_ms || 0; }
      }
      for (const c of convs.values()) {
        const latest = c.latest;
        const text = latest ? latest.text : '';
        if (c.id === '*') {
          c.name = 'MeshRoom';
          c.preview = 'Broadcast' + (latest ? ' \u00b7 ' + (latest.outgoing ? 'You: ' : '') + text : ' \u00b7 Everyone on the mesh');
        } else if (c.id === 'local') {
          c.name = 'Local Room';
          c.preview = 'Only on this phone' + (latest ? ' \u00b7 ' + text : '');
        } else {
          c.preview = latest ? (latest.outgoing ? 'You: ' : '') + text : (c.detail || 'Direct message');
        }
        c.unread = c.id !== 'local' && c.maxIn > (readMap[c.id] || 0);
      }
      return [...convs.values()].sort((a, b) => (a.pinned - b.pinned) || (b.time - a.time) || (b.seq - a.seq));
    }

    function nameConv(c, m) {
      if (c.id === '*') { c.name = 'MeshRoom'; return; }
      if (c.id === 'local') { c.name = 'Local Room'; return; }
      if (c.id.includes('@')) {
        const at = c.id.lastIndexOf('@');
        c.name = c.id.slice(0, at);
        c.detail = 'Node ' + c.id.slice(at + 1);
        return;
      }
      c.name = m && m.name && !m.outgoing ? m.name : 'Node ' + c.id;
    }

    function renderList() {
      const list = $('#chat-list');
      const term = searchInput.value.trim().toLowerCase();
      const rows = conversations();
      const key = selected + '|' + filter + '|' + term + '|' + rows.map(c => [c.id, c.name, c.preview, c.time, c.unread, c.pinned].join('~')).join('|');
      if (key === lastListKey) return;
      lastListKey = key;
      const listTop = list.scrollTop;
      list.replaceChildren();
      for (const c of rows) {
        const row = document.createElement('button');
        row.type = 'button';
        row.className = 'chat-row' + (selected === c.id ? ' active' : '');
        row.dataset.id = c.id;
        const show = (filter === 'all' || (filter === 'unread' && c.unread) || (filter === 'direct' && c.id !== '*' && c.id !== 'local'))
          && (!term || (c.name + ' ' + c.preview + ' ' + c.id).toLowerCase().includes(term));
        row.hidden = !show;
        const dot = document.createElement('span');
        dot.className = 'unread-dot' + (c.unread ? ' on' : '');
        const avatar = document.createElement('span');
        avatar.className = 'avatar' + (c.id === '*' ? ' mesh' : '');
        avatar.textContent = initials(c.name);
        const body = document.createElement('span');
        body.className = 'chat-row-body';
        const top = document.createElement('span');
        top.className = 'chat-row-top';
        const name = document.createElement('span');
        name.className = 'chat-row-name';
        name.textContent = c.name;
        const time = document.createElement('span');
        time.className = 'chat-row-time';
        time.textContent = fmtListTime(c.time);
        top.append(name, time);
        const bottom = document.createElement('span');
        bottom.className = 'chat-row-bottom';
        const preview = document.createElement('span');
        preview.className = 'chat-row-preview';
        preview.textContent = c.preview;
        const chev = document.createElement('span');
        chev.className = 'chevron';
        bottom.append(preview, chev);
        body.append(top, bottom);
        row.append(dot, avatar, body);
        row.onclick = () => select(c.id);
        list.append(row);
      }
      list.scrollTop = listTop;
    }

    /* Conversations are the nodes and accounts the history mentions. */
    function refreshPeers() {
      for (const m of records.values()) {
        if (m.local || isBroadcast(m)) continue;
        if (m.outgoing && m.destination === state.node_id) continue;
        if (!m.outgoing && m.source === state.node_id) continue;
        const user = m.outgoing ? m.to : m.from;
        if (user) peers.add(user + '@' + (m.outgoing ? m.destination : m.source));
        else peers.add(m.outgoing ? m.destination : m.source);
      }
    }

    function headerTitle() {
      if (selected === '*') return state.display_name || 'MeshRoom';
      if (selected === 'local') return 'Local Room';
      if (selected.includes('@')) return selected.slice(0, selected.lastIndexOf('@'));
      return 'Node ' + selected;
    }

    function updateHeader() {
      const title = headerTitle();
      headerName.textContent = title;
      headerAvatar.textContent = initials(title);
    }

    function select(id) {
      drafts.set(selected, msgInput.value);
      selected = id;
      markRead(id);
      msgInput.value = drafts.get(id) || '';
      autoGrow();
      countBytes();
      updateByteCounterStyle();
      updateHeader();
      document.body.classList.add('mobile-chat');
      renderList();
      renderMessages(true);
    }

    function closeChat() { document.body.classList.remove('mobile-chat'); }

    function renderMessages(forceBottom = false) {
      const filtered = [...records.values()].filter(inConversation).sort((a, b) => a.seq - b.seq);
      const key = selected + JSON.stringify(filtered.map(m => [m.seq, m.outgoing, m.status, m.text, m.name, m.source, m.to, m.from, m.sealed, m.origin, m.unconfirmed, m.time_ms]));
      if (key === lastMsgKey && !forceBottom) return;
      lastMsgKey = key;
      const oldScrollTop = messagesStream.scrollTop;
      const wasAtBottom = messagesStream.scrollHeight - messagesStream.clientHeight < 40;
      messagesStream.replaceChildren();
      if (!filtered.length) {
        const empty = document.createElement('p');
        empty.className = 'empty-state';
        empty.textContent = selected === '*' ? 'No messages yet. Say hello to the mesh.' : selected === 'local' ? 'Messages here stay on this phone.' : 'No messages yet.';
        messagesStream.append(empty);
        return;
      }
      let lastOutSeq = 0;
      for (const m of filtered) if (m.outgoing) lastOutSeq = Math.max(lastOutSeq, m.seq);
      const groups = [];
      for (const m of filtered) {
        const side = m.outgoing ? 'out' : 'in';
        const who = side === 'out' ? 'out' : (m.source || '') + '|' + (m.to || '');
        const t = believableTime(m.time_ms) ? m.time_ms : 0;
        const prev = groups[groups.length - 1];
        const sameDay = t && prev && prev.lastT && new Date(t).toDateString() === new Date(prev.lastT).toDateString();
        const close = !t || !prev || !prev.lastT || (t >= prev.lastT && t - prev.lastT < 5 * 60 * 1000 && sameDay);
        if (prev && prev.side === side && prev.who === who && close) {
          prev.items.push(m);
          prev.lastT = t || prev.lastT;
        } else {
          groups.push({ side, who, items: [m], lastT: t });
        }
      }
      let prevSide = '';
      let prevTime = 0;
      for (const g of groups) {
        const t0 = believableTime(g.items[0].time_ms) ? g.items[0].time_ms : 0;
        const newDay = t0 && (!prevTime || new Date(t0).toDateString() !== new Date(prevTime).toDateString());
        if (t0 && (newDay || t0 - prevTime >= 60 * 60 * 1000)) {
          const sep = document.createElement('div');
          sep.className = 'day-sep';
          sep.textContent = fmtSeparator(t0);
          messagesStream.append(sep);
        }
        const group = document.createElement('div');
        group.className = 'msg-group ' + g.side + ((prevSide && (prevSide !== g.side || (t0 && prevTime && t0 - prevTime >= 5 * 60 * 1000))) ? ' spaced' : '');
        const col = document.createElement('div');
        col.className = 'msg-content-col';
        const first = g.items[0];
        if (g.side === 'in' && selected === '*' && !first.local) {
          const label = document.createElement('span');
          label.className = 'sender-label';
          label.textContent = (first.name ? first.name + ' \u00b7 ' : '') + 'Node ' + (first.source || '?');
          col.append(label);
        }
        g.items.forEach((item, idx) => {
          const bubble = document.createElement('div');
          bubble.className = 'bubble' + (idx === g.items.length - 1 ? ' tail' : '');
          bubble.textContent = item.text;
          col.append(bubble);
          const labels = [];
          if (item.to) labels.push('Private to ' + item.to + (item.sealed ? ' (sealed)' : ''));
          if (item.origin === 'recovered') labels.push('Restored from SD');
          if (item.unconfirmed) labels.push('Unconfirmed after restart');
          if (item.outgoing && !isBroadcast(item) && !item.local && item.status === 'Sent, awaiting confirmation') labels.push('No ACK timeout configured');
          if (item.outgoing && item.seq === lastOutSeq && item.status) labels.push(item.status);
          if (labels.length) {
            const receipt = document.createElement('div');
            receipt.className = 'msg-receipt' + (item.outgoing ? ' out' : '');
            receipt.textContent = labels.join(' \u00b7 ');
            col.append(receipt);
          }
        });
        group.append(col);
        messagesStream.append(group);
        prevSide = g.side;
        if (t0) prevTime = t0;
      }
      if (forceBottom || wasAtBottom) messagesStream.scrollTop = messagesStream.scrollHeight;
      else messagesStream.scrollTop = oldScrollTop;
    }

    function inConversation(m) {
      if (selected === 'local') return m.local === true;
      if (selected === '*') return m.broadcast === true || (m.broadcast === undefined && m.destination === '*');
      if (selected.includes('@')) {
        const at = selected.lastIndexOf('@'), user = selected.slice(0, at), node = selected.slice(at + 1);
        if (isBroadcast(m)) return false;
        return m.outgoing ? (m.to === user && m.destination === node) : (m.from === user && m.source === node);
      }
      if (m.outgoing) return m.destination === selected && !m.to;
      return !isBroadcast(m) && m.source === selected && !m.to;
    }

    function isBroadcast(m) {
      return m.broadcast === true || (m.broadcast === undefined && m.destination === '*');
    }

    function localRecords() {
      try { return JSON.parse(localStorage.getItem('meshroom-local-room') || '[]'); }
      catch (_) { return []; }
    }

    function saveLocalRecord(item) {
      try {
        const rows = localRecords(); rows.push(item);
        localStorage.setItem('meshroom-local-room', JSON.stringify(rows.slice(-100)));
      } catch (_) {}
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
        const adminUser = $('#setup-admin-user').value.trim(), adminPass = $('#setup-admin-pass').value, adminConfirm = $('#setup-admin-confirm').value;
        const body = { node_id, display_name };
        const anyAdmin = adminUser || adminPass || adminConfirm;
        const someAdmin = adminUser && adminPass && adminConfirm;
        if (anyAdmin && !someAdmin) { note.textContent = 'Fill in username, password and confirm password, or leave all three empty.'; return; }
        if (someAdmin) {
          if (adminUser.toLowerCase() === 'admin') { note.textContent = 'The username cannot be admin.'; return; }
          if (adminPass.length < 8) { note.textContent = 'Admin password needs at least 8 characters.'; return; }
          if (adminPass !== adminConfirm) { note.textContent = 'Admin passwords do not match.'; return; }
          note.textContent = 'Hashing admin password…';
          const salt = crypto.getRandomValues(new Uint8Array(16));
          body.user = adminUser; body.salt = toHex(salt); body.verifier = toHex(kdf(salt, adminPass));
        }
        note.textContent = 'Saving setup…';
        try { await api('/api/setup', body); note.textContent = 'Saved. Restarting…'; setTimeout(() => location.reload(), 1800); }
        catch (err) {
          const messages = { admin_username_reserved: 'The username cannot be admin.', invalid_admin_account: 'Check the admin username and password.', user_exists: 'That account already exists.', admin_required: 'Create an admin account.' };
          note.textContent = messages[err.message] || err.message || 'Setup could not be saved.';
        }
      };
    }

    let hadSession = false;
    /* Logout, expiry and user switch must leave nothing for the next account. */
    function clearSessionData() {
      records.clear(); peers.clear(); drafts.clear(); readMap = {};
      try { localStorage.removeItem('meshroom-read'); localStorage.removeItem('meshroom-local-room'); } catch (_) {}
      lastSeq = 0; boot = 0; lastListKey = ''; lastMsgKey = ''; nearbyKey = '';
      selected = '*'; msgInput.value = ''; msgInput.style.height = 'auto';
      byteCounter.hidden = true; sendBtn.disabled = true;
      nearbyRow.replaceChildren(); nearbyRow.hidden = true;
      infoDrawer.hidden = true;
    }
    function signedOut(note) {
      clearSessionData();
      auth = { ...auth, signed_in: false, admin: false, user: '', sessions: 0 };
      renderAuth();
      renderGate();
      if (note) $('#login-note').textContent = note;
    }
    function renderGate() {
      const configured = state.setup_state === 'configured';
      const showLogin = configured && !auth.signed_in;
      $('#app-shell').hidden = !configured || !auth.signed_in;
      $('#login-screen').hidden = !showLogin;
      if (showLogin) {
        const reg = $('#login-register');
        reg.hidden = !auth.registration_open;
        reg.textContent = 'Create account';
        $('#login-note').textContent = '';
      }
    }
    function renderAuth() {
      const label = auth.signed_in ? ('signed in as ' + auth.user + (auth.admin ? ' (admin)' : '')) : 'not signed in';
      $('#info-auth').textContent = label;
      $('#auth-open').textContent = 'Sign out';
      $('#admin-users-panel').hidden = !auth.admin;
      $('#name-display').textContent = state.display_name || '\u2014';
      $('#name-display').hidden = !!auth.admin;
      $('#name-field').hidden = !auth.admin;
      $('#name-save').hidden = !auth.admin;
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
      const user = $('#login-user').value.trim(), password = $('#login-pass').value;
      if (!user || password.length < 8) { $('#login-note').textContent = 'Use at least 8 characters.'; return; }
      authBusy = true; $('#login-note').textContent = 'Creating account...';
      try {
        const salt = crypto.getRandomValues(new Uint8Array(16));
        await api('/api/auth/register', { user, salt: toHex(salt), verifier: toHex(kdf(salt, password)) });
        const res = await signIn(user, password);
        if (res.error === 'queued') { startWaiting(user, password, res.position); return; }
        $('#login-pass').value = ''; await refresh();
      } catch (e) {
        if (e.message === 'login_queue_full') { startWaiting(user, password, 0); return; }
        $('#login-note').textContent = e.message === 'registration_closed' ? 'Self-registration is closed on this node.'
          : e.message === 'user_exists' ? 'That account already exists; sign in instead.'
          : 'Registration failed: ' + (e.message || 'unknown error');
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
        closeWait(); $('#login-pass').value = ''; await refresh();
        return;
      } catch (e) {
        waitBusy = false;
        if (e.message === 'login_queue_full') { scheduleWait(0); return; }
        closeWait(); $('#login-pass').value = '';
        $('#login-note').textContent = e.message === 'locked' ? 'Locked after 5 failures. Try again in 5 minutes.'
          : e.message === 'rate_limited' ? 'Too many attempts. Wait a minute and try again.'
          : e.message === 'invalid_credentials' ? 'Sign-in was refused. Check the account and password.'
          : 'Stopped waiting: ' + (e.message || 'the node is unreachable') + '.';
      }
    }

    async function submitLogin() {
      if (authBusy) return;
      const user = $('#login-user').value.trim(), password = $('#login-pass').value, btn = $('#login-form button[type="submit"]');
      if (!user || !password) { $('#login-note').textContent = 'Enter your username and password.'; return; }
      authBusy = true; btn.disabled = true; $('#login-note').textContent = 'Signing in...';
      try {
        const res = await signIn(user, password);
        if (res.error === 'queued') { startWaiting(user, password, res.position); return; }
        $('#login-pass').value = ''; await refresh();
      } catch (e) {
        if (e.message === 'login_queue_full') { startWaiting(user, password, 0); return; }
        $('#login-note').textContent = e.message === 'locked' ? 'Locked after 5 failures. Try again in 5 minutes.'
          : e.message === 'rate_limited' ? 'Too many attempts. Wait a minute and try again.'
          : e.message === 'invalid_credentials' ? 'Wrong user or password.'
          : 'Sign-in failed: ' + (e.message || 'unknown error');
      } finally { authBusy = false; btn.disabled = false; }
    }

    async function refresh() {
      if (location.protocol === 'file:') {
        state = { setup_state: 'configured', node_id: '4242', boot_id: 1, display_name: 'Desktop Preview', ap: 'Preview', radio: 'Ready', max_message_bytes: 120, max_name_bytes: 20,
          storage: { mounted: true, writable: true, state: 'demo storage', preview: true }, waiting_retry: 0 };
        auth = { provisioned: true, signed_in: true, admin: true, user: 'preview', sessions: 1, cap: 7 };
        if (!records.size) {
          records.set('preview:1', { seq: 1, id: 1, handle: 1, source: '7319', destination: '*', broadcast: true,
            outgoing: false, name: 'Field Node', text: 'Desktop preview is running with sample data. Messages here are only simulated.', status: 'Sample message', time_ms: Date.now() });
          lastSeq = 1;
        }
        renderAuth();
        renderGate();
        updateHeader();
        updateStatus();
        setConn('Desktop preview');
        markRead(selected);
        refreshPeers(); loadNearby(); renderList(); renderMessages(); countBytes(); updateByteCounterStyle();
        statusIndicator.title = 'Desktop preview · sample data · no node connected';
        return;
      }
      try {
        state = await api('/api/state');
        if (state.setup_state !== 'configured') {
          showSetup(state);
          renderAuth(); renderGate();
          return;
        }
        const before = auth;
        auth = await api('/api/auth');
        if (before.signed_in && auth.signed_in && before.user && before.user !== auth.user) clearSessionData();
        if (!auth.signed_in) {
          if (before.signed_in) { hadSession = false; signedOut('Session ended. Sign in again.'); }
          else { renderAuth(); renderGate(); }
          updateStatus(); setConn('Sign in to continue');
          return;
        }
        hadSession = true;
        renderAuth(); renderGate();
        let batch = await api('/api/messages?since=' + lastSeq);
        if (batch.reset || boot !== state.boot_id) { records.clear(); lastSeq = 0; boot = state.boot_id; batch = await api('/api/messages?since=0'); }
        for (const item of batch.messages) records.set(item.outgoing ? 'out:' + item.handle : 'in:' + item.seq, item);
        for (const item of localRecords()) records.set('local:' + item.seq, item);
        lastSeq = Math.max(lastSeq, batch.sequence);
        while (batch.more) { batch = await api('/api/messages?since=' + lastSeq); for (const item of batch.messages) records.set(item.outgoing ? 'out:' + item.handle : 'in:' + item.seq, item); lastSeq = Math.max(lastSeq, batch.sequence); }
        markRead(selected);
        updateHeader();
        updateStatus();
        setConn('Web connected · Node ' + state.node_id);
        refreshPeers();
        loadNearby();
        renderList();
        renderMessages();
        const store = state.storage || {};
        const storeText = store.mounted ? (store.writable ? 'LittleFS history ready' : 'LittleFS history degraded') : (store.state || 'LittleFS unavailable');
        statusIndicator.title = 'Web connected / AP ' + state.ap + ' / LoRa ' + state.radio + ' / ' + storeText;
        if (!infoDrawer.hidden) { showNeighbours(); showRoutes(); }
        if (!infoDrawer.hidden && auth.admin) renderAdminUsers();
      } catch (e) {
        if (e.message === 'login_required') {
          hadSession = false;
          signedOut('Session ended. Sign in again.');
          updateStatus(); setConn('Sign in to continue');
          return;
        }
        statusIndicator.style.background = '#FF453A';
        statusIndicator.title = 'Node disconnected';
        setConn('Node offline · retrying');
        const live = $('#live');
        if (!records.size && live) live.textContent = 'Unable to reach the node. Check your connection; retrying automatically.';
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

    /* Nearby row: neighbours from /api/neighbours, rebuilt only when the set changes. */
    async function loadNearby() {
      let rows = [];
      if (location.protocol === 'file:') {
        rows = [{ node: 7319, rssi: -80, bars: 4, two_way: true, user: '', verified: false }];
      } else {
        try { rows = await api('/api/neighbours'); } catch (_) { return; }
      }
      if (!Array.isArray(rows)) rows = [];
      const key = JSON.stringify(rows);
      if (key === nearbyKey) return;
      nearbyKey = key;
      nearbyRow.replaceChildren();
      nearbyRow.hidden = !rows.length;
      for (const nb of rows) {
        const item = document.createElement(nb.user ? 'button' : 'div');
        if (nb.user) item.type = 'button';
        item.className = 'nearby-item';
        const label = nb.user || 'Node ' + nb.node;
        const avatar = document.createElement('span');
        avatar.className = 'avatar lg';
        avatar.textContent = initials(label);
        const name = document.createElement('span');
        name.className = 'nearby-name';
        name.textContent = label;
        const signal = document.createElement('span');
        signal.className = 'signal';
        signal.title = (nb.bars || 0) + ' of 4 bars';
        for (let i = 0; i < 4; i++) {
          const bar = document.createElement('i');
          if (i < (nb.bars || 0)) bar.className = 'on';
          signal.append(bar);
        }
        item.append(avatar, name, signal);
        if (nb.user) item.onclick = () => { const address = nb.user + '@' + nb.node; peers.add(address); select(address); };
        nearbyRow.append(item);
      }
    }

    async function openRecipientPicker() {
      if (!auth.signed_in) return;
      let rows = [];
      try { rows = (await api('/api/accounts')).accounts || []; } catch (_) { rows = []; }
      try {
        for (const nb of await api('/api/neighbours'))
          if (nb.user) rows.push({ address: nb.user + '@' + nb.node, user: nb.user, display: '' });
      } catch (_) {}
      const list = $('#recipient-list');
      list.replaceChildren();
      const seen = new Set();
      for (const r of rows) {
        if (!r.address || seen.has(r.address)) continue;
        seen.add(r.address);
        const b = document.createElement('button');
        b.type = 'button';
        b.className = 'name-save secondary';
        b.textContent = r.address + (r.display && r.display !== r.user ? ' \u00b7 ' + r.display : '');
        b.onclick = () => { peers.add(r.address); select(r.address); $('#recipient-modal').hidden = true; };
        list.append(b);
      }
      if (!rows.length) list.textContent = 'No known accounts yet.';
      $('#recipient-modal').hidden = false;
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
          label.textContent = u.user + (u.builtin ? ' (built-in admin)' : u.admin ? ' (admin)' : '') + (u.enabled === false ? ' (disabled)' : '') + (u.display ? ' / ' + u.display : '');
          const button = (text, fn, secondary) => { const b = document.createElement('button'); b.className = 'name-save' + (secondary ? ' secondary' : ''); b.textContent = text; b.onclick = fn; return b; };
          row.append(label);
          if (u.builtin) row.append(button('Password', () => setUserPassword(u.user)));
          else row.append(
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
          ' dBm, SF' + radio.spreading_factor + '/BW' + radio.bandwidth_khz + ' kHz · key ' +
          (radio.key_fingerprint || 'none (radio off)');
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
      } catch (e) { note.textContent = e.message === 'unknown_user' ? 'No such account' : e.message === 'builtin_admin' ? 'The built-in admin password cannot be changed' : 'Password change failed'; }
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
      if (!auth.admin) return;
      const input = $('#name-input'), btn = $('#name-save');
      if (countNameBytes() > nameMaxBytes()) return; /* the button is disabled; belt and braces */
      btn.disabled = true;
      try {
        await api('/api/name', { display_name: input.value });
        state.display_name = input.value.trim();
        updateHeader();
        btn.textContent = 'Saved';
        countNameBytes();
      } catch (e) {
        btn.textContent = e.message === 'reserved_name' ? 'Reserved name' : e.message === 'rate_limited' ? 'Too often, wait' : 'Invalid name';
      } finally { btn.disabled = false; }
    }

    function showSettings() { infoDrawer.hidden = false; $('#cap-input').value = auth.cap || 7; $('#info-node-id').textContent = state.node_id || '—'; $('#name-input').value = state.display_name || ''; $('#name-save').textContent = 'Save name'; countNameBytes(); $('#info-radio').textContent = state.radio || '—'; $('#info-storage').textContent = state.storage && state.storage.preview ? 'Simulated for desktop preview' : (state.storage && state.storage.mounted) ? (state.storage.writable ? 'LittleFS history ready' : 'LittleFS history degraded') : (state.storage && state.storage.state || 'LittleFS unavailable'); showNeighbours(); showRoutes(); }
    function closeSettings() { infoDrawer.hidden = true; }

    document.addEventListener('DOMContentLoaded', async () => {
      sendBtn.disabled = true;
      byteCounter.textContent = '0 characters';
      byteCounter.hidden = true;
      settingsBtn.onclick = showSettings;
      headerOpen.onclick = showSettings;
      $('#name-save').onclick = saveName;
      $('#new-dm-btn').onclick = openRecipientPicker;
      $('#recipient-close').onclick = () => { $('#recipient-modal').hidden = true; };
      $('#login-form').onsubmit = e => { e.preventDefault(); submitLogin(); };
      $('#login-register').onclick = registerAccount;
      $('#wait-now').onclick = () => { if (waitTimer) { clearTimeout(waitTimer); waitTimer = 0; } waitRetry(); };
      $('#wait-leave').onclick = () => { closeWait(); signedOut(); $('#login-note').textContent = 'Left the queue. The node frees your queue slot within a minute.'; };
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
        if (!auth.signed_in) return;
        try { await api('/api/logout', {}); } catch (e) {}
        hadSession = false;
        signedOut();
      };
      $('#name-input').addEventListener('input', countNameBytes);
      closeDrawer.onclick = closeSettings;
      backBtn.onclick = closeChat;
      sendBtn.onclick = sendMessage;
      msgInput.onkeydown = e => { if (e.key === 'Enter' && !e.shiftKey) { e.preventDefault(); sendMessage(); } };
      searchInput.addEventListener('input', renderList);
      document.querySelectorAll('.chip').forEach(chip => {
        chip.onclick = () => {
          filter = chip.dataset.filter;
          document.querySelectorAll('.chip').forEach(c => c.classList.toggle('active', c === chip));
          renderList();
        };
      });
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
