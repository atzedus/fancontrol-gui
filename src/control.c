#include "control.h"

#include <math.h>

#define FALL_DELTA    2   /* на сколько градусов должно стать холоднее */
#define FALL_SECONDS  60  /* минимум времени на спуск с максимума до минимума */

gdouble control_curve(gint temp_c, gint ramp_temp, gint max_temp)
{
    if (max_temp <= ramp_temp) /* разгон вырожден: либо минимум, либо максимум */
        return temp_c >= max_temp ? 1.0 : 0.0;
    if (temp_c <= ramp_temp)
        return 0.0;
    if (temp_c >= max_temp)
        return 1.0;
    return (gdouble)(temp_c - ramp_temp) / (gdouble)(max_temp - ramp_temp);
}

gint control_target_rpm(gint temp_c, gint ramp_temp, gint max_temp,
                        gint fan_min, gint fan_max, gdouble coef)
{
    if (fan_max < fan_min) {
        gint t = fan_min;
        fan_min = fan_max;
        fan_max = t;
    }

    gdouble base = fan_min + (gdouble)(fan_max - fan_min) * control_curve(temp_c, ramp_temp, max_temp);
    gdouble target = fan_min + (base - fan_min) * coef;

    if (isnan(target))
        target = fan_min;
    if (target < fan_min)
        target = fan_min;
    if (target > fan_max)
        target = fan_max;

    gint rpm = (gint)lround(target);
    if (rpm < fan_min)
        rpm = fan_min;
    if (rpm > fan_max)
        rpm = fan_max;
    return rpm;
}

gboolean control_need_update(gint temp_c, gint act_temp)
{
    return temp_c > act_temp || temp_c <= act_temp - FALL_DELTA;
}

gint control_approach(gint current, gint want, gint fan_min, gint fan_max, guint interval_s)
{
    if (interval_s < 1)
        interval_s = 1;
    if (fan_max < fan_min) {
        gint t = fan_min;
        fan_min = fan_max;
        fan_max = t;
    }
    if (current < fan_min || current > fan_max || want >= current)
        return want;

    gint step = (gint)((gdouble)(fan_max - fan_min) * interval_s / FALL_SECONDS);
    if (step < 1)
        step = 1;
    gint next = current - step;
    return next > want ? next : want;
}
