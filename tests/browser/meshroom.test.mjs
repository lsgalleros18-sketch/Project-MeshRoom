/* Browser flows for the real page (src/web/index.html) against the mock node
 * API. Run from tests/browser: `bun test`. */
import { afterAll, afterEach, beforeAll, beforeEach, expect, test } from 'bun:test';
import { chromium } from 'playwright';
import { startMock } from './mock-server.mjs';

let browser;
let server;
let page;
let pageErrors;

beforeAll(async () => {
  /* The bundled headless shell is not part of a plain `playwright install
   * chromium`; the full Chromium build is, and runs headless too. */
  browser = await chromium.launch({ executablePath: chromium.executablePath() });
});

afterAll(async () => {
  if (browser) await browser.close();
});

beforeEach(async () => {
  server = await startMock();
  page = await browser.newPage({ viewport: { width: 1200, height: 800 } });
  pageErrors = [];
  page.on('pageerror', (error) => pageErrors.push(error.message));
  await page.goto(server.url);
  await waitText('#chat-list', 'Broadcast');
});

afterEach(async () => {
  expect(pageErrors).toEqual([]);
  await page.close();
  server.stop();
});

async function waitText(selector, text, timeout = 8000) {
  await page.waitForFunction(
    ([sel, needle]) => document.querySelector(sel)?.textContent.includes(needle),
    [selector, text],
    { timeout },
  );
}

async function login(user = 'admin', pass = 'correct horse') {
  await page.waitForSelector('#login-screen', { state: 'visible' });
  await page.fill('#login-user', user);
  await page.fill('#login-pass', pass);
  await page.click('#login-form button[type="submit"]');
  await waitText('#conn-text', 'Web connected', 12000);
}

test('signed-out node shows the full-screen sign-in page and blocks the chat API', async () => {
  server.stop();
  server = await startMock({ signed_in: false, user: '', admin: false, sessions: 0 });
  await page.goto(server.url);
  await page.waitForSelector('#login-screen', { state: 'visible' });
  expect(await page.locator('#app-shell').isVisible()).toBe(false);
  const status = await page.evaluate(async () => (await fetch('/api/messages')).status);
  expect(status).toBe(401);
  const leaked = await page.evaluate(async () => (await (await fetch('/api/state')).json()).node_id);
  expect(leaked).toBeUndefined();

  await login('admin', 'correct horse');
  expect(await page.locator('#login-screen').isVisible()).toBe(false);
  expect(server.state.users.map((u) => u.user)).toEqual(['admin']);
  expect(server.state.users[0].builtin).toBe(true);
});

test('setup skips the optional admin account when all three fields are blank', async () => {
  server.stop();
  server = await startMock({ setup_state: 'unconfigured', node_id: '', display_name: '', signed_in: false, user: '', admin: false });
  await page.goto(server.url);
  await page.waitForSelector('#setup-screen', { state: 'visible' });
  await page.fill('#setup-node-id', '1234');
  await page.fill('#setup-display-name', 'Field Node');
  await page.click('#setup-form button[type="submit"]');
  await waitText('#setup-note', 'Saved. Restarting');
  expect(server.state.setup_state).toBe('configured');
  expect(server.state.users.some((u) => u.user === 'owner')).toBe(false);
  expect(server.state.users.some((u) => u.user === 'admin' && u.builtin)).toBe(true);
});

test('setup validates and saves the admin account', async () => {
  server.stop();
  server = await startMock({ setup_state: 'unconfigured', node_id: '', display_name: '', signed_in: false, user: '', admin: false });
  await page.goto(server.url);
  await page.waitForSelector('#setup-screen', { state: 'visible' });
  expect(await page.textContent('#setup-screen')).toContain('Create an admin account (optional)');
  await page.fill('#setup-node-id', '1234');
  await page.fill('#setup-display-name', 'Field Node');

  await page.fill('#setup-admin-user', 'owner');
  await page.click('#setup-form button[type="submit"]');
  await waitText('#setup-note', 'Fill in username, password and confirm password');
  expect(server.state.setup_state).toBe('unconfigured');

  await page.fill('#setup-admin-pass', 'short');
  await page.fill('#setup-admin-confirm', 'short');
  await page.click('#setup-form button[type="submit"]');
  await waitText('#setup-note', 'at least 8 characters');

  await page.fill('#setup-admin-pass', 'correct horse');
  await page.fill('#setup-admin-confirm', 'different horse');
  await page.click('#setup-form button[type="submit"]');
  await waitText('#setup-note', 'do not match');

  await page.fill('#setup-admin-user', 'admin');
  await page.fill('#setup-admin-confirm', 'correct horse');
  await page.click('#setup-form button[type="submit"]');
  await waitText('#setup-note', 'username cannot be admin');

  await page.fill('#setup-admin-user', 'owner');
  await page.click('#setup-form button[type="submit"]');
  await waitText('#setup-note', 'Saved. Restarting');
  expect(server.state.users.some((u) => u.user === 'owner' && u.admin)).toBe(true);
  expect(server.state.last_setup.salt).toMatch(/^[0-9a-f]{32}$/);
  expect(server.state.last_setup.verifier).toMatch(/^[0-9a-f]{64}$/);
  expect(server.state.last_setup.password).toBeUndefined();
});

test('display name is read-only for non-admins and editable by admins', async () => {
  server.stop();
  server = await startMock({ signed_in: true, user: 'alice', admin: false });
  await page.goto(server.url);
  await waitText('#chat-list', 'Broadcast');
  await page.click('#settings-btn');
  expect(await page.locator('#name-display').isVisible()).toBe(true);
  expect(await page.textContent('#name-display')).toBe('Mesh');
  expect(await page.locator('#name-input').isVisible()).toBe(false);
  expect(await page.locator('#name-bytes').isVisible()).toBe(false);
  expect(await page.locator('#name-save').isVisible()).toBe(false);

  await page.click('#auth-open');
  await page.waitForSelector('#login-screen', { state: 'visible' });
  await login('admin');
  await page.click('#settings-btn');
  expect(await page.locator('#name-display').isVisible()).toBe(false);
  expect(await page.locator('#name-input').isVisible()).toBe(true);
  expect(await page.locator('#name-bytes').isVisible()).toBe(true);
  expect(await page.locator('#name-save').isVisible()).toBe(true);
});

test('signed-in chat shows incoming messages and sends a reply', async () => {
  await waitText('#messages-stream', 'hello mesh');

  await page.fill('#msg-input', 'hi from the browser');
  await page.click('#send-btn');

  await waitText('#messages-stream', 'hi from the browser', 12000);
  expect(await page.inputValue('#msg-input')).toBe('');
  expect(server.state.messages.some((m) => m.outgoing && m.text === 'hi from the browser')).toBe(true);
});

test('admin session opens the admin panel with the built-in admin', async () => {
  await page.click('#settings-btn');
  expect(await page.textContent('#info-auth')).toContain('(admin)');
  expect(await page.locator('#admin-users-panel').isVisible()).toBe(true);
  await waitText('#admin-users-list', 'built-in admin');
  expect(await page.locator('#admin-users-list button').count()).toBe(1);
  expect(await page.textContent('#admin-users-list button')).toBe('Password');
  await page.fill('#admin-user-pass', 'new password');
  await page.click('#admin-users-list button');
  await waitText('#admin-user-note', 'Password changed for admin');
  expect(server.state.users.find((u) => u.user === 'admin').password_changed).toBe(true);
});

test('a node restart clears old messages and shows the new session', async () => {
  await waitText('#messages-stream', 'hello mesh');

  server.control({ reboot: true, text: 'back after restart' });

  await waitText('#messages-stream', 'back after restart', 12000);
  expect(await page.textContent('#messages-stream')).not.toContain('hello mesh');
});

test('settings show node state, neighbours, radio, rename and session cap', async () => {
  server.stop();
  server = await startMock({
    provisioned: true,
    users: [{ user: 'admin', admin: true, enabled: true, display: '' }],
  });
  await page.goto(server.url);
  await waitText('#chat-list', 'Broadcast');

  await page.click('#settings-btn');
  await waitText('#info-neighbours', '1 live / 1 two-way');
  await waitText('#neighbour-list', 'Node 7 / bob / -80 dBm / two-way');
  await waitText('#route-list', 'Node 4242');
  expect(await page.textContent('#route-list')).toContain('Node 7 / cost 1 / two-way');
  expect(await page.locator('#route-list button').count()).toBe(0);
  expect(await page.textContent('#info-node-id')).toBe('4242');
  expect(await page.textContent('#info-storage')).toBe('LittleFS history ready');

  await waitText('#radio-info', '433.000 MHz');

  await page.fill('#name-input', 'Field Node');
  await page.click('#name-save');
  await waitText('#header-name', 'Field Node');
  expect(server.state.display_name).toBe('Field Node');

  await page.fill('#cap-input', '5');
  await page.click('#cap-save');
  await waitText('#admin-user-note', 'Session cap is now 5.');
});

test('send and neighbour failures surface as usable messages', async () => {
  server.control({ send_error: 'queue_full' });

  await page.fill('#msg-input', 'will fail');
  await page.click('#send-btn');
  await waitText('#send-error', 'Node send queue is full');
  expect(await page.inputValue('#msg-input')).toBe('will fail');
  expect(await page.textContent('#messages-stream')).not.toContain('will fail');

  server.control({ send_error: null, neighbours_error: true });
  await page.click('#settings-btn');
  await waitText('#info-neighbours', 'unavailable');
});

test('a full session table waits for a slot and signs in on retry', async () => {
  server.stop();
  server = await startMock({
    signed_in: false, user: '', admin: false, sessions: 0,
    login_position: 2,
  });
  await page.goto(server.url);
  await page.waitForSelector('#login-screen', { state: 'visible' });
  await page.fill('#login-user', 'admin');
  await page.fill('#login-pass', 'correct horse');
  await page.click('#login-form button[type="submit"]');

  await page.waitForSelector('#wait-page', { state: 'visible' });
  expect(await page.textContent('#wait-title')).toBe('All sessions are in use');
  expect(await page.textContent('#wait-position')).toContain('2');

  await page.click('#wait-now');
  await waitText('#conn-text', 'Web connected', 12000);
  expect(await page.locator('#wait-page').isVisible()).toBe(false);
});

test('a full waiting queue says so and leaving returns to sign-in', async () => {
  server.stop();
  server = await startMock({
    signed_in: false, user: '', admin: false, sessions: 0,
    login_error: 'login_queue_full',
  });
  await page.goto(server.url);
  await page.waitForSelector('#login-screen', { state: 'visible' });
  await page.fill('#login-user', 'admin');
  await page.fill('#login-pass', 'correct horse');
  await page.click('#login-form button[type="submit"]');

  await page.waitForSelector('#wait-page', { state: 'visible' });
  expect(await page.textContent('#wait-title')).toBe('Waiting queue is full');

  await page.click('#wait-leave');
  expect(await page.locator('#wait-page').isVisible()).toBe(false);
  expect(await page.locator('#login-screen').isVisible()).toBe(true);
  expect(await page.textContent('#login-note')).toContain('Left the queue.');
});

test('admin opens self-registration and a new account can join', async () => {
  server.stop();
  server = await startMock({
    registration_open: false,
  });
  await page.goto(server.url);
  await waitText('#chat-list', 'Broadcast');

  await page.click('#settings-btn');
  expect(await page.textContent('#reg-save')).toBe('Allow self-registration');
  await page.click('#reg-save');
  await page.waitForFunction(() => document.querySelector('#reg-save')?.textContent === 'Close self-registration');
  expect(server.state.registration_open).toBe(true);

  /* Sign out, then claim a normal account through the now-open door. */
  await page.click('#auth-open');
  await page.waitForSelector('#login-screen', { state: 'visible' });
  expect(await page.locator('#login-register').isVisible()).toBe(true);

  await page.fill('#login-user', 'alice');
  await page.fill('#login-pass', 'correct horse');
  await page.click('#login-register');
  await waitText('#conn-text', 'Web connected', 12000);
  expect(server.state.users.some((u) => u.user === 'alice' && !u.admin)).toBe(true);
});

test('refused login explains what to do next', async () => {
  server.stop();
  server = await startMock({
    signed_in: false, user: '', admin: false, sessions: 0,
    login_error: 'invalid_credentials',
  });
  await page.goto(server.url);
  await page.waitForSelector('#login-screen', { state: 'visible' });
  await page.fill('#login-user', 'admin');
  await page.fill('#login-pass', 'wrong password');
  await page.click('#login-form button[type="submit"]');
  await waitText('#login-note', 'Wrong user or password.');
});

test('unknown username gets a normal challenge and the same refusal', async () => {
  server.stop();
  server = await startMock({ signed_in: false, user: '', admin: false, sessions: 0 });
  await page.goto(server.url);
  await page.waitForSelector('#login-screen', { state: 'visible' });
  await page.fill('#login-user', 'ghost');
  await page.fill('#login-pass', 'whatever');
  const [challenge] = await Promise.all([
    page.waitForResponse((r) => r.url().includes('/api/login/challenge')),
    page.click('#login-form button[type="submit"]'),
  ]);
  expect(challenge.status()).toBe(200);
  expect((await challenge.json()).salt).toMatch(/^[0-9a-f]{32}$/);
  await waitText('#login-note', 'Wrong user or password.');
  expect(server.state.signed_in).toBe(false);
});

test('logout clears local room data, read markers and the chat view', async () => {
  await page.evaluate(() => {
    localStorage.setItem('meshroom-local-room', JSON.stringify([{ seq: 1, local: true, outgoing: true, text: 'secret local note', time_ms: Date.now() }]));
    localStorage.setItem('meshroom-read', JSON.stringify({ '*': 5 }));
  });
  await page.click('#settings-btn');
  await page.click('#auth-open');
  await page.waitForSelector('#login-screen', { state: 'visible' });
  expect(await page.locator('#app-shell').isVisible()).toBe(false);
  expect(await page.evaluate(() => localStorage.getItem('meshroom-local-room'))).toBeNull();
  expect(await page.evaluate(() => localStorage.getItem('meshroom-read'))).toBeNull();
  await login('admin');
  await page.click('.chat-row[data-id="local"]');
  await waitText('#messages-stream', 'Messages here stay on this phone');
  expect(await page.textContent('#messages-stream')).not.toContain('secret local note');
});

test('an incoming DM opens a thread with the sender account and replies go back to it', async () => {
  server.stop();
  server = await startMock({
    signed_in: true,
    user: 'alice',
    admin: false,
    seed: [{ text: 'hi alice', source: '7777', destination: '4242', broadcast: false, to: 'alice', from: 'bob', name: 'Bob' }],
  });
  await page.goto(server.url);
  await waitText('#chat-list', 'bob');
  await page.click('.chat-row[data-id="bob@7777"]');
  await waitText('#messages-stream', 'hi alice');
  await page.fill('#msg-input', 'reply to bob');
  await page.click('#send-btn');
  await waitText('#messages-stream', 'reply to bob', 12000);
  const sent = server.state.messages.filter((m) => m.outgoing && m.text === 'reply to bob');
  expect(sent.length).toBe(1);
  expect(sent[0].destination).toBe('7777');
  expect(sent[0].to).toBe('bob');
});

test('composer enforces UTF-8 limit and preserves text when the node queue is full', async () => {
  await page.fill('#msg-input', 'é'.repeat(109));
  expect(await page.locator('#byte-counter').textContent()).toContain('218 / 217 UTF-8 bytes');
  expect(await page.locator('#send-btn').isDisabled()).toBe(true);

  server.control({ send_error: 'queue_full' });
  await page.fill('#msg-input', 'keep this draft');
  await page.click('#send-btn');
  await waitText('#send-error', 'Node send queue is full');
  expect(await page.inputValue('#msg-input')).toBe('keep this draft');
});

test('the desktop file preview loads sample chat and sends locally', async () => {
  await page.goto(new URL('../../src/web/index.html', import.meta.url).href);
  await waitText('#messages-stream', 'Desktop preview is running with sample data');
  await page.click('#settings-btn');
  expect(await page.textContent('#info-storage')).toBe('Simulated for desktop preview');
  await page.click('#close-drawer');
  await page.fill('#msg-input', 'desktop send');
  await page.click('#send-btn');
  await waitText('#messages-stream', 'desktop send');
});

test('the legacy settings file opens the active Settings drawer', async () => {
  await page.goto(new URL('../../src/web/settings.html', import.meta.url).href);
  await page.waitForFunction(() => !document.querySelector('#info-drawer')?.hidden);
  expect(await page.textContent('#info-storage')).toBe('Simulated for desktop preview');
});
