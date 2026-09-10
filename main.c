#include <stdio.h>
#include <string.h>
#include <stdbool.h>
#include "pico/stdlib.h"
#include "pico/multicore.h"
#include "pico/sync.h"
#include "pico/cyw43_arch.h"
#include "pico/cyw43_driver.h"
#include "cyw43.h"
#include "tusb.h"
#include "bth_device.h"

// Maximum sizes
#define HCI_BUFFER_SIZE     2048
#define EVENT_QUEUE_SIZE    16
#define ACL_QUEUE_SIZE      8
#define MAX_EVENT_LEN       260
#define MAX_ACL_LEN         1028

//--------------------------------------------------------------------+
// Queue Structures (4-byte aligned for DMA / bus operations)
//--------------------------------------------------------------------+
typedef struct {
    uint16_t len;
    __attribute__((aligned(4))) uint8_t data[MAX_EVENT_LEN];
} event_item_t;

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
    acl_item_t items[ACL_QUEUE_SIZE];
    uint8_t head;
    uint8_t tail;
    uint8_t count;
} acl_q;

static critical_section_t q_crit;

static inline void queue_init(void) {
    critical_section_init(&q_crit);
    evt_q.head = evt_q.tail = evt_q.count = 0;
    acl_q.head = acl_q.tail = acl_q.count = 0;
}

static bool evt_q_push(const uint8_t *data, uint16_t len) {
    bool ok = false;
    critical_section_enter_blocking(&q_crit);
    if (evt_q.count < EVENT_QUEUE_SIZE && len <= MAX_EVENT_LEN) {
        evt_q.items[evt_q.head].len = len;
        memcpy(evt_q.items[evt_q.head].data, data, len);
        evt_q.head = (evt_q.head + 1) % EVENT_QUEUE_SIZE;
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
        evt_q.tail = (evt_q.tail + 1) % EVENT_QUEUE_SIZE;
        evt_q.count--;
    }
    critical_section_exit(&q_crit);
}

static bool acl_q_push(const uint8_t *data, uint16_t len) {
    bool ok = false;
    critical_section_enter_blocking(&q_crit);
    if (acl_q.count < ACL_QUEUE_SIZE && len <= MAX_ACL_LEN) {
        acl_q.items[acl_q.head].len = len;
        memcpy(acl_q.items[acl_q.head].data, data, len);
        acl_q.head = (acl_q.head + 1) % ACL_QUEUE_SIZE;
        acl_q.count++;
        ok = true;
    }
    critical_section_exit(&q_crit);
    return ok;
}

static bool acl_q_peek(acl_item_t **item) {
    bool ok = false;
    critical_section_enter_blocking(&q_crit);
    if (acl_q.count > 0) {
        *item = &acl_q.items[acl_q.tail];
        ok = true;
    }
    critical_section_exit(&q_crit);
    return ok;
}

static void acl_q_pop(void) {
    critical_section_enter_blocking(&q_crit);
    if (acl_q.count > 0) {
        acl_q.tail = (acl_q.tail + 1) % ACL_QUEUE_SIZE;
        acl_q.count--;
    }
    critical_section_exit(&q_crit);
}

//--------------------------------------------------------------------+
// Host -> Controller (USB to CYW43)
//--------------------------------------------------------------------+
__attribute__((aligned(4))) static uint8_t hci_cmd_tx_buf[MAX_EVENT_LEN + 4];

// Invoked when Linux sends an HCI Command on Endpoint 0
void tud_bt_hci_cmd_cb(uint8_t *cmd_data, size_t cmd_len) {
    if (cmd_len == 0 || cmd_len > MAX_EVENT_LEN) return;

    hci_cmd_tx_buf[0] = 0;
    hci_cmd_tx_buf[1] = 0;
    hci_cmd_tx_buf[2] = 0;
    hci_cmd_tx_buf[3] = 0x01; // HCI Command packet type
    memcpy(&hci_cmd_tx_buf[4], cmd_data, cmd_len);

    cyw43_bluetooth_hci_write(hci_cmd_tx_buf, cmd_len + 4);
}

// State for assembling segmented ACL data from USB Bulk OUT
typedef struct {
    __attribute__((aligned(4))) uint8_t buffer[MAX_ACL_LEN];
    uint16_t expected_len;
    uint16_t received_len;
    bool in_progress;
} acl_rx_assembly_t;

static acl_rx_assembly_t acl_assembly = {0};
__attribute__((aligned(4))) static uint8_t hci_acl_tx_buf[MAX_ACL_LEN + 4];

// Invoked when Linux sends ACL data on Bulk OUT
void tud_bt_acl_data_received_cb(uint8_t *acl_chunk, uint16_t chunk_len) {
    if (chunk_len == 0) return;

    if (!acl_assembly.in_progress) {
        if (chunk_len < 4) return;

        uint16_t payload_len = acl_chunk[2] | (((uint16_t)acl_chunk[3]) << 8);
        uint16_t total_len = 4 + payload_len;

        if (total_len > MAX_ACL_LEN) {
            return;
        }

        acl_assembly.expected_len = total_len;
        acl_assembly.received_len = 0;
        acl_assembly.in_progress = true;
    }

    uint16_t to_copy = chunk_len;
    if (acl_assembly.received_len + to_copy > acl_assembly.expected_len) {
        to_copy = acl_assembly.expected_len - acl_assembly.received_len;
    }

    memcpy(&acl_assembly.buffer[acl_assembly.received_len], acl_chunk, to_copy);
    acl_assembly.received_len += to_copy;

    if (acl_assembly.received_len >= acl_assembly.expected_len) {
        hci_acl_tx_buf[0] = 0;
        hci_acl_tx_buf[1] = 0;
        hci_acl_tx_buf[2] = 0;
        hci_acl_tx_buf[3] = 0x02; // HCI ACL packet type
        memcpy(&hci_acl_tx_buf[4], acl_assembly.buffer, acl_assembly.expected_len);

        cyw43_bluetooth_hci_write(hci_acl_tx_buf, acl_assembly.expected_len + 4);

        acl_assembly.in_progress = false;
        acl_assembly.received_len = 0;
        acl_assembly.expected_len = 0;
    }
}

//--------------------------------------------------------------------+
// Queue Flushing to USB
//--------------------------------------------------------------------+
static void flush_usb_queues(void) {
    // Check pending Events
    if (!tud_bt_event_is_busy()) {
        event_item_t *item;
        if (evt_q_peek(&item)) {
            // Initiate transfer (buffer stays alive in evt_q until tud_bt_event_sent_cb)
            tud_bt_event_send(item->data, item->len);
        }
    }

    // Check pending ACL packets
    if (!tud_bt_acl_is_busy()) {
        acl_item_t *item;
        if (acl_q_peek(&item)) {
            // Initiate transfer (buffer stays alive in acl_q until tud_bt_acl_data_sent_cb)
            tud_bt_acl_data_send(item->data, item->len);
        }
    }
}

// Invoked when hardware transfer of Event is complete
void tud_bt_event_sent_cb(uint16_t sent_bytes) {
    (void) sent_bytes;
    // Now that the event is delivered, safely pop from queue
    evt_q_pop();
    // Dispatch next event if waiting
    flush_usb_queues();
}

// Invoked when hardware transfer of ACL data is complete
void tud_bt_acl_data_sent_cb(uint16_t sent_bytes) {
    (void) sent_bytes;
    // Now that the ACL packet is delivered, safely pop from queue
    acl_q_pop();
    // Dispatch next ACL packet if waiting
    flush_usb_queues();
}

//--------------------------------------------------------------------+
// Core 1: Controller -> Host (CYW43 to USB Queue)
//--------------------------------------------------------------------+
static void core1_hci_rx_loop(void) {
    __attribute__((aligned(4))) static uint8_t rx_buf[HCI_BUFFER_SIZE];
    uint32_t len = 0;

    while (true) {
        int res = cyw43_bluetooth_hci_read(rx_buf, sizeof(rx_buf), &len);

        if (res == 0 && len > 4) {
            uint8_t packet_type = rx_buf[3];
            uint8_t *payload = &rx_buf[4];
            uint16_t payload_len = (uint16_t)(len - 4);

            if (packet_type == 0x04) {
                // HCI Event packet
                while (!evt_q_push(payload, payload_len)) {
                    sleep_us(100);
                }
            } else if (packet_type == 0x02) {
                // HCI ACL packet
                while (!acl_q_push(payload, payload_len)) {
                    sleep_us(100);
                }
            }
        } else {
            sleep_us(100);
        }
    }
}

//--------------------------------------------------------------------+
// Main Application (Core 0)
//--------------------------------------------------------------------+
int main(void) {
    stdio_init_all();

    queue_init();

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

    sleep_ms(100);

    // Launch Core 1 to poll the CYW43 radio
    multicore_launch_core1(core1_hci_rx_loop);

    // Main loop on Core 0
    while (true) {
        tud_task();
        flush_usb_queues();
    }

    return 0;
}
