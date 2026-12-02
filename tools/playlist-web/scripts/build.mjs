import { mkdir, copyFile, cp, readFile, writeFile, access } from 'node:fs/promises';
import { fileURLToPath } from 'node:url';
import { join, resolve } from 'node:path';

const root = fileURLToPath(new URL('..', import.meta.url));
const dist = join(root, 'dist');
await mkdir(dist, { recursive: true });
for (const file of ['index.html', 'icon.svg', 'licenses.html']) await copyFile(join(root, file), join(dist, file));
await cp(join(root, 'src'), join(dist, 'src'), { recursive: true });
await mkdir(join(dist, 'vendor'), { recursive: true });
await cp(join(root, 'node_modules/@ffmpeg/ffmpeg/dist/esm'), join(dist, 'vendor/ffmpeg'), { recursive: true });
await copyFile(join(root, 'node_modules/fflate/esm/browser.js'), join(dist, 'vendor/fflate.js'));
await mkdir(join(dist, 'fonts'), { recursive: true });
for (const [source, target] of [['barlow-condensed/files/barlow-condensed-latin-700-normal.woff2', 'barlow.woff2'], ['dm-sans/files/dm-sans-latin-400-normal.woff2', 'dm-sans.woff2']]) {
  await copyFile(join(root, 'node_modules/@fontsource', source), join(dist, 'fonts', target));
}
await mkdir(join(dist, 'licenses'), { recursive: true });
for (const [source, target] of [['fflate/LICENSE', 'fflate-MIT.txt'], ['@fontsource/barlow-condensed/LICENSE', 'Barlow-OFL.txt'], ['@fontsource/dm-sans/LICENSE', 'DM-Sans-OFL.txt']]) {
  await copyFile(join(root, 'node_modules', source), join(dist, 'licenses', target));
}
await copyFile(join(root, 'third-party/ffmpeg-wasm-LICENSE.txt'), join(dist, 'licenses/ffmpeg-wasm-MIT.txt'));
const localLicense = join(root, 'LICENSE');
const license = await access(localLicense).then(() => localLicense, () => resolve(root, '../../LICENSE'));
await copyFile(license, join(dist, 'licenses/FootballNX-MIT.txt'));
const pkg = JSON.parse(await readFile(join(root, 'package.json'), 'utf8'));
await writeFile(join(dist, 'licenses/versions.json'), JSON.stringify({ application: pkg.version, dependencies: pkg.dependencies, remoteCore: '@ffmpeg/core@0.12.10', coreSource: 'https://github.com/ffmpegwasm/ffmpeg.wasm/tree/71aa99d37c02a7b4c435275ca9ef50e612f6efa1' }, null, 2) + '\n');
console.log(`Static site ready: ${dist}`);
