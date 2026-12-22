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

async function signIn(user = 'admin', pass = 'correct horse') {
  if (!(await page.locator('#info-drawer').isVisible())) await page.click('#settings-btn');
  await page.click('#auth-open');
  await page.fill('#auth-user', user);
  await page.fill('#auth-pass', pass);
  await page.click('#auth-submit');
  await waitText('#info-auth', 'signed in as', 12000);
}

test('first-run setup creates the admin account', async () => {
  await page.click('#settings-btn');
  await page.click('#auth-open');
  expect(await page.textContent('#auth-title')).toBe('Create admin account');

  await page.fill('#auth-pass', 'correct horse');
  await page.click('#auth-submit');

  await waitText('#info-auth', 'signed in as admin (admin)', 12000);
  expect(await page.locator('#admin-users-panel').isVisible()).toBe(true);
  expect(server.state.provisioned).toBe(true);
  expect(server.state.users.map((u) => u.user)).toEqual(['admin']);
});

test('public chat shows incoming messages and sends a reply', async () => {
  await waitText('#messages-stream', 'hello mesh');

  await page.fill('#msg-input', 'hi from the browser');
  await page.click('#send-btn');

  await waitText('#messages-stream', 'hi from the browser', 12000);
  expect(await page.inputValue('#msg-input')).toBe('');
  expect(server.state.messages.some((m) => m.outgoing && m.text === 'hi from the browser')).toBe(true);
});

test('admin login opens the admin panel', async () => {
  server.stop();
  server = await startMock({
    provisioned: true,
    users: [{ user: 'admin', admin: true, enabled: true, display: '' }],
  });
  await page.goto(server.url);
  await waitText('#chat-list', 'Broadcast');

  await signIn();
  expect(await page.textContent('#info-auth')).toContain('(admin)');
  expect(await page.locator('#admin-users-panel').isVisible()).toBe(true);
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

  await signIn();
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
    provisioned: true,
    users: [{ user: 'admin', admin: true, enabled: true, display: '' }],
    login_position: 2,
  });
  await page.goto(server.url);
  await waitText('#chat-list', 'Broadcast');

  await page.click('#settings-btn');
  await page.click('#auth-open');
  await page.fill('#auth-pass', 'correct horse');
  await page.click('#auth-submit');

  await page.waitForSelector('#wait-page', { state: 'visible' });
  expect(await page.textContent('#wait-title')).toBe('All sessions are in use');
  expect(await page.textContent('#wait-position')).toContain('2');

  await page.click('#wait-now');
  await waitText('#info-auth', 'signed in as admin', 12000);
  expect(await page.locator('#wait-page').isVisible()).toBe(false);
});

test('a full waiting queue says so and leaving returns to sign-in', async () => {
  server.stop();
  server = await startMock({
    provisioned: true,
    users: [{ user: 'admin', admin: true, enabled: true, display: '' }],
    login_error: 'login_queue_full',
  });
  await page.goto(server.url);
  await waitText('#chat-list', 'Broadcast');

  await page.click('#settings-btn');
  await page.click('#auth-open');
  await page.fill('#auth-pass', 'correct horse');
  await page.click('#auth-submit');

  await page.waitForSelector('#wait-page', { state: 'visible' });
  expect(await page.textContent('#wait-title')).toBe('Waiting queue is full');

  await page.click('#wait-leave');
  expect(await page.locator('#wait-page').isVisible()).toBe(false);
  expect(await page.locator('#auth-modal').isVisible()).toBe(true);
  expect(await page.textContent('#auth-note')).toContain('Left the queue.');
});

test('admin opens self-registration and a new account can join', async () => {
  server.stop();
  server = await startMock({
    provisioned: true,
    users: [{ user: 'admin', admin: true, enabled: true, display: '' }],
    registration_open: false,
  });
  await page.goto(server.url);
  await waitText('#chat-list', 'Broadcast');

  await signIn();
  expect(await page.textContent('#reg-save')).toBe('Allow self-registration');
  await page.click('#reg-save');
  await page.waitForFunction(() => document.querySelector('#reg-save')?.textContent === 'Close self-registration');
  expect(server.state.registration_open).toBe(true);

  /* Sign out, then claim a normal account through the now-open door. */
  await page.click('#auth-open');
  await waitText('#info-auth', 'not signed in');
  await page.click('#auth-open');
  expect(await page.locator('#auth-register').isVisible()).toBe(true);

  await page.fill('#auth-user', 'alice');
  await page.fill('#auth-pass', 'correct horse');
  await page.click('#auth-register');
  await waitText('#info-auth', 'signed in as alice', 12000);
  expect(server.state.users.some((u) => u.user === 'alice' && !u.admin)).toBe(true);
});

test('refused setup and refused login explain what to do next', async () => {
  server.control({ presence_required: true });
  await page.click('#settings-btn');
  await page.click('#auth-open');
  await page.fill('#auth-pass', 'correct horse');
  await page.click('#auth-submit');
  await waitText('#auth-note', 'Hold BOOT');

  await page.click('#auth-cancel');
  server.stop();
  server = await startMock({
    provisioned: true,
    users: [{ user: 'admin', admin: true, enabled: true, display: '' }],
    login_error: 'invalid_credentials',
  });
  await page.goto(server.url);
  await waitText('#chat-list', 'Broadcast');
  await page.click('#settings-btn');
  await page.click('#auth-open');
  await page.fill('#auth-pass', 'wrong password');
  await page.click('#auth-submit');
  await waitText('#auth-note', 'Wrong user or password.');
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
