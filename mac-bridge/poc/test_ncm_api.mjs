#!/usr/bin/env node
import fs from 'node:fs';
import path from 'node:path';
import { createRequire } from 'node:module';

const require = createRequire(import.meta.url);
const api = require('../ncm-api/node_modules/@neteasecloudmusicapienhanced/api');

const outDir = path.resolve(path.dirname(new URL(import.meta.url).pathname), 'poc_output');
fs.mkdirSync(outDir, { recursive: true });

async function main() {
  const albumId = process.argv[2] || '18918';
  console.log(`=== 1. Public Album Query (id=${albumId}) ===`);
  const albumRes = await api.album({ id: albumId });
  const albumData = albumRes.body?.album || {};
  const songs = albumRes.body?.songs || [];
  console.log(JSON.stringify({
    status: albumRes.status,
    code: albumRes.body?.code,
    albumId: albumData.id,
    albumName: albumData.name,
    artist: albumData.artist?.name,
    trackCount: songs.length,
    firstTrack: songs[0] ? { id: songs[0].id, name: songs[0].name } : null,
    picUrl: albumData.picUrl,
  }, null, 2));

  if (albumData.picUrl) {
    const imgResp = await fetch(`${albumData.picUrl}?param=500y500`);
    if (!imgResp.ok) {
      throw new Error(`Failed to fetch cover image: HTTP ${imgResp.status}`);
    }
    const buf = Buffer.from(await imgResp.arrayBuffer());
    const coverPath = path.join(outDir, `album_${albumId}.jpg`);
    fs.writeFileSync(coverPath, buf);
    console.log(`Saved cover (${buf.length} bytes) to ${coverPath}`);
  }

  console.log('\n=== 2. QR Login Key Smoke Check ===');
  const qrRes = await api.login_qr_key({});
  const unikey = qrRes.body?.data?.unikey;
  console.log(JSON.stringify({
    status: qrRes.status,
    code: qrRes.body?.code,
    hasUnikey: Boolean(unikey),
    unikeyPrefix: unikey ? `${unikey.slice(0, 8)}...` : null,
  }, null, 2));
}

main().catch((err) => {
  console.error('NCM API PoC failed:', err);
  process.exit(1);
});
