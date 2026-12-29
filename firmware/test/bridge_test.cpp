// Runs the real main.cpp and gauge_feed.cpp against a simulated DME.
// One scenario per process: bridge_test <name> <echo 0|1>. See bridge.test.cjs.
#define MSLINK_GAUGE_FEED
#define MSLINK_FW_MAJOR 0
#define MSLINK_FW_MINOR 0
#include <esp_now.h>

#include "../src/main.cpp"

#include <cstdlib>
#include <functional>

using Bytes = std::vector<uint8_t>;
struct Reply { uint32_t delayMs; Bytes frame; };  // an empty frame is silence

static std::vector<Bytes> sent;
static std::vector<uint32_t> sentAt;
static std::function<Reply(const Bytes &)> dme;

static Bytes frameOf(uint8_t addr, Bytes data) {
  Bytes f = {addr, uint8_t(data.size() + 3)};
  f.insert(f.end(), data.begin(), data.end());
  f.push_back(xorChecksum(f.data(), f.size()));
  return f;
}
static Bytes ident(const char *part, uint8_t addr = 0x12) {
  Bytes d = {0xA0};
  for (const char *p = part; *p; p++) d.push_back(*p);
  d.resize(43, '0');  // the car's reply is 46 bytes
  return frameOf(addr, d);
}
static Bytes live() {
  Bytes d(35, 0);
  d[0] = 0xA0;
  return frameOf(0x12, d);
}
static const Bytes BUSY = frameOf(0x12, {0xA1}), DONE = frameOf(0x12, {0xA0});
static const Bytes READ_FAULTS = frameOf(0x12, {0x04}), CLEAR = frameOf(0x12, {0x05});
static const Bytes NO_FAULTS = frameOf(0x12, {0xA0, 0, 0});  // stock MS42 reply to READ_FAULTS

void HardwareSerial::write(const uint8_t *d, size_t n) {
  sent.emplace_back(d, d + n);
  sentAt.push_back(testTime);
  uint32_t t = testTime;
  for (size_t i = 0; i < n; i++) {
    t++;  // a byte takes 1.15 ms at 9600 8E1
    if (cfgEcho) wire.push_back({t, d[i]});
  }
  testTime = t;
  const Reply r = dme(sent.back());
  t += r.delayMs;
  for (uint8_t b : r.frame) wire.push_back({++t, b});
  std::stable_sort(wire.begin(), wire.end(), [](const Timed &a, const Timed &b) { return a.at < b.at; });
}

static void run(uint32_t ms) {
  for (const uint32_t end = testTime + ms; testTime < end;) loop();
}
static void phone(uint8_t type, const Bytes &payload) {
  Bytes m = {type, uint8_t(payload.size() >> 8), uint8_t(payload.size())};
  m.insert(m.end(), payload.begin(), payload.end());
  for (uint8_t b : m) xQueueSend(rxQueue, &b, 0);
}
// Sends one request like the web page and returns the bridge's message.
static Bytes transact(const Bytes &frame) {
  Bytes p = {1000 >> 8, 1000 & 0xFF};
  p.insert(p.end(), frame.begin(), frame.end());
  notified.clear();
  phone(M_TRANSACT, p);
  const uint32_t start = testTime;
  pumpInbound();
  if (testTime - start > 2100) { std::fprintf(stderr, "too slow for the clients' 2.5 s limit: %u ms\n", testTime - start); std::exit(1); }
  return notified;
}
static Bytes answer(const Bytes &frame) {
  Bytes m = {R_TRANSACT, 0, uint8_t(frame.size())};
  m.insert(m.end(), frame.begin(), frame.end());
  return m;
}
static size_t count(const Bytes &frame) { return std::count(sent.begin(), sent.end(), frame); }

#define CHECK(x) do { if (!(x)) { std::fprintf(stderr, "line %d: %s\n", __LINE__, #x); return 1; } } while (0)

static const Bytes IDENT = {0x12, 0x04, 0x00, 0x16}, GENERAL = {0x12, 0x05, 0x0B, 0x03, 0x1F};

int main(int argc, char **argv) {
  const std::string name = argc > 1 ? argv[1] : "";
  setup();
  cfgEcho = argc > 2 && argv[2][0] == '1';
  Bytes identReply = ident("7500255");
  dme = [&](const Bytes &q) -> Reply {
    if (q == IDENT) return {50, identReply};
    if (q == GENERAL) return {50, live()};
    if (q == READ_FAULTS) return {50, NO_FAULTS};
    if (q == CLEAR) return {50, DONE};
    return {0, {}};
  };

  if (name == "normal") {
    run(10000);
    CHECK(count(IDENT) == 1 && gaugePackets > 25);
    CHECK(sent.size() == 1 + count(GENERAL));
    bleConnected = true;
    CHECK(transact(READ_FAULTS) == answer(NO_FAULTS));
    CHECK(testTime - sentAt.back() < 100);  // no extra wait on a clean line
    CHECK(transact(CLEAR) == answer(DONE) && count(CLEAR) == 1);
  } else if (name == "unsupported") {
    // A real ident of another DME still means: do not poll what we cannot decode.
    identReply = ident("7511570");
    run(60000);
    CHECK(sent.size() == 1 && gaugePackets == 0);
  } else if (name == "ident-busy") {
    // The first ident is answered with "busy", then the DME is fine.
    int n = 0;
    auto ok = dme;
    dme = [&](const Bytes &q) -> Reply { return q == IDENT && n++ == 0 ? Reply{50, BUSY} : ok(q); };
    run(60000);
    CHECK(count(IDENT) == 2);
    CHECK(sentAt[1] - sentAt[0] >= 5000);
    CHECK(gaugePackets > 100);
  } else if (name == "ident-late") {
    // The first ident is answered by a reply that belongs to another request.
    int n = 0;
    auto ok = dme;
    dme = [&](const Bytes &q) -> Reply { return q == IDENT && n++ == 0 ? Reply{50, live()} : ok(q); };
    run(60000);
    CHECK(count(IDENT) == 2 && gaugePackets > 100);
  } else if (name == "other-unit") {
    run(5000);
    const Bytes other = frameOf(0x80, {0x00});
    auto ok = dme;
    dme = [&](const Bytes &q) -> Reply { return q == other ? Reply{50, ident("6906985", 0x80)} : ok(q); };
    bleConnected = true;
    CHECK(transact(other) == answer(ident("6906985", 0x80)));
    bleConnected = false;
    CHECK(gauge::dmeIsMs42());
    gaugePackets = 0;
    run(60000);
    CHECK(gaugePackets > 100);
  } else if (name == "late-clear") {
    // A live poll times out, its reply arrives while the clear is pending.
    // The clear itself is refused as busy. The late reply must not hide that.
    int n = 0;
    dme = [&](const Bytes &q) -> Reply {
      if (q == GENERAL) return {uint32_t(++n == 10 ? 310 : 50), live()};
      return q == CLEAR ? Reply{50, BUSY} : Reply{50, identReply};
    };
    while (n < 10) loop();
    bleConnected = true;
    CHECK(transact(CLEAR) == answer(BUSY) && count(CLEAR) == 1);
  } else if (name == "late-shifted") {
    // While streaming, one late reply shifts all later ones by one request.
    // Every poll succeeds again, yet the last reply is still on its way.
    run(2000);
    int n = 0;
    dme = [&](const Bytes &q) -> Reply {
      if (q == GENERAL) return {uint32_t(++n == 3 ? 340 : 50), live()};
      return {50, NO_FAULTS};
    };
    bleConnected = true;
    Bytes s = {0, 0, 300 >> 8, 300 & 0xFF};
    s.insert(s.end(), GENERAL.begin(), GENERAL.end());
    phone(M_STREAM, s);
    while (n < 12) loop();
    phone(M_STOP, {});
    pumpInbound();
    CHECK(transact(READ_FAULTS) == answer(NO_FAULTS));
  } else if (name == "late-busy") {
    // "Busy" for a read that timed out must not become the answer to a clear.
    run(2000);
    dme = [&](const Bytes &q) -> Reply { return q == READ_FAULTS ? Reply{1010, BUSY} : Reply{50, DONE}; };
    bleConnected = true;
    CHECK(transact(READ_FAULTS) == Bytes({R_ERROR, 0, 1, E_HEADER_TIMEOUT}));
    CHECK(transact(CLEAR) == answer(DONE) && count(CLEAR) == 1);
  } else if (name == "chatter") {
    // Someone else keeps talking after a failed poll: do not send a clear into that.
    while (sent.empty() || sent.back() != GENERAL) loop();
    dme = [&](const Bytes &) -> Reply { return {400, Bytes(1500, 0x55)}; };
    const size_t before = sent.size();
    while (sent.size() == before) loop();
    bleConnected = true;
    CHECK(transact(CLEAR) == Bytes({R_ERROR, 0, 1, E_ECHO_MISMATCH}) && count(CLEAR) == 0);
    // Once the noise stops, an immediate retry still needs a full quiet interval.
    KLine.wire.clear();
    const uint32_t quiet = testTime;
    dme = [](const Bytes &) -> Reply { return {50, NO_FAULTS}; };
    CHECK(transact(READ_FAULTS) == answer(NO_FAULTS));
    CHECK(sentAt.back() - quiet >= SETTLE_MS);
  } else {
    std::fprintf(stderr, "unknown scenario\n");
    return 2;
  }
  return 0;
}
