#ifndef _APP_FAULT_H_
#define _APP_FAULT_H_

#include "tl_common.h"

/* Sensor fault mask mirrored from the CA51F253L2 over LNK_CMD_FAULT: two bits
   per probe holding its read verdict (0 = OK, 1 = timeout, 2 = short,
   3 = open). The low nibble is the internal probe, the high nibble the
   external one. */
#define APP_FAULT_MASK_INTERNAL     0x03
#define APP_FAULT_MASK_EXTERNAL     0x0C

/* Mask arrived from the display MCU. */
void App_Fault_Apply(uint8_t mask);

/* A mirrored temperature changed: the range verdict must be re-evaluated. */
void App_Fault_TempChanged(void);

/* Report pump: sends the owed alarmCount and repeats it while any alarm is
   active. Call from app_task(). */
void App_Fault_Poll(void);

#endif
