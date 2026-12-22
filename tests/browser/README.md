# Browser tests

Playwright drives the real page (`src/web/index.html`) against a mock of the
firmware API (`mock-server.mjs`); no node or hardware is needed.

For a persistent desktop preview with sample chat and a simulated admin account:

    node preview.mjs

Open the printed localhost address in a desktop browser. The page uses the real
HTML, CSS and JavaScript source; messages, radio, storage, and account actions
are simulated and do not connect to hardware.

    bun install
    bun run install-browser
    bun test

`/__control` on the mock injects a reboot, a refused send, a refused login or a
neighbour failure, which is how the reconnect and error-state flows are tested.
