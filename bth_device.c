#include "bth_device.h"
#include <device/usbd_pvt.h>

//--------------------------------------------------------------------+
// Types and Internal State
//--------------------------------------------------------------------+
typedef struct {
    uint8_t  itf_num;
    uint8_t  iso_itf_num;
    uint8_t  iso_alt_setting;
    uint8_t  iso_alt_count;
    bool     has_iso_itf;
    volatile bool configured;

    uint8_t  ep_ev;
    uint8_t  ep_acl_in;
    uint8_t  ep_acl_out;
    uint16_t ep_ev_pkt_sz;
    uint16_t ep_acl_in_pkt_sz;

    CFG_TUSB_MEM_ALIGN uint8_t cmd_buf[260];
    CFG_TUSB_MEM_ALIGN uint8_t acl_out_buf[CFG_TUD_BTH_DATA_EPSIZE];
    CFG_TUSB_MEM_ALIGN uint8_t ctrl_rsp_buf[4];
    CFG_TUSB_MEM_ALIGN uint8_t zlp_buf[4];

    volatile bool evt_busy;
    volatile bool acl_in_busy;
    bool          evt_need_zlp;
    bool          acl_in_need_zlp;
    uint16_t      evt_sent_len;
    uint16_t      acl_in_sent_len;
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

TU_ATTR_WEAK void tud_bt_reset_cb(void) {
}

//--------------------------------------------------------------------+
// Application APIs
//--------------------------------------------------------------------+
bool tud_bt_is_ready(void) {
    return _btd.configured && (_btd.ep_ev != 0) && (_btd.ep_acl_in != 0) && tud_mounted();
}

bool tud_bt_event_is_busy(void) {
    if (!tud_bt_is_ready()) return true;
    return _btd.evt_busy || usbd_edpt_busy(BOARD_DEVICE_RHPORT_NUM, _btd.ep_ev);
}

bool tud_bt_acl_is_busy(void) {
    if (!tud_bt_is_ready()) return true;
    return _btd.acl_in_busy || usbd_edpt_busy(BOARD_DEVICE_RHPORT_NUM, _btd.ep_acl_in);
}

bool tud_bt_event_send(const void *event_data, uint16_t event_len) {
    if (event_len == 0 || tud_bt_event_is_busy()) return false;

    _btd.evt_busy     = true;
    _btd.evt_sent_len = event_len;
    _btd.evt_need_zlp = (_btd.ep_ev_pkt_sz > 0) && ((event_len % _btd.ep_ev_pkt_sz) == 0);

    if (!usbd_edpt_xfer(BOARD_DEVICE_RHPORT_NUM, _btd.ep_ev, (uint8_t *)(uintptr_t) event_data, event_len)) {
        _btd.evt_busy     = false;
        _btd.evt_need_zlp = false;
        _btd.evt_sent_len = 0;
        return false;
    }
    return true;
}

bool tud_bt_acl_data_send(const void *acl_data, uint16_t acl_len) {
    if (acl_len == 0 || tud_bt_acl_is_busy()) return false;

    _btd.acl_in_busy     = true;
    _btd.acl_in_sent_len = acl_len;
    _btd.acl_in_need_zlp = (_btd.ep_acl_in_pkt_sz > 0) && ((acl_len % _btd.ep_acl_in_pkt_sz) == 0);

    if (!usbd_edpt_xfer(BOARD_DEVICE_RHPORT_NUM, _btd.ep_acl_in, (uint8_t *)(uintptr_t) acl_data, acl_len)) {
        _btd.acl_in_busy     = false;
        _btd.acl_in_need_zlp = false;
        _btd.acl_in_sent_len = 0;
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
    _btd.configured      = false;
    _btd.has_iso_itf     = false;
    _btd.iso_alt_setting = 0;
    _btd.iso_alt_count   = 0;
    _btd.ep_ev           = 0;
    _btd.ep_acl_in       = 0;
    _btd.ep_acl_out      = 0;
    _btd.ep_ev_pkt_sz    = 0;
    _btd.ep_acl_in_pkt_sz = 0;
    _btd.evt_busy        = false;
    _btd.acl_in_busy     = false;
    _btd.evt_need_zlp    = false;
    _btd.acl_in_need_zlp = false;
    _btd.evt_sent_len    = 0;
    _btd.acl_in_sent_len = 0;

    tud_bt_reset_cb();
}

static uint16_t btd_open_primary_itf(uint8_t rhport, tusb_desc_interface_t const *itf_desc, uint16_t max_len) {
    uint16_t const drv_len = sizeof(tusb_desc_interface_t) + 3 * sizeof(tusb_desc_endpoint_t);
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
    _btd.ep_ev        = desc_ep->bEndpointAddress;
    _btd.ep_ev_pkt_sz = tu_edpt_packet_size(desc_ep);

    desc_ep = (tusb_desc_endpoint_t const *) tu_desc_next(desc_ep);

    // Open Endpoint pair for Bulk ACL Data (OUT and IN)
    if (!usbd_open_edpt_pair(rhport, (uint8_t const *) desc_ep, 2,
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

    _btd.evt_busy        = false;
    _btd.acl_in_busy     = false;
    _btd.evt_need_zlp    = false;
    _btd.acl_in_need_zlp = false;
    _btd.evt_sent_len    = 0;
    _btd.acl_in_sent_len = 0;

    // Submit the initial read on Bulk OUT to receive ACL data from host
    if (!usbd_edpt_xfer(rhport, _btd.ep_acl_out, _btd.acl_out_buf, sizeof(_btd.acl_out_buf))) {
        return 0;
    }

    _btd.configured = true;
    return drv_len;
}

static uint16_t btd_open_iso_itf(tusb_desc_interface_t const *itf_desc, uint16_t max_len) {
    uint8_t const iso_itf_num = itf_desc->bInterfaceNumber;
    uint8_t const *p_desc     = (uint8_t const *) itf_desc;
    uint8_t const *p_end      = p_desc + max_len;
    uint8_t alt_count         = 0;

    // Consume Alt 0 and all subsequent alternate settings for Interface 1
    while (p_desc + sizeof(tusb_desc_interface_t) <= p_end) {
        tusb_desc_interface_t const *alt_itf = (tusb_desc_interface_t const *) p_desc;
        if (alt_itf->bDescriptorType != TUSB_DESC_INTERFACE ||
            alt_itf->bInterfaceNumber != iso_itf_num) {
            break;
        }

        if (alt_itf->bInterfaceClass != TUSB_CLASS_WIRELESS_CONTROLLER ||
            alt_itf->bInterfaceSubClass != 0x01 ||
            alt_itf->bInterfaceProtocol != 0x01 ||
            alt_itf->bAlternateSetting != alt_count ||
            alt_itf->bNumEndpoints != 2) {
            return 0;
        }

        uint16_t const alt_len = sizeof(tusb_desc_interface_t) + 2 * sizeof(tusb_desc_endpoint_t);
        if (p_desc + alt_len > p_end) {
            return 0;
        }

        tusb_desc_endpoint_t const *ep_desc = (tusb_desc_endpoint_t const *) tu_desc_next(alt_itf);
        bool has_in  = false;
        bool has_out = false;
        for (int i = 0; i < 2; i++) {
            if (ep_desc->bDescriptorType != TUSB_DESC_ENDPOINT ||
                ep_desc->bmAttributes.xfer != TUSB_XFER_ISOCHRONOUS) {
                return 0;
            }
            if (tu_edpt_dir(ep_desc->bEndpointAddress) == TUSB_DIR_IN) {
                has_in = true;
            } else {
                has_out = true;
            }
            ep_desc = (tusb_desc_endpoint_t const *) tu_desc_next(ep_desc);
        }
        if (!has_in || !has_out) {
            return 0;
        }

        p_desc += alt_len;
        alt_count++;
    }

    if (alt_count == 0) {
        return 0;
    }

    _btd.iso_itf_num     = iso_itf_num;
    _btd.iso_alt_setting = 0;
    _btd.iso_alt_count   = alt_count;
    _btd.has_iso_itf     = true;

    // Alt 0 has wMaxPacketSize = 0 (idle): no ISO endpoints opened in RP2040 DPRAM
    return (uint16_t) (p_desc - (uint8_t const *) itf_desc);
}

static uint16_t btd_open(uint8_t rhport, tusb_desc_interface_t const *itf_desc, uint16_t max_len) {
    if (itf_desc->bInterfaceClass != TUSB_CLASS_WIRELESS_CONTROLLER ||
        itf_desc->bInterfaceSubClass != 0x01 ||
        itf_desc->bInterfaceProtocol != 0x01 ||
        itf_desc->bAlternateSetting != 0) {
        return 0;
    }

    if (itf_desc->bNumEndpoints == 3) {
        return btd_open_primary_itf(rhport, itf_desc, max_len);
    }

    if (itf_desc->bNumEndpoints == 2) {
        return btd_open_iso_itf(itf_desc, max_len);
    }

    return 0;
}

static bool btd_control_xfer_cb(uint8_t rhport, uint8_t stage, tusb_control_request_t const *request) {
    // Handle standard SET_INTERFACE / GET_INTERFACE requests (required by Windows BTHUSB.SYS)
    if (request->bmRequestType_bit.type == TUSB_REQ_TYPE_STANDARD &&
        request->bmRequestType_bit.recipient == TUSB_REQ_RCPT_INTERFACE) {
        uint8_t const itf = (uint8_t) (request->wIndex & 0xFFu);
        uint8_t const alt = (uint8_t) (request->wValue & 0xFFu);

        if (request->bRequest == TUSB_REQ_SET_INTERFACE) {
            if (stage == CONTROL_STAGE_SETUP) {
                if (itf == _btd.itf_num) {
                    if (alt != 0) return false;
                    return tud_control_status(rhport, request);
                }
                if (_btd.has_iso_itf && itf == _btd.iso_itf_num) {
                    if (alt >= _btd.iso_alt_count) return false;
                    _btd.iso_alt_setting = alt;
                    return tud_control_status(rhport, request);
                }
                return false;
            }
            return true;
        }

        if (request->bRequest == TUSB_REQ_GET_INTERFACE) {
            if (stage == CONTROL_STAGE_SETUP) {
                if (itf == _btd.itf_num) {
                    _btd.ctrl_rsp_buf[0] = 0;
                    return tud_control_xfer(rhport, request, _btd.ctrl_rsp_buf, 1);
                }
                if (_btd.has_iso_itf && itf == _btd.iso_itf_num) {
                    _btd.ctrl_rsp_buf[0] = _btd.iso_alt_setting;
                    return tud_control_xfer(rhport, request, _btd.ctrl_rsp_buf, 1);
                }
                return false;
            }
            return true;
        }

        return false;
    }

    // Handle Class-specific HCI Command requests on Endpoint 0 (bmRequestType 0x20 or 0x21)
    if (request->bmRequestType_bit.type == TUSB_REQ_TYPE_CLASS &&
        request->bmRequestType_bit.direction == TUSB_DIR_OUT &&
        (request->bmRequestType_bit.recipient == TUSB_REQ_RCPT_DEVICE ||
         request->bmRequestType_bit.recipient == TUSB_REQ_RCPT_INTERFACE)) {
        if (stage == CONTROL_STAGE_SETUP) {
            if (request->wLength == 0 || request->wLength > sizeof(_btd.cmd_buf)) {
                return false;
            }
            return tud_control_xfer(rhport, request, _btd.cmd_buf, request->wLength);
        } else if (stage == CONTROL_STAGE_DATA) {
            tud_bt_hci_cmd_cb(_btd.cmd_buf, request->wLength);
            return true;
        }
        return true;
    }

    return false;
}

static bool btd_xfer_cb(uint8_t rhport, uint8_t ep_addr, xfer_result_t result, uint32_t xferred_bytes) {
    if (ep_addr == _btd.ep_acl_out) {
        // ACL Data received from Host
        if (result == XFER_RESULT_SUCCESS && xferred_bytes > 0) {
            tud_bt_acl_data_received_cb(_btd.acl_out_buf, (uint16_t) xferred_bytes);
        }

        // Prepare for the next incoming ACL packet from host
        if (_btd.configured) {
            usbd_edpt_xfer(rhport, _btd.ep_acl_out, _btd.acl_out_buf, sizeof(_btd.acl_out_buf));
        }
    } else if (ep_addr == _btd.ep_ev) {
        if (result == XFER_RESULT_SUCCESS) {
            // Send ZLP if payload length was an exact multiple of wMaxPacketSize
            if (_btd.evt_need_zlp) {
                _btd.evt_need_zlp = false;
                if (usbd_edpt_xfer(rhport, _btd.ep_ev, _btd.zlp_buf, 0)) {
                    return true;
                }
            }
            _btd.evt_busy = false;
            uint16_t const sent = _btd.evt_sent_len;
            _btd.evt_sent_len = 0;
            tud_bt_event_sent_cb(sent);
        } else {
            _btd.evt_need_zlp = false;
            _btd.evt_busy     = false;
            _btd.evt_sent_len = 0;
        }
    } else if (ep_addr == _btd.ep_acl_in) {
        if (result == XFER_RESULT_SUCCESS) {
            // Send ZLP if payload length was an exact multiple of wMaxPacketSize
            if (_btd.acl_in_need_zlp) {
                _btd.acl_in_need_zlp = false;
                if (usbd_edpt_xfer(rhport, _btd.ep_acl_in, _btd.zlp_buf, 0)) {
                    return true;
                }
            }
            _btd.acl_in_busy = false;
            uint16_t const sent = _btd.acl_in_sent_len;
            _btd.acl_in_sent_len = 0;
            tud_bt_acl_data_sent_cb(sent);
        } else {
            _btd.acl_in_need_zlp = false;
            _btd.acl_in_busy     = false;
            _btd.acl_in_sent_len = 0;
        }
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
