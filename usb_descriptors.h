#ifndef _USB_DESCRIPTORS_H_
#define _USB_DESCRIPTORS_H_

#include "tusb.h"

// Endpoint definitions for Bluetooth HCI
#define EPNUM_BT_EVT     0x81
#define EPNUM_BT_ACL_OUT 0x02
#define EPNUM_BT_ACL_IN  0x82

// String indices
enum {
    STRID_LANGID = 0,
    STRID_MANUFACTURER,
    STRID_PRODUCT,
    STRID_SERIAL,
};

#endif // _USB_DESCRIPTORS_H_
