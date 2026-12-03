#!/usr/bin/env node
import http from 'node:http';
import { createRequire } from 'node:module';

const require = createRequire(import.meta.url);
const api = require('./node_modules/@neteasecloudmusicapienhanced/api');
const generateConfig = require('./node_modules/@neteasecloudmusicapienhanced/api/generateConfig.js');

const HOST = '127.0.0.1';
const PORT = Number(process.env.NCM_API_PORT || 8788);

function sendJson(res, statusCode, payload) {
  const body = JSON.stringify(payload);
  res.writeHead(statusCode, {
    'Content-Type': 'application/json; charset=utf-8',
    'Content-Length': Buffer.byteLength(body),
  });
  res.end(body);
}

function normalizeAlbum(raw) {
  const item = raw?.data || raw || {};
  const artistName =
    item.artist?.name ||
    (Array.isArray(item.artists) && item.artists[0]?.name) ||
    'Unknown Artist';
  return {
    id: String(item.id || raw?.resourceId || ''),
    name: String(item.name || 'Unknown Album'),
    artist: String(artistName),
    picUrl: String(item.picUrl || ''),
    trackCount: Number(item.size || item.trackCount || 0),
  };
}

function normalizeTrack(song) {
  const artistName =
    (Array.isArray(song?.ar) && song.ar.map((a) => a.name).filter(Boolean).join(', ')) ||
    (Array.isArray(song?.artists) && song.artists.map((a) => a.name).filter(Boolean).join(', ')) ||
    'Unknown Artist';
  return {
    id: String(song?.id || ''),
    name: String(song?.name || 'Unknown Track'),
    artist: String(artistName),
    durationMs: Number(song?.dt || song?.duration || 0),
  };
}

async function handleRequest(req, res) {
  const url = new URL(req.url || '/', `http://${HOST}:${PORT}`);
  const cookie = req.headers['x-ncm-cookie'] ? String(req.headers['x-ncm-cookie']) : '';
  const pathname = url.pathname;

  if (pathname === '/health') {
    return sendJson(res, 200, { ok: true });
  }

  if (pathname === '/qr/start') {
    const keyRes = await api.login_qr_key({});
    const unikey = keyRes.body?.data?.unikey;
    if (!unikey) {
      return sendJson(res, 502, { error: 'Failed to obtain QR login key' });
    }
    const qrRes = await api.login_qr_create({ key: unikey, qrimg: true });
    const data = qrRes.body?.data || {};
    return sendJson(res, 200, {
      key: unikey,
      qrurl: data.qrurl || '',
      qrimg: data.qrimg || '',
    });
  }

  if (pathname === '/qr/check') {
    const key = url.searchParams.get('key') || '';
    if (!key) return sendJson(res, 400, { error: 'Missing key' });
    const checkRes = await api.login_qr_check({ key });
    const body = checkRes.body || {};
    return sendJson(res, 200, {
      code: Number(body.code || 0),
      message: String(body.message || ''),
      cookie: String(body.cookie || ''),
    });
  }

  if (pathname === '/crate') {
    if (!cookie) return sendJson(res, 401, { error: 'Login required for album_sublist' });
    const limit = Number(url.searchParams.get('limit') || 30);
    const r = await api.album_sublist({ limit, offset: 0, cookie });
    const rows = Array.isArray(r.body?.data) ? r.body.data : [];
    return sendJson(res, 200, { albums: rows.map(normalizeAlbum).filter((a) => a.id) });
  }

  if (pathname === '/recent') {
    if (!cookie) return sendJson(res, 401, { error: 'Login required for record_recent_album' });
    const limit = Number(url.searchParams.get('limit') || 20);
    const r = await api.record_recent_album({ limit, cookie });
    const rows = Array.isArray(r.body?.data?.list) ? r.body.data.list : [];
    return sendJson(res, 200, { albums: rows.map(normalizeAlbum).filter((a) => a.id) });
  }

  if (pathname.startsWith('/album/')) {
    const albumId = pathname.slice('/album/'.length);
    if (!albumId) return sendJson(res, 400, { error: 'Missing album id' });
    const r = await api.album({ id: albumId, ...(cookie ? { cookie } : {}) });
    const album = normalizeAlbum(r.body?.album || {});
    const songs = Array.isArray(r.body?.songs) ? r.body.songs : [];
    const tracks = songs.map(normalizeTrack).filter((t) => t.id);
    if (!album.trackCount) album.trackCount = tracks.length;
    return sendJson(res, 200, { album, tracks });
  }

  if (pathname === '/song/url') {
    const id = url.searchParams.get('id') || '';
    const level = url.searchParams.get('level') || 'standard';
    if (!id) return sendJson(res, 400, { error: 'Missing song id' });

    const authOpt = cookie ? { cookie } : {};
    let item = null;
    let lastCode = 0;

    try {
      const r = await api.song_url({ id, br: 320000, ...authOpt });
      item = Array.isArray(r.body?.data) ? r.body.data[0] : null;
      lastCode = r.body?.code || 0;
    } catch (err) {
      console.error('[ncm-api] song_url error:', id, err?.body?.msg || err?.message || err);
    }

    if (!item || !item.url) {
      try {
        const r = await api.song_url_v1({ id, level, ...authOpt });
        item = Array.isArray(r.body?.data) ? r.body.data[0] : null;
        lastCode = r.body?.code || lastCode;
      } catch (err) {
        console.error('[ncm-api] song_url_v1 fallback error:', id, err?.body?.msg || err?.message || err);
      }
    }

    if (!item || !item.url) {
      return sendJson(res, 404, { error: 'Track audio URL unavailable', code: lastCode });
    }
    return sendJson(res, 200, {
      url: String(item.url),
      type: String(item.type || 'mp3'),
      size: Number(item.size || 0),
    });
  }

  return sendJson(res, 404, { error: `Unknown route: ${pathname}` });
}

const server = http.createServer((req, res) => {
  handleRequest(req, res).catch((err) => {
    const status = Number(err?.status) || 502;
    const message = err?.body?.msg || err?.message || String(err);
    console.error('[ncm-api] error:', req.url, message);
    sendJson(res, status >= 400 && status < 600 ? status : 502, { error: message });
  });
});

generateConfig().catch((e) => console.error('[ncm-api] generateConfig warn:', e?.message || e));

server.listen(PORT, HOST, () => {
  console.log(`[ncm-api] listening on http://${HOST}:${PORT}`);
});
