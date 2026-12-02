// power.h - экономия энергии и защита AMOLED от выгорания: затемнение, потом выключение экрана при бездействии.
// Касание выключенного экрана только будит его и дальше не передаётся (случайное нажатие в кармане ничего не запустит).
#pragma once
#include <stdbool.h>
#include "lvgl_inc.h"

void power_init(const char *data_root);                 // читает <root>/power.json, создаёт таймер и чёрную накладку
// Платформа задаёт, как менять яркость (ESP32: яркость AMOLED через BSP). На ПК не нужен: накладка и так чёрная.
void power_set_backend(void (*set_brightness_pct)(int pct));

// Полное выключение питания при бездействии (по умолчанию 600 с = 10 минут; 0 = никогда). Не срабатывает во время зарядки,
// долгих операций (power_keep_awake) и в режиме AOD. Включается кнопкой PWR.
int  power_get_poweroff_s(void);
void power_set_poweroff_s(int s);                       // применяет и сохраняет

void power_get_settings(int *dim_s, int *off_s, int *brightness_pct);   // dim_s/off_s: 0 = никогда
void power_set_settings(int dim_s, int off_s, int brightness_pct);      // применяет и сохраняет
void power_preview_brightness(int brightness_pct);                      // применяет без сохранения (ползунок)

bool power_dimmed(void);
bool power_screen_off(void);                            // true и в режиме AOD: интерфейс под накладкой не рисуется
bool power_screen_forced_off(void);                     // экран выключен кнопкой (а не по бездействию)
// Пробуждение подъёмом руки: платформа зовёт power_raise_wake() (из потока LVGL), когда заметила подъём.
// Будит только затемнённый или выключенный по бездействию экран, и только если опция включена.
bool power_raise_enabled(void);
void power_set_raise(bool on);                          // применяет и сохраняет
void power_raise_wake(void);
// Always-On Display: вместо выключения по бездействию экран остаётся почти чёрным с тусклым временем; блок времени
// сдвигается каждую минуту на несколько пикселей (защита AMOLED от выгорания). Касание, кнопка и подъём руки будят.
bool power_aod_enabled(void);
void power_set_aod(bool on);                            // применяет и сохраняет
void power_sleep_now(void);                             // выключить экран сразу (кнопка питания); разбудит касание или power_wake()
void power_wake(void);
// Не гасить и не затемнять экран, пока идёт долгая операция (приём/запись прошивки, музыки, скачивание). true сразу будит экран;
// кнопка питания по-прежнему выключает. Вызывать парой true/false из потока LVGL.
void power_keep_awake(bool on);                                  // включить экран и сбросить таймер бездействия

// Вызывается, когда экран включается после полного выключения (не после затемнения): циферблат показывается заново.
void power_set_wake_cb(void (*cb)(void));
