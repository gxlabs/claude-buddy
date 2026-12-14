#include "link.h"
#include "ui.h"

#include <string.h>
#include "driver/usb_serial_jtag.h"
#include "cJSON.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

/* Wire format, Mac -> device, one JSON object per line:

     {"s":[{"i":"16ed6433","n":"Fix login redirect","k":"edit","t":125}, ...]}

   One entry per agent (session or subagent). i: stable id, clipped to
   BUDDY_ID_MAX. n: name, clipped to BUDDY_NAME_MAX. k: one of the kind codes
   below (unknown codes count as plain "working"). t: seconds in that state.
   l: optional, 1 when the session is running a /loop.

   sent about once a second. A line of just "?" is a probe; we answer
   "CB:ACK\n" so the Mac can tell us apart from other usbmodem devices. */

static const char *TAG = "link";

#define RX_LINE_MAX 3072

static char s_line[RX_LINE_MAX];
static int s_len;
static bool s_overflow;
static buddy_state_t s_state;

static void copy_str(char *dst, size_t cap, const cJSON *item)
{
    if (cJSON_IsString(item) && item->valuestring) {
        strncpy(dst, item->valuestring, cap - 1);
        dst[cap - 1] = '\0';
    } else {
        dst[0] = '\0';
    }
}

static uint8_t parse_kind(const cJSON *item)
{
    static const char *const codes[KIND__COUNT] = {
        [KIND_IDLE] = "idle",          [KIND_WORKING] = "work",
        [KIND_THINKING] = "think",     [KIND_WRITING] = "write",
        [KIND_EDITING] = "edit",       [KIND_READING] = "read",
        [KIND_RUNNING] = "bash",       [KIND_SEARCHING] = "search",
        [KIND_BROWSING] = "web",       [KIND_DELEGATING] = "agent",
    };
    if (!cJSON_IsString(item)) return KIND_WORKING;
    for (int i = 0; i < KIND__COUNT; i++) {
        if (strcmp(item->valuestring, codes[i]) == 0) return (uint8_t)i;
    }
    return KIND_WORKING;
}

static void handle_line(const char *line, int len)
{
    if (len == 1 && line[0] == '?') {
        static const char ack[] = "CB:ACK\n";
        usb_serial_jtag_write_bytes((const uint8_t *)ack, sizeof(ack) - 1, pdMS_TO_TICKS(100));
        return;
    }

    cJSON *root = cJSON_ParseWithLength(line, len);
    if (!root) return;

    const cJSON *arr = cJSON_GetObjectItem(root, "s");
    if (cJSON_IsArray(arr)) {
        memset(&s_state, 0, sizeof(s_state));
        const cJSON *it;
        cJSON_ArrayForEach(it, arr) {
            if (s_state.count >= BUDDY_MAX_SESSIONS) break;
            buddy_session_t *b = &s_state.s[s_state.count++];
            copy_str(b->id, sizeof(b->id), cJSON_GetObjectItem(it, "i"));
            copy_str(b->name, sizeof(b->name), cJSON_GetObjectItem(it, "n"));
            b->kind = parse_kind(cJSON_GetObjectItem(it, "k"));
            b->loop = cJSON_IsTrue(cJSON_GetObjectItem(it, "l")) ||
                      cJSON_GetNumberValue(cJSON_GetObjectItem(it, "l")) > 0;
            const cJSON *t = cJSON_GetObjectItem(it, "t");
            b->secs = (cJSON_IsNumber(t) && t->valuedouble > 0) ? (uint32_t)t->valuedouble : 0;
        }
        ui_set_state(&s_state);
    }
    cJSON_Delete(root);
}

static void link_task(void *arg)
{
    uint8_t buf[128];
    while (1) {
        int n = usb_serial_jtag_read_bytes(buf, sizeof(buf), pdMS_TO_TICKS(50));
        for (int i = 0; i < n; i++) {
            char c = (char)buf[i];
            if (c == '\n' || c == '\r') {
                if (s_len > 0 && !s_overflow) {
                    s_line[s_len] = '\0';
                    handle_line(s_line, s_len);
                }
                s_len = 0;
                s_overflow = false;
            } else if (s_len < RX_LINE_MAX - 1) {
                s_line[s_len++] = c;
            } else {
                s_overflow = true;   /* drop the rest of an oversize line */
            }
        }
    }
}

bool link_host_present(void)
{
    return usb_serial_jtag_is_connected();
}

void link_init(void)
{
    usb_serial_jtag_driver_config_t cfg = {
        .rx_buffer_size = 4096,
        .tx_buffer_size = 256,
    };
    ESP_ERROR_CHECK(usb_serial_jtag_driver_install(&cfg));
    xTaskCreate(link_task, "link", 6144, NULL, 5, NULL);
    ESP_LOGI(TAG, "USB link ready");
}
