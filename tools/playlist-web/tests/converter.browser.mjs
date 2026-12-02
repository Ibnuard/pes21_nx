import { test, expect } from '@playwright/test';
import { execFileSync } from 'node:child_process';
import { readFileSync, writeFileSync, mkdirSync } from 'node:fs';
import { resolve } from 'node:path';
import { unzipSync } from 'fflate';
import { validateProfile } from '../src/profile.mjs';

const output = resolve('../../local-debug/playlist-web');
mkdirSync(output, { recursive: true });
const ffmpeg = execFileSync('python', ['-c', 'import imageio_ffmpeg; print(imageio_ffmpeg.get_ffmpeg_exe())'], { encoding: 'utf8', windowsHide: true }).trim();
const media = name => resolve(output, name);
const generate = args => execFileSync(ffmpeg, ['-hide_banner', '-loglevel', 'error', '-y', ...args], { windowsHide: true });
test.beforeAll(() => {
  generate(['-f', 'lavfi', '-i', 'sine=frequency=523:duration=2:sample_rate=44100', '-c:a', 'pcm_s16le', media('Nada & test.wav')]);
  generate(['-f', 'lavfi', '-i', 'sine=frequency=700:duration=2', '-c:a', 'aac', '-f', 'mp4', media('AAC bukan MP3.mp3')]);
  generate(['-f', 'lavfi', '-i', 'color=c=black:s=32x32:d=1', '-c:v', 'mpeg4', '-an', media('silent.mp4')]);
  generate(['-f', 'lavfi', '-i', 'sine=frequency=400:duration=600:sample_rate=22050', '-c:a', 'pcm_s16le', media('Long cancel.wav')]);
  writeFileSync(media('broken.mp3'), 'this is not an audio file');
});

test('real conversion, manual start, download, ZIP, cancel/retry and responsive controls', async ({ page }) => {
  const errors = [], requests = [];
  page.on('pageerror', error => errors.push(error.message));
  page.on('request', request => requests.push({ method: request.method(), url: request.url() }));
  await page.goto('/');
  await page.evaluate(() => document.fonts.ready);
  await expect(page.locator('#convert-button')).toBeDisabled();
  await page.screenshot({ path: media('desktop-empty.png'), fullPage: true });
  await page.locator('#file-input').setInputFiles([media('Nada & test.wav'), media('AAC bukan MP3.mp3'), media('silent.mp4'), media('broken.mp3')]);
  await expect(page.locator('.track')).toHaveCount(4);
  await expect(page.locator('.track-state').first()).toHaveText('Menunggu');
  expect(requests.filter(item => item.url.includes('jsdelivr'))).toHaveLength(0);
  for (const size of [{ width: 1024, height: 576 }, { width: 390, height: 844 }, { width: 320, height: 568 }]) {
    await page.setViewportSize(size);
    const box = await page.locator('#convert-button').boundingBox();
    expect(box.x).toBeGreaterThanOrEqual(0);
    expect(box.y + box.height).toBeLessThanOrEqual(size.height);
    expect(await page.evaluate(() => document.documentElement.scrollWidth <= innerWidth)).toBeTruthy();
  }
  await page.setViewportSize({ width: 390, height: 844 });
  await page.screenshot({ path: media('mobile-queue.png'), fullPage: true });
  await page.getByRole('button', { name: 'Panduan' }).click();
  await expect(page.locator('#help-dialog')).toBeVisible();
  await page.keyboard.press('Escape');
  await page.setViewportSize({ width: 1440, height: 1000 });
  await page.locator('#convert-button').click();
  await expect(page.locator('#status-text')).toHaveText('2 MP3 siap untuk playlist.', { timeout: 120000 });
  await expect(page.locator('.track.ready')).toHaveCount(2);
  await expect(page.locator('.track.error')).toHaveCount(2);
  await expect(page.locator('.track.error').first()).toContainText('tidak memiliki audio');
  for (const link of await page.locator('.track.ready a[download]').all()) {
    const downloadEvent = page.waitForEvent('download');
    await link.click();
    const download = await downloadEvent;
    const target = media(download.suggestedFilename());
    await download.saveAs(target);
    validateProfile(new Uint8Array(readFileSync(target)));
    const pcm = execFileSync(ffmpeg, ['-v', 'error', '-xerror', '-i', target, '-f', 's16le', '-'], { windowsHide: true });
    expect(pcm.length).toBeGreaterThan(300000);
    expect(pcm.length).toBeLessThan(500000);
  }
  await page.screenshot({ path: media('desktop-results.png'), fullPage: true });
  const zipEvent = page.waitForEvent('download');
  await page.locator('#zip-button').click();
  const zip = await zipEvent;
  const zipPath = media('playlist-results.zip'); await zip.saveAs(zipPath);
  const zipped = unzipSync(new Uint8Array(readFileSync(zipPath)));
  expect(Object.keys(zipped)).toHaveLength(2);
  Object.values(zipped).forEach(validateProfile);
  await page.locator('#clear-button').click();
  await page.locator('#file-input').setInputFiles(media('Long cancel.wav'));
  await page.locator('#convert-button').click();
  await expect(page.locator('#status-text')).toContainText('Mengonversi');
  await page.locator('#cancel-button').click();
  await expect(page.locator('#status-text')).toHaveText('Konversi dibatalkan.');
  await expect(page.locator('.track-state')).toContainText('Dibatalkan');
  await page.locator('#clear-button').click();
  await page.locator('#file-input').setInputFiles(media('Nada & test.wav'));
  await page.locator('#convert-button').click();
  await expect(page.locator('#status-text')).toHaveText('1 MP3 siap untuk playlist.', { timeout: 60000 });
  expect(errors).toEqual([]);
  expect(requests.every(item => item.method === 'GET')).toBeTruthy();
  const external = requests.filter(item => !item.url.startsWith('http://127.0.0.1:4179/') && !item.url.startsWith('blob:'));
  expect(external.every(item => item.url.startsWith('https://cdn.jsdelivr.net/npm/@ffmpeg/core@0.12.10/dist/esm/'))).toBeTruthy();
  writeFileSync(media('network-verification.json'), JSON.stringify({ external, allRequestsWereGET: true, pageErrors: errors }, null, 2));
});
