'use strict';
// Compiles the firmware for the PC with the stubs in this folder. No hardware.
const test = require('node:test');
const assert = require('node:assert/strict');
const fs = require('node:fs');
const os = require('node:os');
const path = require('node:path');
const { spawnSync } = require('node:child_process');

const cxx = process.env.CXX || 'g++';
const skip = spawnSync(cxx, ['--version']).status !== 0 && 'C++ compiler unavailable';

test('bridge firmware against a simulated DME', { skip }, async t => {
  const dir = fs.mkdtempSync(path.join(os.tmpdir(), 'mslink-bridge-'));
  t.after(() => fs.rmSync(dir, { recursive: true }));
  const exe = path.join(dir, 'bridge_test');
  const src = path.join(__dirname, '../src');
  const build = spawnSync(cxx, ['-std=c++17', '-Wall', '-Wextra', '-Wno-unused-parameter',
    '-I' + path.join(__dirname, 'stubs'), '-I' + src,
    path.join(__dirname, 'bridge_test.cpp'), path.join(src, 'gauge_feed.cpp'), '-o', exe], { encoding: 'utf8' });
  assert.equal(build.status, 0, build.stderr);
  for (const [name, title] of Object.entries({
    normal: 'identifies once, feeds the gauge and adds no wait on a clean line',
    unsupported: 'stays quiet for a DME that is not an MS42',
    'ident-busy': 'retries the ident when the DME was busy',
    'ident-late': 'retries the ident when it got the reply to another request',
    'other-unit': 'keeps the gauge feed when another control unit identifies itself',
    'late-clear': 'a late live reply is not the answer to a clear',
    'late-shifted': 'a shifted stream does not answer a fault read',
    'late-busy': 'a late busy is not the answer to a clear',
    chatter: 'does not send while someone else keeps talking after an error',
  })) {
    for (const echo of ['0', '1']) {
      await t.test(`${title}, echo ${echo}`, () => {
        const r = spawnSync(exe, [name, echo], { encoding: 'utf8', timeout: 20000 });
        assert.equal(r.status, 0, r.stderr || String(r.signal));
      });
    }
  }
});
