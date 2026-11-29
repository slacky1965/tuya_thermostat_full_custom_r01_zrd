#include "app_main.h"
#include "app_fault.h"

/* ZCL Alarms (0x0009) for the thermostat.
 *
 * Two fault sources, both ending up in the same place:
 *   - probe health, mirrored from the CA51F253L2 as two bits per sensor
 *     (LNK_CMD_FAULT): timeout / short / open;
 *   - probe range, decided HERE: the probe temperatures are mirrored anyway
 *     (localTemperature = internal, outDoorTemperature = external, both the
 *     calibrated values the display MCU runs on), so over- and under-
 *     temperature cost nothing on the 8051 side, which has no flash left.
 *
 * A probe whose verdict is not OK reports its temperature as 0, so the range
 * check is skipped for it - otherwise every open probe would raise a low
 * temperature alarm.
 *
 * Every local alarm refers to the Thermostat cluster (0x0201); the codes are
 * vendor-specific (>= 0x80) so they cannot collide with the standard
 * Thermostat alarm codes 0x00..0x02. */

#define APP_FAULT_CLUSTER           0x0201

#define APP_FAULT_CODE_E1           0x81    /* internal probe open        */
#define APP_FAULT_CODE_E2           0x82    /* internal probe short       */
#define APP_FAULT_CODE_E5           0x85    /* internal ADC timeout       */
#define APP_FAULT_CODE_E3           0x83    /* external probe open        */
#define APP_FAULT_CODE_E4           0x84    /* external probe short       */
#define APP_FAULT_CODE_E6           0x86    /* external ADC timeout       */
#define APP_FAULT_CODE_IN_HI        0x90
#define APP_FAULT_CODE_IN_LO        0x91
#define APP_FAULT_CODE_EXT_HI       0x92
#define APP_FAULT_CODE_EXT_LO       0x93

#define APP_FAULT_CODE_NUM          10
#define APP_FAULT_REPORT_TICKS      (60UL * (uint32_t)CLOCK_16M_SYS_TIMER_CLK_1S)

/* Bit N of the active set maps to this alarm code. */
static const uint8_t app_fault_code_list[APP_FAULT_CODE_NUM] = {
	APP_FAULT_CODE_E5, APP_FAULT_CODE_E2, APP_FAULT_CODE_E1,
	APP_FAULT_CODE_E6, APP_FAULT_CODE_E4, APP_FAULT_CODE_E3,
	APP_FAULT_CODE_IN_HI, APP_FAULT_CODE_IN_LO,
	APP_FAULT_CODE_EXT_HI, APP_FAULT_CODE_EXT_LO
};

/* alarmCount lives in the Alarms cluster attribute table (app_endpoint_cfg.c);
   the vendor attribute file is disabled, so it is declared here. */
extern uint16_t zcl_attr_alarmCount;

/* Defined by src/zcl/zcl_alarm.c (our copy of the vendor file); the SDK header
   only publishes the Add/Alarm APIs, so the prototype lives here. */
extern void zcl_alarm_removeAllAlarmEntries(u8 endpoint);

static uint8_t  app_fault_state;                  /* probe verdicts        */
static uint16_t app_fault_active = 0xFFFF;        /* bit N = code N active */
static uint32_t app_fault_deadline;
static uint8_t  app_fault_pending;                /* one report is owed    */

static uint16_t app_fault_codes(void) {
	uint16_t bits = 0;
	uint8_t st;
	int16_t t;

	st = (uint8_t)(app_fault_state & APP_FAULT_MASK_INTERNAL);
	if(st) {
		bits |= (uint16_t)(1u << (uint8_t)(st - 1));
	}
	else {
		t = g_zcl_thermostatAttrs.localTemperature;
		if(t > ABS_MAX_HEATSETPOINT_LIMIT)      bits |= (uint16_t)(1u << 6);
		else if(t < ABS_MIN_HEATSETPOINT_LIMIT) bits |= (uint16_t)(1u << 7);
	}

	st = (uint8_t)((app_fault_state & APP_FAULT_MASK_EXTERNAL) >> 2);
	if(st) {
		bits |= (uint16_t)(1u << (uint8_t)(st + 2));
	}
	else {
		t = g_zcl_thermostatAttrs.outDoorTemperature;
		if(t > ABS_MAX_HEATSETPOINT_LIMIT)      bits |= (uint16_t)(1u << 8);
		else if(t < ABS_MIN_HEATSETPOINT_LIMIT) bits |= (uint16_t)(1u << 9);
	}

	return bits;
}

/* Rebuild the alarm log and the count whenever the active set changes. The set
   is tiny, so rebuilding is cheaper than diffing, and it keeps a code the
   coordinator dropped via GetAlarm out of the way. */
static void app_fault_sync(void) {
	uint16_t codes = app_fault_codes();
	uint16_t n = 0;
	uint8_t i;

	if(codes == app_fault_active) return;
	app_fault_active = codes;

	zcl_alarm_removeAllAlarmEntries(APP_ENDPOINT1);
	for(i = 0; i < APP_FAULT_CODE_NUM; i++) {
		if(codes & (uint16_t)(1u << i)) {
			zcl_alarm_AddAlarmTab(APP_ENDPOINT1, app_fault_code_list[i],
			                      APP_FAULT_CLUSTER, (uint32_t)clock_time());
			n++;
		}
	}
	zcl_attr_alarmCount = n;
	app_fault_pending = 1;
	APP_DEBUG(DEBUG_LINKLOG_EN, "fault codes 0x%04x, count %d\r\n",
	          (uint32_t)app_fault_active, (uint32_t)n);
}

/* Push the current state to the coordinator (EP1 of 0x0000 = z2m): one Alarm
   command per active code, then alarmCount. alarmCount is read-only, so the
   report is the only way the value travels without a manual read; the Alarm
   commands carry the codes themselves. */
static void app_fault_dst(epInfo_t *dst) {
	TL_SETSTRUCTCONTENT(*dst, 0);
	dst->dstAddrMode = APS_SHORT_DSTADDR_WITHEP;
	dst->dstAddr.shortAddr = 0x0000;
	dst->dstEp = 1;
	dst->profileId = 0x0104;
}

static void app_fault_announce(void) {
	epInfo_t dst;
	alarm_t alarm;
	uint8_t i;

	app_fault_dst(&dst);
	for(i = 0; i < APP_FAULT_CODE_NUM; i++) {
		if(app_fault_active & (uint16_t)(1u << i)) {
			alarm.alarmCode = app_fault_code_list[i];
			alarm.clusterId = APP_FAULT_CLUSTER;
			(void)zcl_alarm_alarmCmd(APP_ENDPOINT1, &dst, TRUE, &alarm);
		}
	}
	(void)zcl_sendReportCmd(APP_ENDPOINT1, &dst, TRUE, ZCL_FRAME_SERVER_CLIENT_DIR,
	                        ZCL_CLUSTER_GEN_ALARMS, ZCL_ATTRID_ALARM_COUNT,
	                        ZCL_DATA_TYPE_UINT16, (u8 *)&zcl_attr_alarmCount);
}

void App_Fault_Apply(uint8_t mask) {
	if(mask == app_fault_state) return;
	app_fault_state = mask;
	APP_DEBUG(DEBUG_LINKLOG_EN, "fault mask 0x%02x\r\n", (uint16_t)mask);
	app_fault_sync();
}

void App_Fault_TempChanged(void) {
	app_fault_sync();
}

void App_Fault_Poll(void) {
	if(app_fault_pending) {
		app_fault_pending = 0;
		app_fault_deadline = clock_time() + APP_FAULT_REPORT_TICKS;
		app_fault_announce();
		return;
	}
	/* No APS ack for a report: repeat it while an alarm stays active, so a
	   lost frame cannot leave z2m stuck on a stale count. */
	if(app_fault_active &&
	   (int32_t)(clock_time() - app_fault_deadline) >= 0) {
		app_fault_deadline = clock_time() + APP_FAULT_REPORT_TICKS;
		app_fault_announce();
	}
}
