import test from 'node:test';
import assert from 'node:assert/strict';
import { handleRequest } from '../ncm-api/server.mjs';

const fakeApi = {
  async login_qr_key() {
    return { body: { data: { unikey: 'uk_123' } } };
  },
  async login_qr_create({ key }) {
    return { body: { data: { qrurl: `https://music.163.com/login?codekey=${key}`, qrimg: 'data:image/png;base64,AA==' } } };
  },
  async login_qr_check() {
    return { body: { code: 801, message: 'waiting', cookie: '' } };
  },
  async album_sublist() {
    return { body: { data: [{ id: 18918, name: 'Jay', artist: { name: '周杰伦' }, picUrl: '', size: 10, publishTime: 973526400000 }] } };
  },
  async album({ id }) {
    return {
      body: {
        album: { id, name: 'Jay', artist: { name: '周杰伦' }, picUrl: '', size: 1, publishTime: 973526400000 },
        songs: [{ id: 186145, name: '可爱女人', ar: [{ name: '周杰伦' }], dt: 239000 }],
      },
    };
  },
  async song_url() {
    return { body: { code: 200, data: [{ url: 'https://example.com/track.mp3', type: 'mp3', size: 1234 }] } };
  },
  async song_url_v1() {
    return { body: { code: 404, data: [] } };
  },
};

async function invoke(method, url, headers = {}) {
  let statusCode = 0;
  let respHeaders = {};
  let rawBody = '';
  const req = { method, url, headers };
  const res = {
    writeHead(code, hdrs) {
      statusCode = code;
      respHeaders = hdrs || {};
    },
    end(chunk) {
      rawBody = chunk ? String(chunk) : '';
    },
  };
  await handleRequest(req, res, fakeApi);
  return { status: statusCode, headers: respHeaders, json: JSON.parse(rawBody) };
}

test('ncm-api request routing, normalization, and validation', async () => {
  const health = await invoke('GET', '/health');
  assert.equal(health.status, 200);
  assert.equal(health.json.ok, true);

  const qr = await invoke('GET', '/qr/start');
  assert.equal(qr.status, 200);
  assert.equal(qr.json.key, 'uk_123');

  const unauthCrate = await invoke('GET', '/crate');
  assert.equal(unauthCrate.status, 401);

  const crate = await invoke('GET', '/crate', { 'x-ncm-cookie': 'MUSIC_U=test' });
  assert.equal(crate.status, 200);
  assert.equal(crate.json.albums.length, 1);
  assert.equal(crate.json.albums[0].name, 'Jay');

  const badMethod = await invoke('POST', '/health');
  assert.equal(badMethod.status, 405);

  const badSong = await invoke('GET', '/song/url?id=../etc');
  assert.equal(badSong.status, 400);

  const song = await invoke('GET', '/song/url?id=186145');
  assert.equal(song.status, 200);
  assert.equal(song.json.url, 'https://example.com/track.mp3');
});
