#include "include/stdint.h"
#include "include/led_format.h"

void Led_FormatC100(int16_t value_c100, led_value_parts_t xdata *parts) {
	uint16_t av;
	uint16_t q100;
	uint8_t q10;

	if(value_c100 < 0) {
		parts->negative = 1;
		av = (uint16_t)(0u - (uint16_t)value_c100);
	}
	else {
		parts->negative = 0;
		av = (uint16_t)value_c100;
	}
	q100 = 0;
	while(av >= 100) {
		av -= 100;
		q100++;
	}
	parts->hundred = (uint8_t)(q100 >= 100);
	if(q100 >= 300) q100 -= 300;
	else if(q100 >= 200) q100 -= 200;
	else if(q100 >= 100) q100 -= 100;
	q10 = 0;
	while(q100 >= 10) {
		q100 -= 10;
		q10++;
	}
	parts->tens = q10;
	parts->units = (uint8_t)q100;
	parts->half = (uint8_t)(av >= 50);
	/* The two big digits plus the sign cannot show every value: report the     */
	/* out-of-range ones so the caller prints Lo/UP instead of another number.  */
	if(value_c100 > LED_RANGE_MAX_C100)      parts->range = LED_RANGE_UP;
	else if(value_c100 < LED_RANGE_MIN_C100) parts->range = LED_RANGE_LO;
	else                                     parts->range = LED_RANGE_IN;
}

int16_t Led_SnapStep(int16_t v, uint8_t up, int16_t grid) {
	uint16_t av;
	uint16_t r;

	/* Step to the next grid point, computed from the remainder only: no
	   multiply and no signed division (a signed 16-bit divide would pull in
	   the ~180 byte signed helper for this single call site).
	   r = |v| % grid, so the step is either r or grid - r:
	     up,   on grid -> +grid;  v>0 -> +(grid - r);  v<0 -> +r
	     down, on grid -> -grid;  v>0 -> -r;            v<0 -> -(grid - r) */
	av = (v < 0) ? (uint16_t)(0u - (uint16_t)v) : (uint16_t)v;
	r = (uint16_t)(av % (uint16_t)grid);

	if(up) {
		if(r == 0)            return grid;
		else if(v > 0)        return (int16_t)(grid - r);
		else                  return (int16_t)r;
	}
	if(r == 0)                return (int16_t)(0 - grid);
	else if(v > 0)            return (int16_t)(0u - (uint16_t)r);
	else                      return (int16_t)((int16_t)r - grid);
}
