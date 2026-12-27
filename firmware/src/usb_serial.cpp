#ifdef MSLINK_USB_HOST

#include "usb_serial.h"

#include <Arduino.h>
#include <freertos/stream_buffer.h>
#include <string.h>

#include "usb/usb_host.h"

// Vendor request details follow the Linux drivers (ftdi_sio, ch341, cp210x).

namespace usbser {

static usb_host_client_handle_t client = nullptr;
static usb_device_handle_t dev = nullptr;
static volatile uint8_t pendingAddr = 0;
static volatile bool devGone = false;
static volatile bool inActive = false;

static Adapter kind = Adapter::None;
static uint16_t devVid = 0, devPid = 0;
static uint8_t ifaceNum = 0, epIn = 0, epOut = 0;
static uint16_t mpsIn = 64;

static usb_transfer_t *ctlX = nullptr, *inX = nullptr, *outX = nullptr;
static SemaphoreHandle_t ctlDone, outDone;
static StreamBufferHandle_t rx;

static uint32_t wantBaud = 9600;
static uint8_t wantParity = 1;  // bridge protocol: 0 none, 1 even, 2 odd

// FTDI and CP210x number parity 0 none, 1 odd, 2 even: the opposite of ours.
// Sending odd parity still echoes fine, but the DME silently ignores the frame.
static uint8_t chipParity() { return wantParity == 1 ? 2 : wantParity == 2 ? 1 : 0; }

// ------------------------------------------------------------ tasks/callbacks

static void hostLibTask(void *) {
  for (;;) {
    uint32_t flags = 0;
    usb_host_lib_handle_events(portMAX_DELAY, &flags);
    if (flags & USB_HOST_LIB_EVENT_FLAGS_NO_CLIENTS) usb_host_device_free_all();
  }
}

static void clientEvent(const usb_host_client_event_msg_t *m, void *) {
  if (m->event == USB_HOST_CLIENT_EVENT_NEW_DEV) {
    pendingAddr = m->new_dev.address;
  } else if (m->event == USB_HOST_CLIENT_EVENT_DEV_GONE) {
    devGone = true;
  }
}

static void clientTask(void *) {
  for (;;) usb_host_client_handle_events(client, portMAX_DELAY);
}

static void ctlCb(usb_transfer_t *) { xSemaphoreGive(ctlDone); }
static void outCb(usb_transfer_t *) { xSemaphoreGive(outDone); }

static void inCb(usb_transfer_t *t) {
  if (t->status == USB_TRANSFER_STATUS_COMPLETED && t->actual_num_bytes > 0) {
    const uint8_t *d = t->data_buffer;
    int n = t->actual_num_bytes;
    if (kind == Adapter::FTDI) {
      // Every FTDI packet starts with 2 modem-status bytes.
      for (int off = 0; off < n; off += mpsIn) {
        int len = min<int>(mpsIn, n - off);
        if (len > 2) xStreamBufferSend(rx, d + off + 2, len - 2, 0);
      }
    } else {
      xStreamBufferSend(rx, d, n, 0);
    }
  }
  bool keepGoing = dev && !devGone &&
                   (t->status == USB_TRANSFER_STATUS_COMPLETED || t->status == USB_TRANSFER_STATUS_TIMED_OUT);
  if (keepGoing && usb_host_transfer_submit(t) == ESP_OK) return;
  inActive = false;
}

// ------------------------------------------------------------ helpers

static bool control(uint8_t bmReq, uint8_t req, uint16_t value, uint16_t index,
                    uint8_t *data = nullptr, uint16_t len = 0) {
  if (!dev) return false;
  usb_setup_packet_t *s = (usb_setup_packet_t *)ctlX->data_buffer;
  s->bmRequestType = bmReq;
  s->bRequest = req;
  s->wValue = value;
  s->wIndex = index;
  s->wLength = len;
  bool in = bmReq & 0x80;
  if (len && !in) memcpy(ctlX->data_buffer + sizeof(usb_setup_packet_t), data, len);
  ctlX->num_bytes = sizeof(usb_setup_packet_t) + len;
  ctlX->device_handle = dev;
  ctlX->bEndpointAddress = 0;
  ctlX->callback = ctlCb;
  ctlX->timeout_ms = 1000;
  xSemaphoreTake(ctlDone, 0);
  esp_err_t err = usb_host_transfer_submit_control(client, ctlX);
  if (err != ESP_OK) {
    Serial.printf("usb: control request %02x submit failed: %s\n", req, esp_err_to_name(err));
    return false;
  }
  if (xSemaphoreTake(ctlDone, pdMS_TO_TICKS(1500)) != pdTRUE) {
    Serial.printf("usb: control request %02x timed out\n", req);
    return false;
  }
  if (ctlX->status != USB_TRANSFER_STATUS_COMPLETED) {
    Serial.printf("usb: control request %02x failed, transfer status %d\n", req, ctlX->status);
    return false;
  }
  if (len && in && data) memcpy(data, ctlX->data_buffer + sizeof(usb_setup_packet_t), len);
  return true;
}

// FT232 baud divisor: 3 MHz base, eighths encoded in the top bits.
static void ftdiDivisor(uint32_t baud, uint16_t *value, uint16_t *index) {
  static const uint8_t frac[8] = {0, 3, 2, 4, 1, 5, 6, 7};
  uint32_t div8 = (3000000UL * 8 + baud / 2) / baud;
  uint32_t enc = (div8 >> 3) | ((uint32_t)frac[div8 & 7] << 14);
  if (div8 >> 3 == 1) enc = (div8 & 7) ? 1 : 0;  // 2 and 3 Mbaud special cases
  *value = enc & 0xFFFF;
  *index = enc >> 16;
}

static bool setupFTDI() {
  const uint8_t OUT = 0x40;
  uint16_t v, i;
  ftdiDivisor(wantBaud, &v, &i);
  uint16_t data = 8 | ((uint16_t)chipParity() << 8);  // 8 bits, parity, 1 stop
  return control(OUT, 0x00, 0x0000, 0)          // reset
      && control(OUT, 0x03, v, i)                // baud
      && control(OUT, 0x04, data, 0)             // line
      && control(OUT, 0x02, 0x0000, 0)           // no flow control
      && control(OUT, 0x01, 0x0303, 0)           // DTR + RTS on
      && control(OUT, 0x09, 2, 0);               // 2 ms latency timer (default 16)
}

// CH340/CH341: prescaler/divisor pair, as computed by Linux ch341.c.
static uint16_t ch341Divisor(uint32_t baud) {
  const uint32_t CLK = 48000000UL;
  auto clkDiv = [](int ps, int fact) { return 1UL << (12 - 3 * ps - fact); };
  int ps;
  for (ps = 3; ps >= 0; ps--) {
    uint32_t minRate = CLK / (clkDiv(ps, 0) * 512);
    if (baud > minRate) break;
  }
  if (ps < 0) ps = 0;
  int fact = 1;
  uint32_t cd = clkDiv(ps, fact);
  uint32_t div = CLK / (cd * baud);
  if (div < 9 || div > 255) { div /= 2; cd *= 2; fact = 0; }
  if (16 * CLK / (cd * div) - 16 * baud >= 16 * baud - 16 * CLK / (cd * (div + 1))) div++;
  if (fact == 1 && div % 2 == 0) { div /= 2; fact = 0; }
  return (uint16_t)(((0x100 - div) << 8) | (fact << 2) | ps);
}

static bool setupCH340() {
  const uint8_t OUT = 0x40, IN = 0xC0;
  uint8_t ver[2] = {0, 0};
  control(IN, 0x5F, 0, 0, ver, 2);  // chip version
  uint16_t div = ch341Divisor(wantBaud);
  if (ver[0] > 0x27) div |= 0x80;  // don't hold bytes until a full packet
  uint8_t lcr = 0x80 | 0x40 | 0x03;  // RX + TX enabled, 8 bits
  if (wantParity == 1) lcr |= 0x08 | 0x10;  // even
  if (wantParity == 2) lcr |= 0x08;          // odd
  bool ok = control(OUT, 0xA1, 0, 0)            // serial init
         && control(OUT, 0x9A, 0x1312, div);    // prescaler + divisor
  if (ver[0] >= 0x30) ok = ok && control(OUT, 0x9A, 0x2518, lcr);
  // Very old CH340 (version < 0x30) cannot change parity: DS2 then fails with
  // checksum/echo errors. Most cables from the last decade are newer.
  return ok && control(OUT, 0xA4, (uint16_t)(~0x60 & 0xFF), 0);  // DTR + RTS on (active low)
}

static bool setupCP210x() {
  const uint8_t OUT = 0x41;  // vendor, interface
  uint8_t baud[4] = {(uint8_t)wantBaud, (uint8_t)(wantBaud >> 8), (uint8_t)(wantBaud >> 16), (uint8_t)(wantBaud >> 24)};
  uint16_t line = 0x0800 | ((uint16_t)chipParity() << 4);  // 8 bits, parity, 1 stop
  return control(OUT, 0x00, 0x0001, ifaceNum)          // interface enable
      && control(OUT, 0x1E, 0, ifaceNum, baud, 4)      // baud
      && control(OUT, 0x03, line, ifaceNum)            // line
      && control(OUT, 0x07, 0x0303, ifaceNum);         // DTR + RTS on
}

static bool applyConfig() {
  switch (kind) {
    case Adapter::FTDI: return setupFTDI();
    case Adapter::CH340: return setupCH340();
    case Adapter::CP210x: return setupCP210x();
    default: return false;
  }
}

static void closeDevice() {
  if (!dev) return;
  usb_device_handle_t d = dev;
  dev = nullptr;
  for (int i = 0; i < 50 && inActive; i++) delay(2);  // let the IN transfer finish
  usb_host_interface_release(client, d, ifaceNum);
  usb_host_device_close(client, d);
  kind = Adapter::None;
  devVid = devPid = 0;
  xStreamBufferReset(rx);
}

static void openDevice(uint8_t addr) {
  usb_device_handle_t d;
  if (usb_host_device_open(client, addr, &d) != ESP_OK) return;

  const usb_device_desc_t *dd;
  usb_host_get_device_descriptor(d, &dd);
  Serial.printf("usb: enumerated %04x:%04x at address %u\n", dd->idVendor, dd->idProduct, addr);
  Adapter a = dd->idVendor == 0x0403 ? Adapter::FTDI
            : dd->idVendor == 0x1A86 ? Adapter::CH340
            : dd->idVendor == 0x10C4 ? Adapter::CP210x
            : Adapter::None;
  if (a == Adapter::None) {
    Serial.println("usb: unsupported adapter");
    usb_host_device_close(client, d);
    return;
  }

  // First interface with a bulk IN and a bulk OUT endpoint.
  const usb_config_desc_t *cd;
  usb_host_get_active_config_descriptor(d, &cd);
  const uint8_t *p = (const uint8_t *)cd;
  int total = cd->wTotalLength, off = 0;
  int curIf = -1;
  uint8_t in = 0, out = 0, inIf = 0;
  uint16_t mps = 64;
  while (off + 2 <= total && !(in && out)) {
    uint8_t len = p[off], type = p[off + 1];
    if (len < 2) break;
    if (type == 0x04 && len >= 9) {
      curIf = p[off + 3] == 0 ? p[off + 2] : -1;  // alt setting 0 only
      in = out = 0;
    } else if (type == 0x05 && len >= 7 && curIf >= 0 && (p[off + 3] & 0x03) == 0x02) {
      if (p[off + 2] & 0x80) { in = p[off + 2]; mps = p[off + 4] | (p[off + 5] << 8); }
      else out = p[off + 2];
      inIf = curIf;
    }
    off += len;
  }
  if (!in || !out || usb_host_interface_claim(client, d, inIf, 0) != ESP_OK) {
    Serial.println("usb: no usable bulk IN/OUT interface");
    usb_host_device_close(client, d);
    return;
  }

  dev = d;
  kind = a;
  devVid = dd->idVendor;
  devPid = dd->idProduct;
  ifaceNum = inIf;
  epIn = in;
  epOut = out;
  mpsIn = mps ? mps : 64;
  if (!applyConfig()) {
    Serial.println("usb: adapter configuration failed");
    closeDevice();
    return;
  }
  Serial.printf("usb: configured %u 8%c1, DTR/RTS on\n", wantBaud,
                wantParity == 1 ? 'E' : wantParity == 2 ? 'O' : 'N');

  xStreamBufferReset(rx);
  inX->device_handle = dev;
  inX->bEndpointAddress = epIn;
  inX->callback = inCb;
  inX->num_bytes = 64;
  inX->timeout_ms = 0;
  inActive = usb_host_transfer_submit(inX) == ESP_OK;
  if (!inActive) Serial.println("usb: failed to start bulk IN transfer");
}

// ------------------------------------------------------------ public

void begin() {
  ctlDone = xSemaphoreCreateBinary();
  outDone = xSemaphoreCreateBinary();
  rx = xStreamBufferCreate(1024, 1);
  configASSERT(ctlDone && outDone && rx);

  usb_host_config_t hc = {};
  hc.skip_phy_setup = false;
  hc.intr_flags = ESP_INTR_FLAG_LEVEL1;
  ESP_ERROR_CHECK(usb_host_install(&hc));
  BaseType_t hostTask = xTaskCreatePinnedToCore(hostLibTask, "usbhost", 4096, nullptr, 5, nullptr, 0);
  configASSERT(hostTask == pdPASS);

  usb_host_client_config_t cc = {};
  cc.is_synchronous = false;
  cc.max_num_event_msg = 5;
  cc.async.client_event_callback = clientEvent;
  cc.async.callback_arg = nullptr;
  ESP_ERROR_CHECK(usb_host_client_register(&cc, &client));
  BaseType_t eventTask = xTaskCreatePinnedToCore(clientTask, "usbclient", 4096, nullptr, 5, nullptr, 0);
  configASSERT(eventTask == pdPASS);

  ESP_ERROR_CHECK(usb_host_transfer_alloc(64 + sizeof(usb_setup_packet_t), 0, &ctlX));
  ESP_ERROR_CHECK(usb_host_transfer_alloc(64, 0, &inX));
  ESP_ERROR_CHECK(usb_host_transfer_alloc(64, 0, &outX));
  Serial.println("usb: host initialized, D+ GPIO20 / D- GPIO19; waiting for cable");
}

void poll() {
  if (devGone) { devGone = false; closeDevice(); }
  if (pendingAddr && !dev) {
    uint8_t a = pendingAddr;
    pendingAddr = 0;
    openDevice(a);
  }
}

void configure(uint32_t baud, uint8_t parity) {
  wantBaud = baud ? baud : 9600;
  wantParity = parity;
  if (dev) applyConfig();
}

bool connected() { return dev != nullptr && inActive; }
Adapter adapter() { return dev ? kind : Adapter::None; }
uint16_t vid() { return devVid; }
uint16_t pid() { return devPid; }

int available() { return (int)xStreamBufferBytesAvailable(rx); }

int read() {
  uint8_t b;
  return xStreamBufferReceive(rx, &b, 1, 0) == 1 ? b : -1;
}

void clearRx() { xStreamBufferReset(rx); }

size_t write(const uint8_t *data, size_t len) {
#ifdef MSLINK_KBUS_LISTEN_ONLY
  // Fail closed even if another caller tries to submit UART data.
  return 0;
#else
  size_t sent = 0;
  while (sent < len && dev) {
    size_t n = min<size_t>(64, len - sent);
    memcpy(outX->data_buffer, data + sent, n);
    outX->num_bytes = n;
    outX->device_handle = dev;
    outX->bEndpointAddress = epOut;
    outX->callback = outCb;
    outX->timeout_ms = 500;
    xSemaphoreTake(outDone, 0);
    if (usb_host_transfer_submit(outX) != ESP_OK) break;
    if (xSemaphoreTake(outDone, pdMS_TO_TICKS(600)) != pdTRUE) break;
    if (outX->status != USB_TRANSFER_STATUS_COMPLETED) break;
    sent += n;
  }
  return sent;
#endif
}

}  // namespace usbser

#endif  // MSLINK_USB_HOST
