#ifndef _USB_DESCRIPTORS_H_
#define _USB_DESCRIPTORS_H_

#include "tusb.h"

// Interface indices (Bluetooth Core Spec Vol 4, Part B)
enum {
    ITF_NUM_BT_PRIMARY = 0,
    ITF_NUM_BT_SCO     = 1,
    ITF_NUM_TOTAL      = 2,
};

// Endpoint definitions for Bluetooth HCI
#define EPNUM_BT_EVT     0x81
#define EPNUM_BT_ACL_OUT 0x02
#define EPNUM_BT_ACL_IN  0x82
#define EPNUM_BT_SCO_OUT 0x03
#define EPNUM_BT_SCO_IN  0x83

// String indices
enum {
    STRID_LANGID = 0,
    STRID_MANUFACTURER,
    STRID_PRODUCT,
    STRID_SERIAL,
};

#endif // _USB_DESCRIPTORS_H_
