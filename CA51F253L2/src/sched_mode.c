#include "include/config.h"
#include "include/modes.h"
#include "include/buttons.h"
#include "include/led.h"
#include "include/lcd.h"
#include "include/chars.h"                     /* CH_MINUS for the "--" field */
#include "include/rtc.h"
#include "include/link_proto.h"
#include "include/ota.h"

/* Weekly-schedule editor (schedule-set mode): 7 days x 6 slots, day-select  */
/* hub first; entered after the minute step of clock-set. Body moved         */
/* verbatim from main.c.                                                     */

/* Schedule-set mode (entered after the minutes step of clock-set): 7 days x 6  */
/* slots; each slot edits start time (h/m) and heat temperature. Starts on a    */
/* day-select hub (UP/DOWN pick the weekday, CLOCK enters it) so days can be    */
/* skipped; then "CLOCK" walks hours -> minutes -> temperature -> next slot ->  */
/* next day. Leaving with POWER/MENU commits the current slot and saves; slots  */
/* left untouched stay empty (0xFFFF), so fewer than 6 slots per day are        */
/* allowed.                                                                     */
uint8_t xdata sched_set;                    /* SCHED_SET_*                       */
uint8_t xdata sched_hub;                    /* 1 = day-select hub, 0 = editing   */
uint8_t xdata sched_day;                    /* 0..6 (Mon..Sun)                   */
uint8_t xdata sched_slot;                   /* 0..5                              */
uint8_t xdata sched_field;                  /* SCHED_FLD_*                       */
uint8_t xdata sched_h;                      /* edited hours   0..23              */
uint8_t xdata sched_m;                      /* edited minutes 0..59              */
int16_t xdata sched_temp;                   /* edited heat temperature x10       */
uint8_t xdata sched_h_set;                  /* 1 = hours field set (load/edit)   */
uint8_t xdata sched_m_set;                  /* 1 = minutes field set (load/edit) */
uint8_t xdata sched_dirty;                  /* 1 = pending report for this day   */
uint8_t xdata sched_send_mask;              /* days persisted but not yet sent   */
uint8_t xdata sched_changed;                /* 1 = edited at all this session:   */
                                            /* controls settings_save on exit    */

/********************************************************************************/
/* Schedule-set helpers.                                                        */
static schedule_t xdata *Sched_DayPtr(uint8_t day) {
	return Sched_DayRow((uint8_t)(day > 6 ? 6 : day));
}

/* Load the current slot into the working registers. An unused/invalid slot     */
/* leaves both time fields unset, so the editor draws "--:--" instead of a fake */
/* 00:00; the temperature is seeded from the occupied setpoint and only becomes */
/* real data once both time fields have been entered (see Sched_EntryValid).    */
void Sched_Set_Load(void) {
	schedule_t xdata *p = &Sched_DayPtr(sched_day)[sched_slot];

	if(!Sched_EntryValid(p)) {
		sched_h = 0;
		sched_m = 0;
		sched_temp = settings.occupiedHeatingSetpoint;
		sched_h_set = 0;
		sched_m_set = 0;
	}
	else {
		uint16_t minute = p->minute;

		sched_h = 0;
		while(minute >= 60) {
			minute -= 60;
			sched_h++;
		}
		sched_m = (uint8_t)minute;
		sched_temp = p->temperature;
		sched_h_set = 1;
		sched_m_set = 1;
	}
}

/* Store the working registers into the current slot. The slot becomes a real   */
/* transition only when BOTH time fields have been set: an edit that cannot     */
/* change the stored image - temperature only, or just one of the time fields - */
/* keeps the empty marker and never queues a day push.                          */
void Sched_Set_Store(void) {
	schedule_t xdata *p = &Sched_DayPtr(sched_day)[sched_slot];

	if(!(sched_h_set && sched_m_set)) {
		/* Empty slot: time marker + NO temperature. The old code stored the    */
		/* current setpoint here because the peer used to validate every entry  */
		/* of the day image - it no longer does, and a stale value in an unused */
		/* slot is exactly the junk we do not want.                             */
		p->minute = LNK_SCHED_TIME_EMPTY;
		p->temperature = 0;
		sched_dirty = 0;               /* nothing changed: do not push the day  */
	}
	else {
		p->minute = (uint16_t)sched_h * 60 + sched_m;
		p->temperature = sched_temp;
		if(sched_dirty) {
			sched_dirty = 0;
			sched_send_mask |= (uint8_t)(1U << sched_day);
		}
	}
}

void Sched_Set_Draw(void) {
	if(sched_hub) {
		/* day-select hub (stock composition): the house (roof + walls, no     */
		/* thermometer), Set (a schedule value is being set up), NET when      */
		/* joined, the blinking weekday cursor and "--" in the value digits    */
		/* (no slot temperature to show yet). Buffer clear only: the final     */
		/* Flush paints the frame in one go (Lcd_Clear would flash a blank     */
		/* frame twice a second while the cursor blinks).                      */
		Lcd_ClearBuf();
		Lcd_SymSet(SYM_HOME, 1);
		Lcd_SymSet(SYM_THERMO, 0);
		Lcd_SymSet(SYM_SET, 1);
		Lcd_SymSet(SYM_NET, (uint8_t)(Link_NetStatus() == LNK_NET_CONNECTED));
		Lcd_DigitBig(0, CH_MINUS);          /* "--" while no slot is edited      */
		Lcd_DigitBig(1, CH_MINUS);
		Lcd_Weekday(clk_blink ? 0 : (uint8_t)(sched_day + 1));
		Lcd_Flush();
		return;
	}
	Lcd_ClearBuf();                     /* buffer only: one Flush per frame     */
	Lcd_SymSet(SYM_HOME, 1);
	Lcd_SymSet(SYM_THERMO, 0);
	Lcd_SymSet(SYM_SET, 1);
	Lcd_SymSet(SYM_NET, (uint8_t)(Link_NetStatus() == LNK_NET_CONNECTED));
	Lcd_Weekday((uint8_t)(sched_day + 1));           /* current day (Mon=1)   */
	Lcd_SymSet((uint8_t)(SYM_SP1 + sched_slot), 1);  /* current slot SP1..SP6 */
	Lcd_Clock(sched_h, sched_m, 1, 1);          /* ':' steady            */
	Lcd_DigitIdx(4, (uint8_t)(sched_h / 10));      /* leading zeros visible */
	Lcd_DigitIdx(6, (uint8_t)(sched_m / 10));
	/* "--" for a time field the user has not set: an unused slot must not    */
	/* pretend to hold 00:00. A set field keeps its digits, so "hours set,    */
	/* minutes not" reads 12:-- and the minutes keep blinking as dashes       */
	/* through the Lcd_Clock_Blank pass below. The ':' is a separate symbol, */
	/* so the dashes never touch it.                                         */
	if(!sched_h_set) {
		Lcd_CharIdx(4, CH_MINUS);
		Lcd_CharIdx(5, CH_MINUS);
	}
	if(!sched_m_set) {
		Lcd_CharIdx(6, CH_MINUS);
		Lcd_CharIdx(7, CH_MINUS);
	}
	Lcd_Temp(sched_temp);                       /* temperature in its digits + flush */
	if(clk_blink) {
		if(sched_field == SCHED_FLD_HOUR)      Lcd_Clock_Blank(0);
		else if(sched_field == SCHED_FLD_MIN)  Lcd_Clock_Blank(1);
		else                                   Lcd_Temp_Blank();
	}
	Lcd_Flush();
}

void Sched_SendPending(void) {
	uint8_t day;

	if(Link_PeerAlive() && !Ota_IsPending()) {
		for(day = 0; day < 7; day++) {
			if((sched_send_mask & (uint8_t)(1U << day)) &&
			   Link_SendSchedule(day))
				sched_send_mask &= (uint8_t)~(1U << day);
		}
	}
}

void Sched_Set_Enter(void) {
	sched_set = SCHED_SET_ON;
	sched_hub = 1;                      /* start on the day-select hub */
	sched_day = 0;                      /* always start on Monday      */
	sched_slot = 0;
	sched_field = SCHED_FLD_HOUR;
	sched_dirty = 0;                    /* nothing pending yet                 */
	/* sched_send_mask is NOT touched: it tracks days persisted but not yet    */
	/* delivered to the peer, and that lifetime ends with DELIVERY (the        */
	/* main-loop drain), never with an editor session.                         */
	sched_changed = 0;                  /* nothing edited yet                  */
	clk_blink = 0;
	clk_blink_tick = BTN_Tick10ms();
	mode_idle_tick = BTN_Tick10ms();    /* arm the 20 s idle exit    */
	Sched_Set_Draw();
}

/* Advance: hours -> minutes -> temperature -> next slot; after slot 5 save the */
/* finished day and move to the next one. After Sunday, leave the mode (saved). */
void Sched_Set_Next(void) {
	if(sched_field < SCHED_FLD_TEMP) {
		sched_field++;
		Sched_Set_Draw();
		return;
	}
	/* temperature done: commit the slot and advance */
	Sched_Set_Store();
	if(sched_slot < (LNK_SCHED_N - 1)) {
		sched_slot++;
		sched_field = SCHED_FLD_HOUR;
		Sched_Set_Load();
		Sched_Set_Draw();
		return;
	}
	/* last slot of the day: save the finished day and return to the day-      */
	/* select hub with the NEXT day preselected (UP/DOWN then jump anywhere).  */
	/* Normalize the day BEFORE it leaves the editor: ascending by time with   */
	/* empties last is the canonical form for the slot icons, flash and the    */
	/* ZT3L/z2m copy. A re-ordered day must be persisted and reported even     */
	/* when this session edited nothing (sched_changed = 0) - hence the sorted */
	/* flag joining the persist/send condition. Covers the "Next to the end    */
	/* of Sunday" path too: this block runs before Sched_Set_Exit().           */
	{
		uint8_t sorted = Sched_DaySort(Sched_DayRow(sched_day));

		if(sorted) sched_send_mask |= (uint8_t)(1U << sched_day);
		if(sched_changed || sorted) {
			if(Settings_Persist()) Sched_SendPending();
			else sched_send_mask = 0;
		}
	}
	if(sched_day < 6) {
		sched_day++;
		sched_slot = 0;
		sched_field = SCHED_FLD_HOUR;
		sched_hub = 1;
		Sched_Set_Draw();
		return;
	}
	Sched_Set_Exit();        /* whole week done */
}

void Sched_Set_Exit(void) {
	sched_set = SCHED_SET_OFF;
	Lcd_Clear();                        /* clear the SP slot / weekday icons */
	Thermo_Apply();
}

/* The network replaced a whole day. The link handler must NOT close the setup */
/* itself: h_sched runs from Uart1_Poll (Link_OnFrame -> dispatch -> h_sched), */
/* and Clock_Set_Exit/Thermo_Apply on top of that chain overflowed the 8051    */
/* stack - observed as a reboot while the clock-set day was blinking. The      */
/* handler only records which days actually changed; Sched_NetPreemptPoll()    */
/* performs the close from the main loop, at key-handler depth.                */
static uint8_t xdata sched_net_mask;    /* network-written days, close pending */

void Sched_NetPreempt(uint8_t day) {
	sched_net_mask |= (uint8_t)(1U << day);
}

/* Deferred close of the clock/schedule setup after a network day write (see    */
/* Sched_NetPreempt). A write that really changed the stored day abandons the  */
/* WHOLE clock/schedule setup (owner rule): the pending clock edit is          */
/* discarded (only the network data is kept), the day-select hub closes (there */
/* is nothing to protect there), and a same-day editor closes WITHOUT Store -  */
/* its slot registers and sched_slot cursor no longer describe the stored      */
/* image (the array was overwritten and possibly re-ordered), so a late Store  */
/* would write stale registers over the freshly applied day. A different day's */
/* editor is left untouched. Local edits of the preempted context are          */
/* intentionally dropped - the network value wins (and it is already in flash, */
/* saved by h_sched); days edited earlier in the session were persisted when   */
/* they were closed.                                                           */
void Sched_NetPreemptPoll(void) {
	uint8_t mask = sched_net_mask;

	if(!mask) {
		return;
	}
	sched_net_mask = 0;
	if(clk_set != CLK_SET_OFF) {
		Clock_Set_Exit(0);              /* drop the pending clock edit        */
		return;
	}
	if(sched_set == SCHED_SET_OFF) {
		return;                         /* no schedule editor open            */
	}
	if(sched_hub) {
		sched_changed = 0;              /* network wins; the hub owns no slot */
		Sched_Set_Exit();               /* registers, so plain close          */
		return;
	}
	if(mask & (uint8_t)(1U << sched_day)) {
		sched_changed = 0;              /* the day now comes from the network */
		Sched_Set_Exit();               /* sched_set=OFF, icons clear, reapply */
	}
}

/* A schedule entry counts as used only if it is sane: not the explicit empty   */
/* marker, not the all-zero default, transTime <= 24h, temperature within the   */
/* absolute setpoint limits. Anything else is ignored (guards against a bad     */
/* host write / stale flash).                                                   */
uint8_t Sched_EntryValid(const schedule_t xdata *e) {
	uint16_t t = e->minute;
	int16_t  v = e->temperature;

	if(t == LNK_SCHED_TIME_EMPTY)           return 0;
	if(t == 0 && v == 0)                    return 0;
	if(t > LNK_SCHED_DAY_MAX_MIN)           return 0;
	if(v < ABS_MIN_HEATSETPOINT_LIMIT_DEF)  return 0;
	if(v > ABS_MAX_HEATSETPOINT_LIMIT_DEF)  return 0;
	return 1;
}

/* The schedule transition in force RIGHT NOW - the single source for both the  */
/* active setpoint (control) and the lit slot house (display), so the two can   */
/* never disagree. Weekly-curve rule (matches factory thermostats: a period     */
/* holds until the next scheduled transition, the curve has no holes):          */
/*   - today's last valid transition with minute <= now (greatest minute wins,  */
/*     storage order is irrelevant);                                           */
/*   - none yet (early morning) or today empty -> walk back up to 7 days and   */
/*     take the LAST transition of the most recent day that has one. All of a  */
/*     past day is in the past, so its greatest minute IS the most recent one;  */
/*     d=7 lands on today's row again, which then reads as last week's         */
/*     occurrence - also in the past, correct for a weekly-repeating program;   */
/*   - the whole week empty -> returns 0, the caller falls back to the manual   */
/*     setpoint (schedule never configured - safety net, not a hidden          */
/*     override of a programmed night).                                        */
/* Fills the day index (0..6, Mon=0) and the slot index (0..LNK_SCHED_N-1).    */
uint8_t Sched_FindActive(uint8_t xdata *day_out, uint8_t xdata *idx_out) {
	XDATA_TMP(uint8_t, h);
	XDATA_TMP(uint8_t, m);
	XDATA_TMP(uint8_t, wd);
	const schedule_t xdata *row;
	uint16_t now;
	uint16_t best_min;
	uint8_t day0;
	uint8_t d;
	uint8_t i;
	int8_t best;

	RTC_ReadTime(&h, &m, 0, &wd);
	day0 = (wd >= 1 && wd <= 7) ? (uint8_t)(wd - 1) : 6;
	now = (uint16_t)h * 60 + m;

	/* today: last transition at or before the clock */
	row = Sched_DayRow(day0);
	best = -1;
	best_min = 0;
	for(i = 0; i < LNK_SCHED_N; i++) {
		if(!Sched_EntryValid(&row[i])) continue;
		if(row[i].minute > now) continue;
		if(best < 0 || row[i].minute >= best_min) {
			best_min = row[i].minute;
			best = (int8_t)i;
		}
	}
	if(best >= 0) {
		*day_out = day0;
		*idx_out = (uint8_t)best;
		return 1;
	}

	/* walk back up to 7 days: last transition of the day (all in the past)   */
	for(d = 1; d <= 7; d++) {
		uint8_t prev = (day0 >= d) ? (uint8_t)(day0 - d)
		                           : (uint8_t)(day0 + 7 - d);

		row = Sched_DayRow(prev);
		best = -1;
		best_min = 0;
		for(i = 0; i < LNK_SCHED_N; i++) {
			if(!Sched_EntryValid(&row[i])) continue;
			if(best < 0 || row[i].minute >= best_min) {
				best_min = row[i].minute;
				best = (int8_t)i;
			}
		}
		if(best >= 0) {
			*day_out = prev;
			*idx_out = (uint8_t)best;
			return 1;
		}
	}
	return 0;
}
/********************************************************************************/
/* Sort one weekly day for display and storage: ascending by transition time,  */
/* unused slots (0xFFFF = larger than any valid minute) end up last. Insertion */
/* sort - six elements need no bookkeeping, and it is stable, so equal times   */
/* keep their storage order. Returns 1 when the order actually changed: the    */
/* caller must then persist the day and report it to ZT3L - the peer copy and  */
/* the z2m view would otherwise keep the old slot positions.                   */
uint8_t Sched_DaySort(schedule_t xdata *day) {
	schedule_t xdata *p;
	schedule_t xdata *q;
	schedule_t tmp;
	uint8_t moved = 0;

	/* Pointer walk instead of day[i]: the indexed form pays an i*4 multiply on
	   every access, the 8051 has no cheap multiply. */
	for(p = day + 1; p < day + LNK_SCHED_N; p++) {
		tmp = *p;
		q = p;
		while(q > day && (q - 1)->minute > tmp.minute) {
			*q = *(q - 1);
			q--;
		}
		if(q != p) moved = 1;
		*q = tmp;
	}
	return moved;
}

/* Setpoint that applies NOW:
   - schedule bit (PROG_MODE_SCHEDULE): whatever Sched_FindActive resolves
     (today's last passed transition, else the last transition of the most
     recent programmed day - see the weekly-curve rule above);
   - manual (schedule bit clear), or the whole week empty: occupiedHeatingSetpoint.
   - eco bit (PROG_MODE_ECO): a fixed control-only offset is subtracted before
     the clamp below, so Eco never rewrites the stored values.
   Every path then passes the same use-time clamp into [min..max]: the stored
   values keep their ABS-valid image (data != policy), only CONTROL is bounded.
   This also restores the safety-cut invariant: with SP_used <= max the normal
   OFF point (SP_used + deadBand) always stays below the trip
   (max + ABS_MAX_DEADBAND + 1 degC) by at least the trip margin.
   The resolved slot is published 1-based into sched_slot_now (0 = none) for
   the display: same resolve, so the lit house is always the slot feeding the
   relay.                                                          */
int16_t Sched_ActiveSetpoint(void) {
	/* day/idx written through pointers: XDATA_TMP mandatory (see screen.c     */
	/* Sched_SlotApply - plain stack automatics gave garbage and an OOB day).  */
	XDATA_TMP(uint8_t, day);
	XDATA_TMP(uint8_t, idx);
	const schedule_t xdata *row;
	int16_t  t = settings.occupiedHeatingSetpoint;

	sched_slot_now = 0;             /* 0 = no transition owns "now" yet      */
	if(settings.progMode & PROG_MODE_SCHEDULE) {
		if(Sched_FindActive(&day, &idx)) {
			row = Sched_DayRow(day);
			t = row[idx].temperature;
			sched_slot_now = (uint8_t)(idx + 1);   /* 1-based, feeds the display */
		}
	}
	/* Economy (ZCL POM bit 2): fixed offset on CONTROL only. Applied BEFORE the  */
	/* use-time clamp so the result stays inside [min..max] (Eco never heats      */
	/* below the min limit) and after both mode paths, so it works in manual AND  */
	/* in schedule mode. The stored setpoint/slot keeps its original value.       */
	if(settings.progMode & PROG_MODE_ECO) {
		t -= ECO_SETPOINT_OFFSET_C100;
	}
	/* Use-time policy (CA-2): the active setpoint is clamped into [min..max]   */
	/* for CONTROL only - the stored manual value / schedule slot keeps the     */
	/* ABS-valid image it was saved with, so moving the limits changes the      */
	/* behaviour immediately and never rewrites the data. Applies to MANUAL     */
	/* too: a setpoint outside the limits (menu item 6 or two in-order hub      */
	/* writes) otherwise reaches the relay raw and drags the safety cut-off     */
	/* below the normal OFF point.                                              */
	if(t < settings.minHeatSetpointLimit) {
		t = settings.minHeatSetpointLimit;
	}
	else if(t > settings.maxHeatSetpointLimit) {
		t = settings.maxHeatSetpointLimit;
	}
	return t;
}

/* Active setpoint used for control/display: MANUAL -> occupiedHeatingSetpoint;   */
/* SCHEDULE -> the running weekly-schedule transition (see Sched_ActiveSetpoint). */
/* xdata initialiser dropped: xdata_clear() zeroes it, the 1 s tick recomputes.   */
int16_t xdata target_setpoint /* = OCCUPIED_HEATSETPOINT_DEF */;

/* 1-based index of the transition Sched_FindActive just resolved (0 = none).   */
/* 1-based so xdata_clear() reads as "none". Published by Sched_ActiveSetpoint  */
/* from the resolver result (single walk - the display draws from this cache).  */
uint8_t xdata sched_slot_now;
