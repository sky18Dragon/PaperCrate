#!/usr/bin/env node
import fs from 'node:fs';
import http from 'node:http';
import { createRequire } from 'node:module';
import { pathToFileURL } from 'node:url';

const require = createRequire(import.meta.url);
const api = require('./node_modules/@neteasecloudmusicapienhanced/api');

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
    publishTime: Number(item.publishTime || 0),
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

export async function handleRequest(req, res, apiClient = api) {
  if (req.method !== 'GET' && req.method !== 'HEAD') {
    return sendJson(res, 405, { error: 'Method Not Allowed' });
  }

  const url = new URL(req.url || '/', `http://${HOST}:${PORT}`);
  const cookie = req.headers['x-ncm-cookie'] ? String(req.headers['x-ncm-cookie']) : '';
  const pathname = url.pathname;

  if (pathname === '/health') {
    return sendJson(res, 200, { ok: true });
  }

  if (pathname === '/qr/start') {
    const keyRes = await apiClient.login_qr_key({});
    const unikey = keyRes.body?.data?.unikey;
    if (!unikey) {
      return sendJson(res, 502, { error: 'Failed to obtain QR login key' });
    }
    const qrRes = await apiClient.login_qr_create({ key: unikey, qrimg: true });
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
    const checkRes = await apiClient.login_qr_check({ key });
    const body = checkRes.body || {};
    return sendJson(res, 200, {
      code: Number(body.code || 0),
      message: String(body.message || ''),
      cookie: String(body.cookie || ''),
    });
  }

  if (pathname === '/crate') {
    if (!cookie) return sendJson(res, 401, { error: 'Login required for album_sublist' });
    const rawLimit = Number(url.searchParams.get('limit') || 30);
    const limit = Number.isFinite(rawLimit) ? Math.max(1, Math.min(100, Math.trunc(rawLimit))) : 30;
    const r = await apiClient.album_sublist({ limit, offset: 0, cookie });
    const rows = Array.isArray(r.body?.data) ? r.body.data : [];
    return sendJson(res, 200, { albums: rows.map(normalizeAlbum).filter((a) => a.id) });
  }

  if (pathname.startsWith('/album/')) {
    const albumId = pathname.slice('/album/'.length);
    if (!albumId || !/^[a-zA-Z0-9_-]+$/.test(albumId)) {
      return sendJson(res, 400, { error: 'Invalid album id' });
    }
    const r = await apiClient.album({ id: albumId, ...(cookie ? { cookie } : {}) });
    const album = normalizeAlbum(r.body?.album || {});
    const songs = Array.isArray(r.body?.songs) ? r.body.songs : [];
    const tracks = songs.map(normalizeTrack).filter((t) => t.id);
    if (!album.trackCount) album.trackCount = tracks.length;
    return sendJson(res, 200, { album, tracks });
  }

  if (pathname === '/song/url') {
    const id = url.searchParams.get('id') || '';
    const level = url.searchParams.get('level') || 'standard';
    if (!id || !/^[a-zA-Z0-9_-]+$/.test(id)) {
      return sendJson(res, 400, { error: 'Invalid song id' });
    }

    const authOpt = cookie ? { cookie } : {};
    let item = null;
    let lastCode = 0;

    try {
      const r = await apiClient.song_url({ id, br: 320000, ...authOpt });
      item = Array.isArray(r.body?.data) ? r.body.data[0] : null;
      lastCode = r.body?.code || 0;
    } catch (err) {
      console.error('[ncm-api] song_url error:', id, err?.body?.msg || err?.message || 'error');
    }

    if (!item || !item.url) {
      try {
        const r = await apiClient.song_url_v1({ id, level, ...authOpt });
        item = Array.isArray(r.body?.data) ? r.body.data[0] : null;
        lastCode = r.body?.code || lastCode;
      } catch (err) {
        console.error('[ncm-api] song_url_v1 fallback error:', id, err?.body?.msg || err?.message || 'error');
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

export function createServer(apiClient = api) {
  return http.createServer({ maxHeaderSize: 16384 }, (req, res) => {
    handleRequest(req, res, apiClient).catch((err) => {
      const status = Number(err?.status) || 502;
      const message = err?.body?.msg || err?.message || 'Upstream error';
      console.error('[ncm-api] error:', req.url, message);
      sendJson(res, status >= 400 && status < 600 ? status : 502, { error: message });
    });
  });
}

const isMain = Boolean(process.argv[1]) && import.meta.url === pathToFileURL(fs.realpathSync(process.argv[1])).href;
if (isMain) {
  const server = createServer();
  const shutdown = (sig) => {
    console.log(`[ncm-api] received ${sig}, closing server`);
    const forceTimer = setTimeout(() => process.exit(0), 1500);
    forceTimer.unref();
    server.close(() => process.exit(0));
  };
  process.on('SIGTERM', () => shutdown('SIGTERM'));
  process.on('SIGINT', () => shutdown('SIGINT'));

  server.listen(PORT, HOST, () => {
    console.log(`[ncm-api] listening on http://${HOST}:${PORT}`);
  });
}
