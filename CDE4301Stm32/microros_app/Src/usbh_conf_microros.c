/* usbh_conf_microros.c - USB OTG FS low-level driver for STM32F446RE + FreeRTOS.
 * Does: init PA11/PA12 USB Host peripheral, route OTG_FS_IRQn (priority 7), bridge USBH_LL_* to HAL_HCD.
 * Does NOT: parse controller reports, run tasks, or touch ROS/CAN. */

#include "stm32f4xx_hal.h"
#include "cmsis_os.h"
#include "usbh_core.h"
#include "usbh_conf.h"

HCD_HandleTypeDef hhcd_USB_OTG_FS;

/* Set up PA11/PA12 and enable USB OTG FS clock and interrupt */
void HAL_HCD_MspInit(HCD_HandleTypeDef *hhcd)
{
  GPIO_InitTypeDef g = {0};

  if (hhcd->Instance == USB_OTG_FS) {
    __HAL_RCC_GPIOA_CLK_ENABLE();

    g.Pin       = GPIO_PIN_11 | GPIO_PIN_12;
    g.Mode      = GPIO_MODE_AF_PP;
    g.Pull      = GPIO_NOPULL;
    g.Speed     = GPIO_SPEED_FREQ_VERY_HIGH;
    g.Alternate = GPIO_AF10_OTG_FS;
    HAL_GPIO_Init(GPIOA, &g);

    __HAL_RCC_USB_OTG_FS_CLK_ENABLE();
    /* Priority 7: below USART2/DMA (priority 5) so USB never delays micro-ROS */
    HAL_NVIC_SetPriority(OTG_FS_IRQn, 7, 0);
    HAL_NVIC_EnableIRQ(OTG_FS_IRQn);
  }
}

/* Disable USB OTG FS clock, pins, and interrupt */
void HAL_HCD_MspDeInit(HCD_HandleTypeDef *hhcd)
{
  if (hhcd->Instance == USB_OTG_FS) {
    __HAL_RCC_USB_OTG_FS_CLK_DISABLE();
    HAL_GPIO_DeInit(GPIOA, GPIO_PIN_11 | GPIO_PIN_12);
    HAL_NVIC_DisableIRQ(OTG_FS_IRQn);
  }
}

/* USB OTG FS interrupt handler */
void OTG_FS_IRQHandler(void)
{
  HAL_HCD_IRQHandler(&hhcd_USB_OTG_FS);
}

/* Advance USB Host 1 ms timer on every hardware Start-of-Frame interrupt */
void HAL_HCD_SOF_Callback(HCD_HandleTypeDef *hhcd)
{
  USBH_LL_IncTimer(hhcd->pData);
}

/* Notify USB Host stack when a USB device plugs in */
void HAL_HCD_Connect_Callback(HCD_HandleTypeDef *hhcd)
{
  USBH_LL_Connect(hhcd->pData);
}

/* Notify USB Host stack when a USB device unplugs */
void HAL_HCD_Disconnect_Callback(HCD_HandleTypeDef *hhcd)
{
  USBH_LL_Disconnect(hhcd->pData);
}

/* Notify USB Host stack when the root port finishes reset and enables */
void HAL_HCD_PortEnabled_Callback(HCD_HandleTypeDef *hhcd)
{
  USBH_LL_PortEnabled(hhcd->pData);
}

/* Clear port-enabled state without flagging a spurious disconnect during reset */
void HAL_HCD_PortDisabled_Callback(HCD_HandleTypeDef *hhcd)
{
  USBH_HandleTypeDef *phost = (USBH_HandleTypeDef *)hhcd->pData;
  USBH_LL_PortDisabled(hhcd->pData);
  phost->device.is_disconnected = 0U;
}

/* Unused URB-change hook (polling mode does not use an OS message queue) */
void HAL_HCD_HC_NotifyURBChange_Callback(HCD_HandleTypeDef *hhcd, uint8_t chnum,
                                         HCD_URBStateTypeDef urb_state)
{
  (void)hhcd;
  (void)chnum;
  (void)urb_state;
}

/* Initialize USB OTG FS Host peripheral (Full Speed, external 5 V VBUS) */
USBH_StatusTypeDef USBH_LL_Init(USBH_HandleTypeDef *phost)
{
  hhcd_USB_OTG_FS.Instance                 = USB_OTG_FS;
  hhcd_USB_OTG_FS.Init.Host_channels       = 8;
  hhcd_USB_OTG_FS.Init.dma_enable          = 0;
  hhcd_USB_OTG_FS.Init.low_power_enable    = 0;
  hhcd_USB_OTG_FS.Init.phy_itface          = HCD_PHY_EMBEDDED;
  hhcd_USB_OTG_FS.Init.Sof_enable          = 0;
  hhcd_USB_OTG_FS.Init.speed               = HCD_SPEED_FULL;
  hhcd_USB_OTG_FS.Init.vbus_sensing_enable = 0;
  hhcd_USB_OTG_FS.Init.lpm_enable          = 0;

  hhcd_USB_OTG_FS.pData = phost;
  phost->pData          = &hhcd_USB_OTG_FS;

  if (HAL_HCD_Init(&hhcd_USB_OTG_FS) != HAL_OK) {
    return USBH_FAIL;
  }

  USBH_LL_SetTimer(phost, HAL_HCD_GetCurrentFrame(&hhcd_USB_OTG_FS));
  return USBH_OK;
}

/* De-initialize USB OTG FS Host peripheral */
USBH_StatusTypeDef USBH_LL_DeInit(USBH_HandleTypeDef *phost)
{
  HAL_HCD_DeInit(phost->pData);
  return USBH_OK;
}

/* Start USB OTG FS Host peripheral */
USBH_StatusTypeDef USBH_LL_Start(USBH_HandleTypeDef *phost)
{
  HAL_HCD_Start(phost->pData);
  return USBH_OK;
}

/* Stop USB OTG FS Host peripheral */
USBH_StatusTypeDef USBH_LL_Stop(USBH_HandleTypeDef *phost)
{
  HAL_HCD_Stop(phost->pData);
  return USBH_OK;
}

/* Translate HAL HCD speed code into USB Host stack speed enum */
USBH_SpeedTypeDef USBH_LL_GetSpeed(USBH_HandleTypeDef *phost)
{
  /* ------------------------------------------------------------
   * USB PORT SPEED MAP: HAL HCD speed code -> USBH speed enum
   *   0       : high speed
   *   2       : low speed
   *   default : full speed (standard for OTG FS)
   * ------------------------------------------------------------ */
  switch (HAL_HCD_GetCurrentSpeed(phost->pData)) {
  /* High-speed device -> USBH_SPEED_HIGH */
  case 0:  return USBH_SPEED_HIGH;
  /* Low-speed device -> USBH_SPEED_LOW */
  case 2:  return USBH_SPEED_LOW;
  /* Full-speed device (or default) -> USBH_SPEED_FULL */
  default: return USBH_SPEED_FULL;
  }
}

/* Trigger a USB bus reset on the host port */
USBH_StatusTypeDef USBH_LL_ResetPort(USBH_HandleTypeDef *phost)
{
  HAL_HCD_ResetPort(phost->pData);
  return USBH_OK;
}

/* Return byte count received in the last transfer on a host pipe */
uint32_t USBH_LL_GetLastXferSize(USBH_HandleTypeDef *phost, uint8_t pipe)
{
  return HAL_HCD_HC_GetXferCount(phost->pData, pipe);
}

/* Configure a host channel pipe for an endpoint */
USBH_StatusTypeDef USBH_LL_OpenPipe(USBH_HandleTypeDef *phost, uint8_t pipe,
                                    uint8_t epnum, uint8_t dev_address,
                                    uint8_t speed, uint8_t ep_type, uint16_t mps)
{
  HAL_HCD_HC_Init(phost->pData, pipe, epnum, dev_address, speed, ep_type, mps);
  return USBH_OK;
}

/* Halt and close a host channel pipe */
USBH_StatusTypeDef USBH_LL_ClosePipe(USBH_HandleTypeDef *phost, uint8_t pipe)
{
  HAL_HCD_HC_Halt(phost->pData, pipe);
  return USBH_OK;
}

/* Submit a USB request block (URB) on a host channel pipe */
USBH_StatusTypeDef USBH_LL_SubmitURB(USBH_HandleTypeDef *phost, uint8_t pipe,
                                     uint8_t direction, uint8_t ep_type,
                                     uint8_t token, uint8_t *pbuff,
                                     uint16_t length, uint8_t do_ping)
{
  HAL_HCD_HC_SubmitRequest(phost->pData, pipe, direction, ep_type, token, pbuff, length, do_ping);
  return USBH_OK;
}

/* Read current URB transfer state for a host channel pipe */
USBH_URBStateTypeDef USBH_LL_GetURBState(USBH_HandleTypeDef *phost, uint8_t pipe)
{
  return (USBH_URBStateTypeDef)HAL_HCD_HC_GetURBState(phost->pData, pipe);
}

/* Controller dongle is powered directly from the 5 V pin; yield instead of HAL_Delay */
USBH_StatusTypeDef USBH_LL_DriverVBUS(USBH_HandleTypeDef *phost, uint8_t state)
{
  (void)phost;
  (void)state;
  USBH_Delay(100);
  return USBH_OK;
}

/* Set DATA0/DATA1 PID toggle bit for a host channel pipe */
USBH_StatusTypeDef USBH_LL_SetToggle(USBH_HandleTypeDef *phost, uint8_t pipe, uint8_t toggle)
{
  HCD_HandleTypeDef *hhcd = (HCD_HandleTypeDef *)phost->pData;
  if (hhcd->hc[pipe].ep_is_in) {
    hhcd->hc[pipe].toggle_in = toggle;
  } else {
    hhcd->hc[pipe].toggle_out = toggle;
  }
  return USBH_OK;
}

/* Read DATA0/DATA1 PID toggle bit for a host channel pipe */
uint8_t USBH_LL_GetToggle(USBH_HandleTypeDef *phost, uint8_t pipe)
{
  HCD_HandleTypeDef *hhcd = (HCD_HandleTypeDef *)phost->pData;
  return hhcd->hc[pipe].ep_is_in ? hhcd->hc[pipe].toggle_in : hhcd->hc[pipe].toggle_out;
}

/* Non-blocking delay for USB Host stack when FreeRTOS scheduler is running */
void USBH_Delay(uint32_t delay_ms)
{
  if (osKernelGetState() == osKernelRunning) {
    osDelay(delay_ms);
  } else {
    HAL_Delay(delay_ms);
  }
}
