/* usbh_conf.h - USB Host settings for the micro-ROS build (zero printf, FreeRTOS heap). */

#ifndef __USBH_CONF_H
#define __USBH_CONF_H

#include "stm32f4xx_hal.h"
#include "FreeRTOS.h"
#include <stdlib.h>
#include <string.h>

#define USE_USB_FS                      1

#define USBH_MAX_NUM_ENDPOINTS          2
#define USBH_MAX_NUM_INTERFACES         2
#define USBH_MAX_NUM_CONFIGURATION      1
#define USBH_MAX_NUM_SUPPORTED_CLASS    1
#define USBH_KEEP_CFG_DESCRIPTOR        0
#define USBH_MAX_SIZE_CONFIGURATION     0x200
#define USBH_MAX_DATA_BUFFER            0x200
#define USBH_DEBUG_LEVEL                0   /* Keep 0: no printf on USART2 */
#define USBH_USE_OS                     0

/* Use thread-safe FreeRTOS heap for USB Host allocations */
#define USBH_malloc                     pvPortMalloc
#define USBH_free                       vPortFree
#define USBH_memset                     memset
#define USBH_memcpy                     memcpy

#define USBH_UsrLog(...)
#define USBH_ErrLog(...)
#define USBH_DbgLog(...)

#endif /* __USBH_CONF_H */
