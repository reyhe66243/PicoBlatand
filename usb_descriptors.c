#include "tusb.h"
#include "usb_descriptors.h"
#include "pico/unique_id.h"

//--------------------------------------------------------------------+
// Device Descriptor
//--------------------------------------------------------------------+
static const tusb_desc_device_t desc_device = {
    .bLength            = sizeof(tusb_desc_device_t),
    .bDescriptorType    = TUSB_DESC_DEVICE,
    .bcdUSB             = 0x0200,

    // Bluetooth Wireless Controller Class (0xE0, 0x01, 0x01)
    .bDeviceClass       = TUSB_CLASS_WIRELESS_CONTROLLER, // 0xE0
    .bDeviceSubClass    = 0x01,                           // RF Controller
    .bDeviceProtocol    = 0x01,                           // Bluetooth Programming Interface

    .bMaxPacketSize0    = CFG_TUD_ENDPOINT0_SIZE,

    .idVendor           = 0x2E8A, // Raspberry Pi
    .idProduct          = 0x000B, // Pico W Bluetooth Adapter
    .bcdDevice          = 0x0200,

    .iManufacturer      = STRID_MANUFACTURER,
    .iProduct           = STRID_PRODUCT,
    .iSerialNumber      = STRID_SERIAL,

    .bNumConfigurations = 0x01
};

uint8_t const * tud_descriptor_device_cb(void) {
    return (uint8_t const *) &desc_device;
}

//--------------------------------------------------------------------+
// Configuration Descriptor
//--------------------------------------------------------------------+
// Interface 0 (Primary Controller): 1 interface + 3 endpoints = 30 bytes
// Interface 1 (Isochronous SCO):    6 alternate settings * (9 + 2 * 7) = 138 bytes
#define BT_SCO_ALT_DESC_LEN (9 + 7 + 7)
#define CONFIG_TOTAL_LEN    (9 + (9 + 7 + 7 + 7) + (CFG_TUD_BTH_ISO_ALT_COUNT * BT_SCO_ALT_DESC_LEN))

#define BT_SCO_ALT_DESCRIPTOR(_alt, _pkt_size) \
    9, TUSB_DESC_INTERFACE, \
    ITF_NUM_BT_SCO, \
    (_alt), \
    2, \
    TUSB_CLASS_WIRELESS_CONTROLLER, \
    0x01, \
    0x01, \
    0, \
    7, TUSB_DESC_ENDPOINT, \
    EPNUM_BT_SCO_OUT, \
    TUSB_XFER_ISOCHRONOUS, \
    U16_TO_U8S_LE(_pkt_size), \
    1, \
    7, TUSB_DESC_ENDPOINT, \
    EPNUM_BT_SCO_IN, \
    TUSB_XFER_ISOCHRONOUS, \
    U16_TO_U8S_LE(_pkt_size), \
    1

static const uint8_t desc_configuration[] = {
    // Configuration Descriptor
    9, TUSB_DESC_CONFIGURATION,
    U16_TO_U8S_LE(CONFIG_TOTAL_LEN),
    ITF_NUM_TOTAL, // 2 Interfaces (Primary HCI + Isochronous SCO)
    1,             // Configuration value
    0,             // Configuration string index
    0x80,          // Bus powered
    100,           // 200 mA max power

    // Interface 0: Bluetooth Primary Controller (HCI Commands, Events, ACL Data)
    9, TUSB_DESC_INTERFACE,
    ITF_NUM_BT_PRIMARY, // bInterfaceNumber
    0,                  // bAlternateSetting
    3,                  // bNumEndpoints
    TUSB_CLASS_WIRELESS_CONTROLLER,
    0x01,
    0x01,
    0,

    // Endpoint: HCI Event (Interrupt IN)
    7, TUSB_DESC_ENDPOINT,
    EPNUM_BT_EVT,
    TUSB_XFER_INTERRUPT,
    U16_TO_U8S_LE(CFG_TUD_BTH_EVENT_EPSIZE),
    1, // 1 ms polling interval

    // Endpoint: HCI ACL Data OUT (Bulk OUT)
    7, TUSB_DESC_ENDPOINT,
    EPNUM_BT_ACL_OUT,
    TUSB_XFER_BULK,
    U16_TO_U8S_LE(CFG_TUD_BTH_DATA_EPSIZE),
    0,

    // Endpoint: HCI ACL Data IN (Bulk IN)
    7, TUSB_DESC_ENDPOINT,
    EPNUM_BT_ACL_IN,
    TUSB_XFER_BULK,
    U16_TO_U8S_LE(CFG_TUD_BTH_DATA_EPSIZE),
    0,

    // Interface 1: Bluetooth Isochronous (SCO) with standard Alt Settings 0..5
    // Required by Bluetooth Core Spec Vol 4 Part B and Windows BTHUSB.SYS
    BT_SCO_ALT_DESCRIPTOR(0, 0),  // Alt 0: Idle / zero bandwidth (no DPRAM used)
    BT_SCO_ALT_DESCRIPTOR(1, 9),  // Alt 1: 1 x 8-bit voice channel
    BT_SCO_ALT_DESCRIPTOR(2, 17), // Alt 2: 1 x 16-bit / 2 x 8-bit voice channel
    BT_SCO_ALT_DESCRIPTOR(3, 25), // Alt 3: 3 x 8-bit voice channel
    BT_SCO_ALT_DESCRIPTOR(4, 33), // Alt 4: 2 x 16-bit voice channel
    BT_SCO_ALT_DESCRIPTOR(5, 49)  // Alt 5: 3 x 16-bit voice channel
};

_Static_assert(sizeof(desc_configuration) == CONFIG_TOTAL_LEN,
               "Configuration descriptor size mismatch");

uint8_t const * tud_descriptor_configuration_cb(uint8_t index) {
    (void) index;
    return desc_configuration;
}

//--------------------------------------------------------------------+
// String Descriptors
//--------------------------------------------------------------------+
static char const *string_desc_arr[] = {
    [STRID_LANGID]       = (const char[]) { 0x09, 0x04 }, // English (0x0409)
    [STRID_MANUFACTURER] = "Raspberry Pi",
    [STRID_PRODUCT]      = "PicoBlatand Bluetooth Adapter",
    [STRID_SERIAL]       = NULL, // Populated dynamically with unique board ID
};

static uint16_t _desc_str[64];

uint16_t const * tud_descriptor_string_cb(uint8_t index, uint16_t langid) {
    (void) langid;
    uint8_t chr_count;

    if (index == STRID_LANGID) {
        memcpy(&_desc_str[1], string_desc_arr[STRID_LANGID], 2);
        chr_count = 1;
    } else if (index == STRID_SERIAL) {
        char serial_buf[2 * PICO_UNIQUE_BOARD_ID_SIZE_BYTES + 1];
        pico_get_unique_board_id_string(serial_buf, sizeof(serial_buf));
        chr_count = (uint8_t) strlen(serial_buf);
        if (chr_count > 63) chr_count = 63;
        for (uint8_t i = 0; i < chr_count; i++) {
            _desc_str[1 + i] = serial_buf[i];
        }
    } else {
        if (index >= sizeof(string_desc_arr) / sizeof(string_desc_arr[0])) {
            return NULL;
        }
        const char *str = string_desc_arr[index];
        if (!str) return NULL;

        chr_count = (uint8_t) strlen(str);
        if (chr_count > 63) chr_count = 63;
        for (uint8_t i = 0; i < chr_count; i++) {
            _desc_str[1 + i] = str[i];
        }
    }

    _desc_str[0] = (uint16_t) ((TUSB_DESC_STRING << 8) | (2 * chr_count + 2));
    return _desc_str;
}
