#ifndef _BTH_DEVICE_H_
#define _BTH_DEVICE_H_

#include "tusb.h"
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

// Application callbacks
void tud_bt_hci_cmd_cb(uint8_t *cmd_data, size_t cmd_len);
void tud_bt_acl_data_received_cb(uint8_t *acl_data, uint16_t data_len);
void tud_bt_event_sent_cb(uint16_t sent_bytes);
void tud_bt_acl_data_sent_cb(uint16_t sent_bytes);
void tud_bt_reset_cb(void);

// Application send APIs
bool tud_bt_event_send(const void *event_data, uint16_t event_len);
bool tud_bt_acl_data_send(const void *acl_data, uint16_t acl_len);

// Status queries
bool tud_bt_is_ready(void);
bool tud_bt_event_is_busy(void);
bool tud_bt_acl_is_busy(void);

#ifdef __cplusplus
}
#endif

#endif // _BTH_DEVICE_H_
