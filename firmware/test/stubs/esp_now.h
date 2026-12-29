#pragma once
#include <cstddef>
#include <cstdint>
using esp_err_t = int;
constexpr esp_err_t ESP_OK = 0;
inline const char *esp_err_to_name(esp_err_t) { return "error"; }
struct esp_now_peer_info_t { uint8_t peer_addr[6]; int channel; bool encrypt; };
inline int gaugePackets = 0;
inline int esp_now_init() { return ESP_OK; }
inline int esp_now_add_peer(const esp_now_peer_info_t *) { return ESP_OK; }
inline int esp_now_send(const uint8_t *, const uint8_t *, size_t) { gaugePackets++; return ESP_OK; }
