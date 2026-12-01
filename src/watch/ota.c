#include "ota.h"

static const ota_hw_t *g_hw;

void ota_set_hw(const ota_hw_t *hw) { g_hw = hw; }
bool ota_available(void) { return g_hw != NULL; }
bool ota_begin(uint32_t size) { return g_hw && g_hw->begin(size); }
int  ota_write(const uint8_t *d, size_t n) { return g_hw ? g_hw->write(d, n) : OTA_E_STORAGE; }
int  ota_end(void) { return g_hw ? g_hw->end() : OTA_E_STORAGE; }
void ota_abort(void) { if (g_hw) g_hw->abort(); }
void ota_restart_soon(void) { if (g_hw) g_hw->restart_soon(); }
bool ota_incoming_version(char *out, size_t n)
{
    if (n) out[0] = 0;
    if (!g_hw || !g_hw->incoming_version || !n) return false;
    g_hw->incoming_version(out, n);
    return out[0] != 0;
}
bool ota_running_sha256(uint32_t len, uint8_t out[32]) { return g_hw && g_hw->running_sha256 && g_hw->running_sha256(len, out); }
