import { startMock } from './mock-server.mjs';

const server = await startMock({
  provisioned: true,
  users: [{ user: 'admin', admin: true, enabled: true, display: '', builtin: true }],
  messages: [
    {
      seq: 1, origin_seq: 1, read: false, id: 1, handle: 0, time_ms: Date.now(),
      epoch_ms: Date.now(), outgoing: false, source: '7777', destination: '*',
      broadcast: true, to: '', sealed: false, name: 'Field Node', text: 'Welcome to the desktop preview.',
      status: 'Received', origin: 'ram', unconfirmed: false,
    },
  ],
  seq: 1,
  next_id: 1,
});

console.log(`MeshRoom desktop preview: ${server.url}`);
console.log('Simulated node only. Press Ctrl+C to stop.');

process.on('SIGINT', () => {
  server.stop();
  process.exit(0);
});
process.on('SIGTERM', () => {
  server.stop();
  process.exit(0);
});
