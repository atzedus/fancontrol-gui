/*
 * control.h — расчёт оборотов по температуре (чистая математика, без I/O).
 */
#ifndef FC_CONTROL_H
#define FC_CONTROL_H

#include <glib.h>

G_BEGIN_DECLS

/*
 * Доля хода вентилятора, от 0 до 1. Пока температура не выше ramp_temp —
 * «полка»: вентилятор держит минимум. Дальше — линейный разгон к максимуму.
 * Так у вентилятора есть запас на всём подъёме, а не только у самого предела.
 */
gdouble control_curve(gint temp_c, gint ramp_temp, gint max_temp);

/*
 * Целевая скорость вентилятора в об/мин.
 *
 *   base   = fan_min + (fan_max - fan_min) * control_curve(t, ramp, max)
 *   target = fan_min + (base - fan_min) * coef
 *
 * coef = 1.0 — расчётная скорость; 1.2 — превышение над минимумом на 20 %
 * больше (вентилятор крутится быстрее); 0.8 — медленнее.
 * Результат всегда лежит в [fan_min; fan_max].
 */
gint control_target_rpm(gint temp_c, gint ramp_temp, gint max_temp,
                        gint fan_min, gint fan_max, gdouble coef);

/*
 * Пересчитывать ли обороты по новому показанию temp_c, если в прошлый раз они
 * считались для act_temp. Повышение учитывается сразу — на нагрев отвечаем без
 * задержки. Понижение — только когда температура опустилась на 2 °C ниже
 * act_temp: колебания показаний на градус не заставляют вентиляторы то
 * разгоняться, то стихать.
 */
gboolean control_need_update(gint temp_c, gint act_temp);

/*
 * Следующие обороты к записи, когда цель — want, а сейчас записано current.
 * Прибавление происходит сразу, а снижение — постепенно: не быстрее, чем весь
 * ход вентилятора (от максимума до минимума) за 60 секунд, с учётом интервала
 * опроса. Так после окончания нагрузки вентиляторы стихают плавно и не
 * разгоняются снова от каждого всплеска температуры.
 *
 * current < fan_min означает, что обороты ещё не записывались: результат — want.
 */
gint control_approach(gint current, gint want, gint fan_min, gint fan_max, guint interval_s);

G_END_DECLS

#endif /* FC_CONTROL_H */
