#include "bth_device.h"
#include <device/usbd_pvt.h>

//--------------------------------------------------------------------+
// Types and Internal State
//--------------------------------------------------------------------+
typedef struct {
    uint8_t itf_num;
    uint8_t ep_ev;
    uint8_t ep_acl_in;
    uint8_t ep_acl_out;
    uint16_t ep_acl_in_pkt_sz;

    CFG_TUSB_MEM_ALIGN uint8_t cmd_buf[260];
    CFG_TUSB_MEM_ALIGN uint8_t acl_out_buf[CFG_TUD_BTH_DATA_EPSIZE];

    volatile bool evt_busy;
    volatile bool acl_in_busy;
} btd_interface_t;

static btd_interface_t _btd;

// Weak implementations for optional callbacks
TU_ATTR_WEAK void tud_bt_hci_cmd_cb(uint8_t *cmd_data, size_t cmd_len) {
    (void) cmd_data;
    (void) cmd_len;
}

TU_ATTR_WEAK void tud_bt_acl_data_received_cb(uint8_t *acl_data, uint16_t data_len) {
    (void) acl_data;
    (void) data_len;
}

TU_ATTR_WEAK void tud_bt_event_sent_cb(uint16_t sent_bytes) {
    (void) sent_bytes;
}

TU_ATTR_WEAK void tud_bt_acl_data_sent_cb(uint16_t sent_bytes) {
    (void) sent_bytes;
}

//--------------------------------------------------------------------+
// Application APIs
//--------------------------------------------------------------------+
bool tud_bt_event_is_busy(void) {
    return _btd.evt_busy || usbd_edpt_busy(0, _btd.ep_ev);
}

bool tud_bt_acl_is_busy(void) {
    return _btd.acl_in_busy || usbd_edpt_busy(0, _btd.ep_acl_in);
}

bool tud_bt_event_send(const void *event_data, uint16_t event_len) {
    if (tud_bt_event_is_busy()) return false;
    _btd.evt_busy = true;
    if (!usbd_edpt_xfer(0, _btd.ep_ev, (uint8_t *)(uintptr_t)event_data, event_len)) {
        _btd.evt_busy = false;
        return false;
    }
    return true;
}

bool tud_bt_acl_data_send(const void *acl_data, uint16_t acl_len) {
    if (tud_bt_acl_is_busy()) return false;
    _btd.acl_in_busy = true;
    if (!usbd_edpt_xfer(0, _btd.ep_acl_in, (uint8_t *)(uintptr_t)acl_data, acl_len)) {
        _btd.acl_in_busy = false;
        return false;
    }
    return true;
}

//--------------------------------------------------------------------+
// TinyUSB Class Driver Implementation
//--------------------------------------------------------------------+
static void btd_init(void) {
    tu_memclr(&_btd, sizeof(_btd));
}

static bool btd_deinit(void) {
    return true;
}

static void btd_reset(uint8_t rhport) {
    (void) rhport;
    _btd.evt_busy = false;
    _btd.acl_in_busy = false;
}

static uint16_t btd_open(uint8_t rhport, tusb_desc_interface_t const *itf_desc, uint16_t max_len) {
    if (itf_desc->bInterfaceClass != TUSB_CLASS_WIRELESS_CONTROLLER ||
        itf_desc->bInterfaceSubClass != 0x01 ||
        itf_desc->bInterfaceProtocol != 0x01) {
        return 0;
    }

    if (itf_desc->bNumEndpoints != 3) {
        return 0;
    }

    const uint16_t drv_len = sizeof(tusb_desc_interface_t) + 3 * sizeof(tusb_desc_endpoint_t);
    if (max_len < drv_len) return 0;

    _btd.itf_num = itf_desc->bInterfaceNumber;

    tusb_desc_endpoint_t const *desc_ep = (tusb_desc_endpoint_t const *) tu_desc_next(itf_desc);

    // Endpoint 1: Interrupt IN (HCI Events)
    if (desc_ep->bDescriptorType != TUSB_DESC_ENDPOINT ||
        desc_ep->bmAttributes.xfer != TUSB_XFER_INTERRUPT ||
        tu_edpt_dir(desc_ep->bEndpointAddress) != TUSB_DIR_IN) {
        return 0;
    }
    if (!usbd_edpt_open(rhport, desc_ep)) return 0;
    _btd.ep_ev = desc_ep->bEndpointAddress;

    desc_ep = (tusb_desc_endpoint_t const *) tu_desc_next(desc_ep);

    // Open Endpoint pair for Bulk ACL Data (OUT and IN)
    if (!usbd_open_edpt_pair(rhport, (uint8_t const *)desc_ep, 2,
                             TUSB_XFER_BULK, &_btd.ep_acl_out, &_btd.ep_acl_in)) {
        return 0;
    }

    tusb_desc_endpoint_t const *ep_scan = desc_ep;
    for (int i = 0; i < 2; i++) {
        if (tu_edpt_dir(ep_scan->bEndpointAddress) == TUSB_DIR_IN) {
            _btd.ep_acl_in_pkt_sz = tu_edpt_packet_size(ep_scan);
        }
        ep_scan = (tusb_desc_endpoint_t const *) tu_desc_next(ep_scan);
    }

    // Submit the initial read on Bulk OUT to receive ACL data from host
    if (!usbd_edpt_xfer(rhport, _btd.ep_acl_out, _btd.acl_out_buf, sizeof(_btd.acl_out_buf))) {
        return 0;
    }

    return drv_len;
}

static bool btd_control_xfer_cb(uint8_t rhport, uint8_t stage, tusb_control_request_t const *request) {
    if (stage == CONTROL_STAGE_SETUP) {
        if (request->bmRequestType_bit.type == TUSB_REQ_TYPE_CLASS) {
            return tud_control_xfer(rhport, request, _btd.cmd_buf, sizeof(_btd.cmd_buf));
        }
        return false;
    } else if (stage == CONTROL_STAGE_DATA) {
        if (request->bmRequestType_bit.type == TUSB_REQ_TYPE_CLASS) {
            tud_bt_hci_cmd_cb(_btd.cmd_buf, request->wLength);
            return true;
        }
    }

    return true;
}

static bool btd_xfer_cb(uint8_t rhport, uint8_t ep_addr, xfer_result_t result, uint32_t xferred_bytes) {
    (void) result;

    if (ep_addr == _btd.ep_acl_out) {
        // ACL Data received from Host
        tud_bt_acl_data_received_cb(_btd.acl_out_buf, (uint16_t) xferred_bytes);

        // Prepare for the next incoming ACL packet from host
        usbd_edpt_xfer(rhport, _btd.ep_acl_out, _btd.acl_out_buf, sizeof(_btd.acl_out_buf));
    } else if (ep_addr == _btd.ep_ev) {
        // Event successfully sent to Host
        _btd.evt_busy = false;
        tud_bt_event_sent_cb((uint16_t) xferred_bytes);
    } else if (ep_addr == _btd.ep_acl_in) {
        // ACL Data successfully sent to Host
        _btd.acl_in_busy = false;
        tud_bt_acl_data_sent_cb((uint16_t) xferred_bytes);
    }

    return true;
}

// Register as application class driver
static const usbd_class_driver_t _bt_class_driver = {
    .name            = "BTH_HCI",
    .init            = btd_init,
    .deinit          = btd_deinit,
    .reset           = btd_reset,
    .open            = btd_open,
    .control_xfer_cb = btd_control_xfer_cb,
    .xfer_cb         = btd_xfer_cb,
    .sof             = NULL
};

usbd_class_driver_t const * usbd_app_driver_get_cb(uint8_t *driver_count) {
    *driver_count = 1;
    return &_bt_class_driver;
}
