#include "include/config.h"
#include "include/stdint.h"
#include "include/fault.h"
#include "include/link_proto.h"
#include "include/ota.h"

/* Fault mask: two bits per probe, the Temp_ReadC100Status() verdict. It is the
   single source of truth for sensor errors and is mirrored to the Zigbee side
   over LNK_CMD_FAULT.
   fault_sent holds the mask the peer already has; 0xFF is unreachable as a
   mask (two bits per probe), so it doubles as "nothing mirrored yet" and as
   the re-sync trigger after a peer restart or a link loss. */
static uint8_t xdata fault_mask;
static uint8_t xdata fault_sent;

void Fault_Init(void) {
	/* Runtime, not a static initialiser: .mcs51.xdata.init is not copied by
	   the startup (xdata_clear owns XRAM), so the value would read as zero and
	   the first mask would never be sent. */
	fault_sent = 0xFF;
}

void Fault_UpdateSensor(uint8_t sensor, uint8_t st) {
	/* Two probes only: constant shifts, since a variable shift compiles to a
	   loop on this core. */
	if(sensor == TEMP_INTERNAL) {
		fault_mask = (uint8_t)((fault_mask & (uint8_t)~FAULT_MASK_INTERNAL) | st);
	}
	else {
		fault_mask = (uint8_t)((fault_mask & (uint8_t)~FAULT_MASK_EXTERNAL) |
		                       (uint8_t)(st << 2));
	}
}

void Fault_RequestReport(void) {
	fault_sent = 0xFF;
}

/* Local code for one probe: 0 = OK, else E1..E6. Derived from the same mask
   that goes to the peer, so screen and network can never disagree. */
uint8_t Fault_CodeFor(uint8_t sensor) {
	static const uint8_t code in_code[4]  = { 0, 5, 2, 1 };  /* OK/TIME/SHORT/OPEN */
	static const uint8_t code ext_code[4] = { 0, 6, 4, 3 };

	if(sensor == TEMP_INTERNAL) return in_code[fault_mask & FAULT_MASK_INTERNAL];
	return ext_code[(uint8_t)((fault_mask & FAULT_MASK_EXTERNAL) >> 2)];
}

/* Mirror the mask to the peer when it differs from what the peer holds, and
   once after a peer restart / link loss (the peer cannot keep state across its
   own reset). No periodic refresh. */
void Fault_Tick(void) {
	if(!Link_PeerAlive() || Ota_IsPending()) {
		fault_sent = 0xFF;
		return;
	}
	if(fault_sent == fault_mask) return;
	if(Link_SendU8(LNK_CMD_FAULT, LNK_T_U8, fault_mask)) {
		fault_sent = fault_mask;
	}
}
