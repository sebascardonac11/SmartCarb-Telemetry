#pragma once

#include <Arduino.h>

// ── I2C — ADS1115 compartido (sonda lambda + NTC de culata) ────────────────
constexpr int     I2C_SDA_PIN      = 17;
constexpr int     I2C_SCL_PIN      = 18; //17 18
constexpr uint8_t ADS1115_I2C_ADDR = 0x48; // ADDR a GND (direccion por defecto)

// Canales del ADS1115 (single-ended)
// AIN3: sonda lambda narrowband (filtro RC 1.2k serie + 1uF a GND, ~133 Hz).
// SIN pull-down: uno de 71k cargaba la sonda (resistencia interna alta) y
// aplastaba la señal. Pendiente: pull-down >= 1M para que desconectada lea 0 V
// (sin el, con la sonda desconectada la lectura flota). Movida desde AIN0, que
// quedo pegado a VDD en este modulo (lee 3.317 V fijo aun con A0 puenteado a GND).
constexpr uint8_t ADS1115_CH_LAMBDA = 3;
constexpr uint8_t ADS1115_CH_CHT    = 1; // AIN1: divisor NTC de culata

// NTC de culata (divisor: NTC_PULLUP_OHM a NTC_VCC, NTC a GND, nodo -> AIN1).
// R25 calibrado con el sensor real (medido con multimetro ~25 °C ambiente:
// 41 kOhm). Beta sigue siendo el generico 3950 — recalibrar con un segundo
// punto de temperatura conocido (ej. agua caliente) si se requiere precision.
constexpr float NTC_VCC         = 3.3f;
constexpr float NTC_PULLUP_OHM  = 10000.0f;
constexpr float NTC_R25_OHM     = 41000.0f; // resistencia nominal a 25 °C (medida)
constexpr float NTC_BETA        = 3950.0f;  // coeficiente Beta (25/85 °C) — sin calibrar

// ── TWAI / CAN bus ──────────────────────────────────────────────────────────
constexpr bool CAN_BUS_ENABLED = true;
// false: TWAI_MODE_NORMAL — el ESP32 principal (Telemetria) actua como
// receptor real en el bus y hace ACK de cada trama. Volver a true solo si se
// vuelve a probar esta placa sola, sin el otro nodo conectado.
constexpr bool CAN_NO_ACK_MODE = false;
constexpr int      TWAI_TX_PIN        = 21;
constexpr int      TWAI_RX_PIN        = 14;
// ID propio para este nodo (sonda lambda narrowband + calentador). No colisiona
// con los IDs ya usados en el repo Telemetria: 0x100 (CHT hacia AIM) y 0x200
// (RPM/marcha/TPS/CHT, recibido por AimCanBus en el ESP32 principal).
constexpr uint32_t CAN_LAMBDA_MSG_ID  = 0x210;
// Frame de CHT en el MISMO formato que ya usa arduino/datalogger en Telemetria
// (RPM=0, Marcha=0, TPS=0, CHT×10 en bytes 4-5) para que AimCanBus lo reciba
// sin cambios, con esta placa como fuente de CHT via ADS1115+NTC.
constexpr uint32_t CAN_CHT_MSG_ID     = 0x200;
constexpr uint32_t CAN_SEND_PERIOD_MS = 100; // 10 Hz

// ── Control del calentador de la sonda lambda narrowband (Bosch LSF 4.2) ───
// PWM via analogWrite() (abstrae LEDC internamente, resolucion 8 bits fija).
constexpr int LAMBDA_HEATER_PWM_PIN = 7;

// ── Nucleos FreeRTOS ─────────────────────────────────────────────────────────
// loop() de Arduino corre por defecto en el nucleo 1 (lectura de sensores /
// maquina de estados del calentador). El envio por CAN corre en su propia
// tarea, fijada al nucleo 0, para no bloquear el muestreo de la sonda.
constexpr int CAN_TASK_CORE = 0;
