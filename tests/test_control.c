/*
 * test_control.c — проверки кривой регулирования.
 * Компилируется и запускается из tests/run-tests.sh.
 */
#include "control.h"

#include <math.h>

static gint failures = 0;

#define CHECK(cond)                                                     \
    do {                                                                \
        if (!(cond)) {                                                  \
            g_printerr("  FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
            failures++;                                                 \
        }                                                               \
    } while (0)

/* 75 °C при диапазоне 60..85: k = 0.6, после «колена» (0.4) — (0.6 - 0.4) / 0.6 = 1/3 */
#define RPM_75(min, max, coef) ((gint)lround((min) + ((gdouble)((max) - (min)) / 3.0 * (coef))))

int main(void)
{
    /* Ниже минимума и выше максимума диапазона — пределы вентилятора. */
    CHECK(control_target_rpm(50, 70, 85, 1000, 4350, 1.0) == 1000);
    CHECK(control_target_rpm(60, 70, 85, 1000, 4350, 1.0) == 1000);
    CHECK(control_target_rpm(85, 70, 85, 1000, 4350, 1.0) == 4350);
    CHECK(control_target_rpm(100, 70, 85, 1000, 4350, 1.0) == 4350);

    /* Кривая: минимум до начала разгона (70 °C), дальше линейно к максимуму при 85 °C. */
    CHECK(control_curve(60, 70, 85) == 0.0);
    CHECK(control_curve(69, 70, 85) == 0.0);
    CHECK(control_curve(70, 70, 85) == 0.0);
    CHECK(fabs(control_curve(72, 70, 85) - 2.0 / 15.0) < 1e-9);
    CHECK(fabs(control_curve(75, 70, 85) - 5.0 / 15.0) < 1e-9);
    CHECK(fabs(control_curve(80, 70, 85) - 10.0 / 15.0) < 1e-9);
    CHECK(control_curve(85, 70, 85) == 1.0);
    /* Начало разгона задаётся пользователем — кривая следует за ним. */
    CHECK(control_curve(75, 75, 85) == 0.0);
    CHECK(fabs(control_curve(80, 75, 85) - 0.5) < 1e-9);
    CHECK(fabs(control_curve(80, 60, 85) - 0.8) < 1e-9);
    /* Наклон одинаков по всему подъёму: кубическая кривая в верхней части
     * диапазона давала за один градус втрое больше, чем в среднем. */
    gdouble low = control_target_rpm(71, 70, 85, 1000, 4350, 1.0) - control_target_rpm(70, 70, 85, 1000, 4350, 1.0);
    gdouble high = control_target_rpm(84, 70, 85, 1000, 4350, 1.0) - control_target_rpm(83, 70, 85, 1000, 4350, 1.0);
    CHECK(fabs(low - high) <= 1.0 && fabs(low - 3350.0 / 15.0) < 1.0); /* округление до целых */
    CHECK(control_target_rpm(75, 70, 85, 1000, 4350, 1.0) == RPM_75(1000, 4350, 1.0));

    /* Коэффициент масштабирует превышение над минимумом. */
    CHECK(control_target_rpm(75, 70, 85, 1000, 4350, 2.0) == RPM_75(1000, 4350, 2.0));
    CHECK(control_target_rpm(75, 70, 85, 1000, 4350, 0.5) == RPM_75(1000, 4350, 0.5));
    CHECK(control_target_rpm(75, 70, 85, 1000, 4350, 0.0) == 1000);

    /* Большие коэффициенты: вентилятор доходит до максимума раньше, но не
     * выше него; в начале разгона по-прежнему минимум. */
    CHECK(control_target_rpm(71, 70, 85, 1000, 4350, 5.0) == RPM_75(1000, 4350, 1.0));
    CHECK(control_target_rpm(75, 70, 85, 1000, 4350, 5.0) == 4350);
    CHECK(control_target_rpm(70, 70, 85, 1000, 4350, 20.0) == 1000); /* 20 — предел настройки */
    CHECK(control_target_rpm(71, 70, 85, 1000, 4350, 20.0) == 4350);

    /* Ниже минимума диапазона коэффициент ни на что не влияет. */
    CHECK(control_target_rpm(50, 70, 85, 1000, 4350, 2.0) == 1000);

    /* Обороты никогда не выходят за пределы вентилятора — при любых
     * температурах и коэффициентах (в том числе за границами настройки). */
    gboolean inside = TRUE;
    for (gint t = -20; t <= 150; t++)
        for (gdouble c = -1.0; c <= 5.0; c += 0.07) {
            gint rpm = control_target_rpm(t, 70, 85, 1100, 6300, c);
            if (rpm < 1100 || rpm > 6300)
                inside = FALSE;
        }
    CHECK(inside);

    /* Вырожденные входы не должны давать мусор. */
    CHECK(control_target_rpm(100, 70, 85, 4000, 1000, 1.0) == 4000); /* перепутаны min/max */
    CHECK(control_target_rpm(100, 70, 85, 1000, 4350, NAN) == 1000);
    CHECK(control_target_rpm(70, 70, 70, 1000, 4000, 1.0) == 4000); /* начало разгона = максимум */
    CHECK(control_target_rpm(60, 70, 70, 1000, 4000, 1.0) == 1000);
    CHECK(control_target_rpm(80, 90, 85, 1000, 4000, 1.0) == 1000); /* начало разгона выше максимума: минимум */

    /* Гистерезис по температуре. */
    CHECK(control_need_update(73, 72) == TRUE);    /* теплее — сразу */
    CHECK(control_need_update(80, 72) == TRUE);
    CHECK(control_need_update(72, 72) == FALSE);   /* то же показание */
    CHECK(control_need_update(71, 72) == FALSE);   /* на градус холоднее — держим обороты */
    CHECK(control_need_update(70, 72) == TRUE);    /* на два холоднее — снижаем */
    CHECK(control_need_update(60, 72) == TRUE);

    /* Колебания показаний на градус не меняют цель: пересчёт только на рост
     * и на падение сразу на два градуса. */
    {
        static const gint readings[] = { 72, 73, 72, 73, 72, 73, 73, 72, 74, 73, 72, 71, 71, 69 };
        gint act = readings[0], recomputes = 1; /* первое показание — всегда пересчёт */
        for (guint i = 1; i < G_N_ELEMENTS(readings); i++) {
            if (control_need_update(readings[i], act)) {
                act = readings[i];
                recomputes++;
            }
        }
        CHECK(recomputes == 5); /* 72, 73, 74, 72 (упало на два), 69 */
        CHECK(act == 69);
    }

    /* Прибавление — сразу, снижение — не быстрее полного хода за минуту. */
    CHECK(control_approach(2000, 2500, 1000, 4350, 2) == 2500);
    CHECK(control_approach(2000, 1500, 1000, 4350, 2) == 1889); /* 3350 * 2 / 60 = 111 */
    CHECK(control_approach(1889, 1500, 1000, 4350, 2) == 1778);
    CHECK(control_approach(1010, 1000, 1000, 4350, 2) == 1000); /* не ниже цели */
    CHECK(control_approach(-1, 1500, 1000, 4350, 2) == 1500);   /* ещё не писали — сразу цель */
    CHECK(control_approach(6000, 4000, 4000, 4350, 2) == 4000); /* вне пределов — сразу цель */
    {
        gint cur = 4350, ticks = 0;
        while (cur > 1000) {
            cur = control_approach(cur, 1000, 1000, 4350, 2);
            ticks++;
        }
        CHECK(ticks * 2 >= 58 && ticks * 2 <= 62); /* с максимума до минимума — минута */
    }
    /* Маленький ход и любой интервал: спуск не замирает. */
    CHECK(control_approach(1010, 1000, 1000, 1010, 1) == 1009);
    CHECK(control_approach(1010, 1000, 1000, 1010, 0) == 1009); /* интервал 0 считается как 1 */
    CHECK(control_approach(1005, 1000, 1010, 1000, 1) == 1004); /* min/max перепутаны */

    if (failures > 0) {
        g_printerr("test_control: не прошло проверок: %d\n", failures);
        return 1;
    }
    g_print("  ok   расчёт оборотов (границы, кривая, коэффициенты, гистерезис, плавный спуск)\n");
    return 0;
}
