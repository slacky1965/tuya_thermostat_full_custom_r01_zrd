#ifndef _FAULT_H_
#define _FAULT_H_

#include "include/stdint.h"
#include "include/sensor_ntc.h"

/* Fault mask: two bits per probe, holding its Temp_ReadC100Status() verdict
   (0 = OK). The low nibble is the internal probe, the high nibble the external
   one, so the peer can name the exact error from a single byte. */
#define FAULT_MASK_INTERNAL     0x03u
#define FAULT_MASK_EXTERNAL     0x0Cu
#define FAULT_GET_INTERNAL(m)   ((uint8_t)((m) & FAULT_MASK_INTERNAL))
#define FAULT_GET_EXTERNAL(m)   ((uint8_t)(((m) >> 2) & FAULT_MASK_INTERNAL))

void Fault_Init(void);
void Fault_UpdateSensor(uint8_t sensor, uint8_t st);
uint8_t Fault_CodeFor(uint8_t sensor);      /* 0 = OK, else E1..E6 */
void Fault_RequestReport(void);
void Fault_Tick(void);

#endif
