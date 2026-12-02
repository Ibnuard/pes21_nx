import { defineConfig } from '@playwright/test';
export default defineConfig({
  testDir: './tests', testMatch: '**/*.browser.mjs', workers: 1,
  timeout: 240000, expect: { timeout: 15000 },
  outputDir: '../../local-debug/playlist-web/playwright',
  use: { browserName: 'chromium', channel: 'chrome', baseURL: 'http://127.0.0.1:4179', viewport: { width: 1440, height: 1000 }, acceptDownloads: true },
  webServer: { command: 'npm run preview', url: 'http://127.0.0.1:4179', reuseExistingServer: true },
});
