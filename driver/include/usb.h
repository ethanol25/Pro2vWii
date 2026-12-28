#pragma once

// calls of /dev/usb/oh1 the bluetooth stack makes
#define USBV0_IOCTLV_CTRLMSG 0
#define USBV0_IOCTLV_BLKMSG  1
#define USBV0_IOCTLV_INTRMSG 2

// endpoints of the bluetooth chip
#define EP_HCI_CTRL     0x00
#define EP_HCI_EVENT    0x81
#define EP_ACL_DATA_IN  0x82
#define EP_ACL_DATA_OUT 0x02
