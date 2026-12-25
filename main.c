#include <stdio.h>
#include <string.h>
#include <stdbool.h>
#include <stdint.h>
#include "pico/stdlib.h"
#include "pico/multicore.h"
#include "pico/sync.h"
#include "pico/cyw43_arch.h"
#include "pico/cyw43_driver.h"
#include "cyw43.h"
#include "tusb.h"
#include "bth_device.h"

// Maximum sizes (4-byte aligned payloads for CYW43 DMA / bus operations)
#define HCI_BUFFER_SIZE     2048
#define EVENT_QUEUE_SIZE    16
#define ACL_RX_QUEUE_SIZE   12
#define CMD_TX_QUEUE_SIZE   16
#define ACL_TX_QUEUE_SIZE   12
#define MAX_CMD_LEN         260
#define MAX_EVENT_LEN       260
#define MAX_ACL_LEN         1032
#define RX_PUSH_MAX_RETRIES 500

// HCI H4 packet type indicators
#define HCI_PKT_CMD         0x01
#define HCI_PKT_ACL         0x02
#define HCI_PKT_EVT         0x04

//--------------------------------------------------------------------+
// Queue Structures (4-byte aligned for DMA / bus operations)
//--------------------------------------------------------------------+
typedef struct {
    uint16_t len;
    __attribute__((aligned(4))) uint8_t data[MAX_EVENT_LEN];
} event_item_t;

typedef struct {
    uint16_t len;
    __attribute__((aligned(4))) uint8_t data[MAX_CMD_LEN];
} cmd_item_t;

typedef struct {
    uint16_t len;
    __attribute__((aligned(4))) uint8_t data[MAX_ACL_LEN];
} acl_item_t;

static struct {
    event_item_t items[EVENT_QUEUE_SIZE];
    uint8_t head;
    uint8_t tail;
    uint8_t count;
} evt_q;

static struct {
    acl_item_t items[ACL_RX_QUEUE_SIZE];
    uint8_t head;
    uint8_t tail;
    uint8_t count;
} acl_rx_q;

static struct {
    cmd_item_t items[CMD_TX_QUEUE_SIZE];
    uint8_t head;
    uint8_t tail;
    uint8_t count;
} cmd_tx_q;

static struct {
    acl_item_t items[ACL_TX_QUEUE_SIZE];
    uint8_t head;
    uint8_t tail;
    uint8_t count;
} acl_tx_q;

static critical_section_t q_crit;

// State for assembling segmented ACL data from USB Bulk OUT (Core 0 only)
typedef struct {
    __attribute__((aligned(4))) uint8_t buffer[MAX_ACL_LEN];
    uint16_t expected_len;
    uint16_t received_len;
    bool in_progress;
} acl_rx_assembly_t;

static acl_rx_assembly_t acl_assembly = {0};

static inline void queues_init(void) {
    critical_section_init(&q_crit);
    evt_q.head    = evt_q.tail    = evt_q.count    = 0;
    acl_rx_q.head = acl_rx_q.tail = acl_rx_q.count = 0;
    cmd_tx_q.head = cmd_tx_q.tail = cmd_tx_q.count = 0;
    acl_tx_q.head = acl_tx_q.tail = acl_tx_q.count = 0;
}

static void queues_clear_all(void) {
    critical_section_enter_blocking(&q_crit);
    evt_q.head    = evt_q.tail    = evt_q.count    = 0;
    acl_rx_q.head = acl_rx_q.tail = acl_rx_q.count = 0;
    cmd_tx_q.head = cmd_tx_q.tail = cmd_tx_q.count = 0;
    acl_tx_q.head = acl_tx_q.tail = acl_tx_q.count = 0;
    critical_section_exit(&q_crit);

    acl_assembly.in_progress  = false;
    acl_assembly.expected_len = 0;
    acl_assembly.received_len = 0;
}

//--------------------------------------------------------------------+
// Inbound Queues: CYW43 (Core 1) -> USB (Core 0)
//--------------------------------------------------------------------+
static bool evt_q_push(const uint8_t *data, uint16_t len) {
    bool ok = false;
    critical_section_enter_blocking(&q_crit);
    if (evt_q.count < EVENT_QUEUE_SIZE && len <= MAX_EVENT_LEN) {
        evt_q.items[evt_q.head].len = len;
        memcpy(evt_q.items[evt_q.head].data, data, len);
        evt_q.head = (uint8_t) ((evt_q.head + 1) % EVENT_QUEUE_SIZE);
        evt_q.count++;
        ok = true;
    }
    critical_section_exit(&q_crit);
    return ok;
}

static bool evt_q_peek(event_item_t **item) {
    bool ok = false;
    critical_section_enter_blocking(&q_crit);
    if (evt_q.count > 0) {
        *item = &evt_q.items[evt_q.tail];
        ok = true;
    }
    critical_section_exit(&q_crit);
    return ok;
}

static void evt_q_pop(void) {
    critical_section_enter_blocking(&q_crit);
    if (evt_q.count > 0) {
        evt_q.tail = (uint8_t) ((evt_q.tail + 1) % EVENT_QUEUE_SIZE);
        evt_q.count--;
    }
    critical_section_exit(&q_crit);
}

static bool acl_rx_q_push(const uint8_t *data, uint16_t len) {
    bool ok = false;
    critical_section_enter_blocking(&q_crit);
    if (acl_rx_q.count < ACL_RX_QUEUE_SIZE && len <= MAX_ACL_LEN) {
        acl_rx_q.items[acl_rx_q.head].len = len;
        memcpy(acl_rx_q.items[acl_rx_q.head].data, data, len);
        acl_rx_q.head = (uint8_t) ((acl_rx_q.head + 1) % ACL_RX_QUEUE_SIZE);
        acl_rx_q.count++;
        ok = true;
    }
    critical_section_exit(&q_crit);
    return ok;
}

static bool acl_rx_q_peek(acl_item_t **item) {
    bool ok = false;
    critical_section_enter_blocking(&q_crit);
    if (acl_rx_q.count > 0) {
        *item = &acl_rx_q.items[acl_rx_q.tail];
        ok = true;
    }
    critical_section_exit(&q_crit);
    return ok;
}

static void acl_rx_q_pop(void) {
    critical_section_enter_blocking(&q_crit);
    if (acl_rx_q.count > 0) {
        acl_rx_q.tail = (uint8_t) ((acl_rx_q.tail + 1) % ACL_RX_QUEUE_SIZE);
        acl_rx_q.count--;
    }
    critical_section_exit(&q_crit);
}

//--------------------------------------------------------------------+
// Outbound Queues: USB (Core 0) -> CYW43 (Core 1)
//--------------------------------------------------------------------+
static bool cmd_tx_q_push(const uint8_t *data, uint16_t len) {
    bool ok = false;
    critical_section_enter_blocking(&q_crit);
    if (cmd_tx_q.count < CMD_TX_QUEUE_SIZE && len <= MAX_CMD_LEN) {
        cmd_tx_q.items[cmd_tx_q.head].len = len;
        memcpy(cmd_tx_q.items[cmd_tx_q.head].data, data, len);
        cmd_tx_q.head = (uint8_t) ((cmd_tx_q.head + 1) % CMD_TX_QUEUE_SIZE);
        cmd_tx_q.count++;
        ok = true;
    }
    critical_section_exit(&q_crit);
    return ok;
}

static bool cmd_tx_q_pop(uint8_t *out_buf, uint16_t *out_len) {
    bool ok = false;
    critical_section_enter_blocking(&q_crit);
    if (cmd_tx_q.count > 0) {
        uint16_t len = cmd_tx_q.items[cmd_tx_q.tail].len;
        memcpy(out_buf, cmd_tx_q.items[cmd_tx_q.tail].data, len);
        *out_len = len;
        cmd_tx_q.tail = (uint8_t) ((cmd_tx_q.tail + 1) % CMD_TX_QUEUE_SIZE);
        cmd_tx_q.count--;
        ok = true;
    }
    critical_section_exit(&q_crit);
    return ok;
}

static bool acl_tx_q_push(const uint8_t *data, uint16_t len) {
    bool ok = false;
    critical_section_enter_blocking(&q_crit);
    if (acl_tx_q.count < ACL_TX_QUEUE_SIZE && len <= MAX_ACL_LEN) {
        acl_tx_q.items[acl_tx_q.head].len = len;
        memcpy(acl_tx_q.items[acl_tx_q.head].data, data, len);
        acl_tx_q.head = (uint8_t) ((acl_tx_q.head + 1) % ACL_TX_QUEUE_SIZE);
        acl_tx_q.count++;
        ok = true;
    }
    critical_section_exit(&q_crit);
    return ok;
}

static bool acl_tx_q_pop(uint8_t *out_buf, uint16_t *out_len) {
    bool ok = false;
    critical_section_enter_blocking(&q_crit);
    if (acl_tx_q.count > 0) {
        uint16_t len = acl_tx_q.items[acl_tx_q.tail].len;
        memcpy(out_buf, acl_tx_q.items[acl_tx_q.tail].data, len);
        *out_len = len;
        acl_tx_q.tail = (uint8_t) ((acl_tx_q.tail + 1) % ACL_TX_QUEUE_SIZE);
        acl_tx_q.count--;
        ok = true;
    }
    critical_section_exit(&q_crit);
    return ok;
}

//--------------------------------------------------------------------+
// Host -> Controller Callbacks (Core 0: Enqueue for Core 1)
//--------------------------------------------------------------------+
void tud_bt_hci_cmd_cb(uint8_t *cmd_data, size_t cmd_len) {
    if (cmd_len == 0 || cmd_len > MAX_CMD_LEN) return;
    (void) cmd_tx_q_push(cmd_data, (uint16_t) cmd_len);
}

void tud_bt_acl_data_received_cb(uint8_t *acl_chunk, uint16_t chunk_len) {
    if (chunk_len == 0) return;

    if (!acl_assembly.in_progress) {
        if (chunk_len < 4) return;

        uint16_t payload_len = (uint16_t) (acl_chunk[2] | (((uint16_t) acl_chunk[3]) << 8));
        uint32_t total_len   = 4u + (uint32_t) payload_len;

        if (total_len > MAX_ACL_LEN) {
            return;
        }

        acl_assembly.expected_len = (uint16_t) total_len;
        acl_assembly.received_len = 0;
        acl_assembly.in_progress  = true;
    }

    uint16_t to_copy = chunk_len;
    if ((uint32_t) acl_assembly.received_len + to_copy > acl_assembly.expected_len) {
        to_copy = (uint16_t) (acl_assembly.expected_len - acl_assembly.received_len);
    }

    memcpy(&acl_assembly.buffer[acl_assembly.received_len], acl_chunk, to_copy);
    acl_assembly.received_len = (uint16_t) (acl_assembly.received_len + to_copy);

    if (acl_assembly.received_len >= acl_assembly.expected_len) {
        (void) acl_tx_q_push(acl_assembly.buffer, acl_assembly.expected_len);

        acl_assembly.in_progress  = false;
        acl_assembly.received_len = 0;
        acl_assembly.expected_len = 0;
    }
}

void tud_bt_reset_cb(void) {
    queues_clear_all();
}

void tud_umount_cb(void) {
    queues_clear_all();
}

//--------------------------------------------------------------------+
// Queue Flushing to USB (Core 0)
//--------------------------------------------------------------------+
static void flush_usb_queues(void) {
    if (!tud_bt_is_ready()) return;

    // Check pending HCI Events
    if (!tud_bt_event_is_busy()) {
        event_item_t *item;
        if (evt_q_peek(&item)) {
            // Buffer stays alive in evt_q until tud_bt_event_sent_cb
            (void) tud_bt_event_send(item->data, item->len);
        }
    }

    // Check pending ACL packets
    if (!tud_bt_acl_is_busy()) {
        acl_item_t *item;
        if (acl_rx_q_peek(&item)) {
            // Buffer stays alive in acl_rx_q until tud_bt_acl_data_sent_cb
            (void) tud_bt_acl_data_send(item->data, item->len);
        }
    }
}

void tud_bt_event_sent_cb(uint16_t sent_bytes) {
    (void) sent_bytes;
    evt_q_pop();
    flush_usb_queues();
}

void tud_bt_acl_data_sent_cb(uint16_t sent_bytes) {
    (void) sent_bytes;
    acl_rx_q_pop();
    flush_usb_queues();
}

//--------------------------------------------------------------------+
// Core 1: Exclusive CYW43439 SPI Bridge (TX + RX)
//--------------------------------------------------------------------+
static void core1_hci_bridge_loop(void) {
    __attribute__((aligned(4))) static uint8_t tx_buf[MAX_ACL_LEN + 4];
    __attribute__((aligned(4))) static uint8_t rx_buf[HCI_BUFFER_SIZE];

    while (true) {
        bool did_work = false;
        uint16_t tx_len = 0;

        // 1. Outbound TX: Prioritize HCI Commands over ACL Data
        if (cmd_tx_q_pop(&tx_buf[4], &tx_len)) {
            tx_buf[0] = 0;
            tx_buf[1] = 0;
            tx_buf[2] = 0;
            tx_buf[3] = HCI_PKT_CMD;
            cyw43_bluetooth_hci_write(tx_buf, (uint32_t) tx_len + 4u);
            did_work = true;
        } else if (acl_tx_q_pop(&tx_buf[4], &tx_len)) {
            tx_buf[0] = 0;
            tx_buf[1] = 0;
            tx_buf[2] = 0;
            tx_buf[3] = HCI_PKT_ACL;
            cyw43_bluetooth_hci_write(tx_buf, (uint32_t) tx_len + 4u);
            did_work = true;
        }

        // 2. Inbound RX: Poll CYW43439 for Events and ACL Data
        uint32_t rx_len = 0;
        int res = cyw43_bluetooth_hci_read(rx_buf, sizeof(rx_buf), &rx_len);

        if (res == 0 && rx_len > 4) {
            did_work = true;

            if (tud_bt_is_ready()) {
                uint8_t packet_type  = rx_buf[3];
                uint8_t *payload     = &rx_buf[4];
                uint16_t payload_len = (uint16_t) (rx_len - 4u);

                if (packet_type == HCI_PKT_EVT) {
                    for (int retry = 0; retry < RX_PUSH_MAX_RETRIES && tud_bt_is_ready(); retry++) {
                        if (evt_q_push(payload, payload_len)) break;
                        sleep_us(100);
                    }
                } else if (packet_type == HCI_PKT_ACL) {
                    for (int retry = 0; retry < RX_PUSH_MAX_RETRIES && tud_bt_is_ready(); retry++) {
                        if (acl_rx_q_push(payload, payload_len)) break;
                        sleep_us(100);
                    }
                }
            }
        }

        if (!did_work) {
            sleep_us(50);
        }
    }
}

//--------------------------------------------------------------------+
// Main Application (Core 0)
//--------------------------------------------------------------------+
int main(void) {
    stdio_init_all();

    queues_init();

    // Initialize CYW43 wireless architecture
    if (cyw43_arch_init()) {
        return -1;
    }
    cyw43_init(&cyw43_state);

    // Initialize and load CYW43 Bluetooth firmware
    int bt_err = cyw43_bluetooth_hci_init();
    if (bt_err != 0) {
        return -2;
    }

    sleep_ms(100);

    // Initialize TinyUSB stack
    tusb_init();

    // Launch Core 1 as the exclusive owner of the CYW43439 SPI HCI bus
    multicore_launch_core1(core1_hci_bridge_loop);

    // Main loop on Core 0
    while (true) {
        tud_task();
        flush_usb_queues();
    }

    return 0;
}
