#ifndef _TUSB_CONFIG_H_
#define _TUSB_CONFIG_H_

#ifdef __cplusplus
extern "C" {
#endif

//--------------------------------------------------------------------+
// Board Configuration
//--------------------------------------------------------------------+

#define CFG_TUSB_MCU              OPT_MCU_RP2040
#define CFG_TUSB_RHPORT0_MODE     (OPT_MODE_DEVICE | OPT_MODE_FULL_SPEED)
#define BOARD_DEVICE_RHPORT_NUM   0

#define CFG_TUSB_MEM_SECTION
#define CFG_TUSB_MEM_ALIGN        __attribute__ ((aligned(4)))

//--------------------------------------------------------------------+
// Common Configuration
//--------------------------------------------------------------------+

#define CFG_TUD_ENDPOINT0_SIZE    64

// Bluetooth HCI endpoints
// 64-byte Event endpoint avoids fragmentation timeouts on large HCI events
// (can be changed to 16 if a host requires strict USB 1.1/FS recommended size)
#define CFG_TUD_BTH_EVENT_EPSIZE  64
#define CFG_TUD_BTH_DATA_EPSIZE   64

// Number of Isochronous (SCO) alternate settings on Interface 1 (Alt 0..5)
#define CFG_TUD_BTH_ISO_ALT_COUNT 6

#ifdef __cplusplus
}
#endif

#endif /* _TUSB_CONFIG_H_ */
