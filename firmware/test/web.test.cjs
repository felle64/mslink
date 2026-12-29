'use strict';
// Runs the script of web/index.html with a fake page, socket and bridge.
const test = require('node:test');
const assert = require('node:assert/strict');
const fs = require('node:fs');
const path = require('node:path');
const vm = require('node:vm');

const html = fs.readFileSync(path.join(__dirname, '../web/index.html'), 'utf8');
const script = html.slice(html.indexOf('<script>') + 8, html.lastIndexOf('</script>'));

const frame = (...data) => {
  const f = [0x12, data.length + 3, ...data];
  return [...f, f.reduce((a, b) => a ^ b, 0)];
};
const BUSY = frame(0xA1), REFUSED = frame(0xA2), DONE = frame(0xA0);
const LIVE = frame(0xA0, 3, 0, ...Array(32).fill(1));  // 768 rpm, as long as the real one
const IDENT = frame(0xA0, ...Buffer.from('75002551500C060139800001158' + '0'.repeat(15)));

// replies: what the DME answers to each request in turn, or a bridge error code.
async function page(replies, { stopDuringPollError = false, dropOnStop = false } = {}) {
  const els = {}, sent = [], messages = [];
  let socket, watchdog;
  const node = () => {
    const kids = {};
    return { classList: { add() {}, remove() {} }, style: {}, dataset: {}, checked: true, textContent: '', innerHTML: '',
      appendChild() {}, querySelector: s => kids[s] ??= node() };
  };
  class Socket {
    readyState = 1;
    constructor() { socket = this; setImmediate(() => this.onopen()); }
    say(type, p) { setImmediate(() => this.onmessage({ data: Uint8Array.from([type, p.length >> 8, p.length & 255, ...p]).buffer })); }
    send(m) {
      messages.push(m[0]);
      if (m[0] === 1) this.say(0x81, [1, 3, 0, 0, 1]);
      if (m[0] === 2) this.say(0x82, []);
      if (m[0] === 6) this.say(0x86, [...m.slice(3)]);
      if (m[0] === 5) {
        if (dropOnStop) { this.readyState = 3; this.onclose(); return; }
        if (stopDuringPollError) this.say(0xEE, [3]);
        this.say(0x85, []);
      }
      if (m[0] !== 3) return;
      sent.push([...m.slice(5)]);
      const r = replies.length > 1 ? replies.shift() : replies[0];
      if (typeof r === 'number') this.say(0xEE, [r]); else this.say(0x83, r);
    }
  }
  const context = vm.createContext({ location: {}, localStorage: { getItem: () => null, setItem() {} }, WebSocket: Socket, performance, confirm: () => true,
    // Advance only sample expiry by hand. Never reconnect to a real socket.
    setTimeout(fn, ms) {
      if (ms === 1000) return watchdog = fn;
      if (ms !== 1500) return setTimeout(fn, ms);
    },
    clearTimeout(timer) {
      if (timer === watchdog) watchdog = null;
      else clearTimeout(timer);
    },
    document: { getElementById: id => els[id] ??= node(), createElement: node, querySelectorAll: () => [] } });
  vm.runInContext(script, context);
  while (!/fw 1\.3/.test(els.log?.textContent)) await new Promise(setImmediate);
  const plain = s => s.replace(/<[^>]*>/g, ' ').replace(/\s+/g, ' ').trim();
  return { els, sent, messages, replies,
    sample: () => vm.runInContext('({ rpm: tiles.rpm.querySelector(".val").textContent, width: tiles.rpm.querySelector(".bar > div").style.width, logged: rec?.length })', context),
    async receive(data) {
      if (typeof data === 'number') socket.say(0xEE, [data]);
      else socket.say(0x84, [0, 0, 0, 0, ...data]);
      await new Promise(setImmediate);
    },
    expire() { assert.equal(typeof watchdog, 'function'); watchdog(); },
    disconnect() { socket.readyState = 3; socket.onclose(); },
    async click(id) {
      await els[id].onclick();
      return { shown: plain(els[id === 'btnIdent' ? 'identOut' : 'faultOut'].innerHTML), error: els.faultErr?.textContent ?? '' };
    }
  };
}

test('fault read shows the count of a real MS42 reply', async () => {
  // Shapes of the stock 0110C6 program for 12 04 04 12: count, then 00 instead of details.
  assert.match((await (await page([frame(0xA0, 0, 0)])).click('btnFaults')).shown, /^0 faults stored/);
  const two = await (await page([frame(0xA0, 2, 0)])).click('btnFaults');
  assert.match(two.shown, /^2 faults stored.*0 of 2/);
  const one = await (await page([frame(0xA0, 1, 0)])).click('btnFaults');
  assert.match(one.shown, /^1 fault stored/);
  assert.doesNotMatch(one.shown, /Code/);  // 00 is not a fault code
  // Ten bytes per entry when it does send them.
  const full = await (await page([frame(0xA0, 2, 8, ...Array(9).fill(1), 0x53, ...Array(9).fill(2))])).click('btnFaults');
  assert.match(full.shown, /^2 faults stored Code 08 .*Code 53 /);
  assert.equal(full.error, '');
});

test('a busy fault read is repeated a few times and then reported', async () => {
  const p = await page([BUSY, BUSY, frame(0xA0, 0, 0)]);
  assert.match((await p.click('btnFaults')).shown, /^0 faults stored/);
  assert.equal(p.sent.length, 3);
  p.replies[0] = BUSY;
  p.sent.length = 0;
  const r = await p.click('btnFaults');  // the old count must go
  assert.equal(r.shown, '');
  assert.match(r.error, /DME is busy/);
  assert.equal(p.sent.length, 4);
  assert.ok(p.sent.every(f => String(f) === String(frame(0x04))));
});

test('a fault read without a usable answer shows no count', async () => {
  for (const [reply, says] of [[REFUSED, /refused/], [frame(0xFF), /does not know/], [frame(0xB0), /refused/],
    [DONE, /Unexpected/], [[0x12, 3, 0x11], /Unexpected/], [[], /Unexpected/], [LIVE, /Unexpected/], [IDENT, /Unexpected/],
    [frame(0x04), /Unexpected/], [[0x80, 6, 0xA0, 0, 0, 0x26], /Unexpected/], [[0x12, 6, 0xA0, 0, 0, 0], /Unexpected/],
    [frame(0xA0, 0, 0).slice(0, 5), /Unexpected/], [frame(0xA0, 1, ...Array(20).fill(1)), /Unexpected/],
    [frame(0xA0, 0, 7), /Unexpected/], [3, /answer/]]) {
    const p = await page([frame(0xA0, 2, 0), reply]);
    await p.click('btnFaults');
    const r = await p.click('btnFaults');
    assert.equal(r.shown, '', String(reply));
    assert.match(r.error, says, String(reply));
    assert.equal(p.sent.length, 2);
  }
});

test('a clear is only confirmed by a positive answer and never repeated', async () => {
  const ok = await page([DONE]);
  assert.match((await ok.click('btnClear')).shown, /^Cleared/);
  for (const [reply, says] of [[BUSY, /busy.*not cleared/], [REFUSED, /refused.*not cleared/],
    [frame(0xFF), /does not know.*not cleared/], [LIVE, /not confirmed.*Read/], [frame(0xA0, 0, 0), /not confirmed.*Read/],
    [frame(0x05), /not confirmed.*Read/], [[], /not confirmed.*Read/], [3, /answer.*not confirmed.*Read/]]) {
    const p = await page([DONE, reply]);
    await p.click('btnClear');
    const r = await p.click('btnClear');
    assert.equal(r.shown, '', String(reply));
    assert.match(r.error, says, String(reply));
    assert.equal(p.sent.length, 2);
  }
});

test('ident shows a part number only from a real ident reply', async () => {
  assert.match((await (await page([IDENT])).click('btnIdent')).shown, /7500255 · MS42/);
  for (const [reply, says] of [[BUSY, /busy/], [REFUSED, /refused/], [LIVE, /Unexpected/], [DONE, /Unexpected/], [3, /answer/]]) {
    const p = await page([IDENT, reply]);
    await p.click('btnIdent');
    const r = await p.click('btnIdent');
    assert.equal(r.shown, '', String(reply));
    assert.match(r.error, says, String(reply));
    assert.equal(p.sent.length, 2);
  }
});

test('live data pauses once around a repeated fault read', async () => {
  const p = await page([BUSY, frame(0xA0, 0, 0)]);
  await p.els.btnLive.onclick();
  p.messages.length = 0;
  await p.click('btnFaults');
  assert.deepEqual(p.messages, [5, 3, 3, 4]);
});

test('a missing first frame or a stalled stream expires, and a fresh frame restores the readings', async () => {
  const p = await page([]);
  await p.els.btnLive.onclick();
  p.expire();
  assert.match(p.els.liveErr.textContent, /No live data/);
  await p.receive(LIVE);
  assert.equal(p.sample().rpm, '768');
  assert.notEqual(p.sample().width, '0%');
  assert.match(p.els.rate.textContent, /Hz/);
  p.expire();
  assert.equal(p.sample().rpm, '—');
  assert.equal(p.sample().width, '0%');
  assert.equal(p.els.rate.textContent, '');
  assert.equal(p.els.frame.textContent, '—');
  await p.receive(LIVE);
  assert.equal(p.sample().rpm, '768');
  assert.equal(p.els.liveErr.textContent, '');
  p.disconnect();
  assert.equal(p.sample().rpm, '—');
  assert.match(p.els.liveErr.textContent, /Disconnected/);
  assert.equal(p.els.btnLive.textContent, 'Start');
});

test('invalid, refused and stopped frames never appear as readings or enter the CSV', async () => {
  const p = await page([]);
  await p.els.btnLive.onclick();
  p.els.btnRec.onclick();
  const wrongAddress = [...LIVE];
  wrongAddress[0] ^= 1;
  wrongAddress[wrongAddress.length - 1] ^= 1;
  for (const [bad, message] of [[REFUSED, /refused/], [BUSY, /busy/], [3, /answer/], [IDENT, /Unexpected/],
    [wrongAddress, /Unexpected/], [LIVE.slice(0, -1), /Unexpected/], [[...LIVE.slice(0, -1), LIVE.at(-1) ^ 1], /Unexpected/]]) {
    await p.receive(LIVE);
    const before = p.sample().logged;
    await p.receive(bad);
    assert.equal(p.sample().rpm, '—');
    assert.equal(p.sample().logged, before);
    assert.match(p.els.liveErr.textContent, message);
  }
  await p.receive(LIVE);
  const count = p.sample().logged;
  await p.els.btnLive.onclick();
  assert.equal(p.els.btnRec.disabled, false); // the valid rows can still be saved
  await p.receive(LIVE);
  assert.equal(p.sample().rpm, '—');
  assert.equal(p.sample().logged, count);
});

test('while waiting for a busy read, the clear and live buttons stay disabled', async () => {
  const p = await page([BUSY, frame(0xA0, 0, 0)]);
  const result = p.click('btnFaults');
  assert.equal(p.els.btnClear.disabled, true);
  assert.equal(p.els.btnLive.disabled, true);
  await result;
  assert.equal(p.els.btnClear.disabled, false);
  assert.equal(p.els.btnLive.disabled, false);
});

test('a clear waits for STOP even when the last live poll failed, and is cancelled on disconnect', async () => {
  const withError = await page([DONE], { stopDuringPollError: true });
  await withError.els.btnLive.onclick();
  assert.match((await withError.click('btnClear')).shown, /^Cleared/);
  assert.equal(withError.sent.length, 1);
  const dropped = await page([DONE], { dropOnStop: true });
  await dropped.els.btnLive.onclick();
  assert.match((await dropped.click('btnClear')).error, /not confirmed/);
  assert.equal(dropped.sent.length, 0);
});

test('the demo shows its own values, and they are gone when it stops', async t => {
  const p = await page([frame(0xA0, 0, 0)]);
  await p.els.btnLive.onclick();
  p.els.btnRec.onclick();
  await p.receive(LIVE);
  const logged = p.sample().logged;
  t.after(() => p.els.btnDemo.textContent === 'Stop demo' && p.els.btnDemo.onclick());  // or its timer keeps running
  await p.els.btnDemo.onclick();
  assert.notEqual(p.sample().rpm, '—');
  assert.notEqual(p.sample().rpm, '768');
  assert.equal(p.els.liveErr.textContent, '');
  assert.equal(p.sample().logged, logged);      // demo rows never enter the CSV
  const shown = p.sample().rpm;
  await p.receive(LIVE);                        // a late real frame does not mix in
  assert.equal(p.sample().rpm, shown);
  assert.match((await p.click('btnFaults')).shown, /^0 faults stored/);
  assert.equal(p.els.btnLive.disabled, true);   // still the demo
  assert.equal(p.els.btnDemo.disabled, false);
  await p.els.btnDemo.onclick();
  assert.equal(p.sample().rpm, '—');
  assert.equal(p.els.btnLive.disabled, false);
  assert.ok(p.messages.filter(type => type === 6).length >= 2);
});
