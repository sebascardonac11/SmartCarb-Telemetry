# SmartCarb-Telemetry
ESP32-S3 based engine tuning telemetry system for real-time AFR (Lambda), EGT, CHT, and TPS monitoring. Designed for carburetor calibration and ice-cool engine diagnostics.


# CarbTune-ESP32

![PlatformIO](https://img.shields.io/badge/PlatformIO-Compatible-orange.svg)
![Framework](https://img.shields.io/badge/Framework-Arduino__ESP32--S3-green.svg)
![License](https://img.shields.io/badge/license-MIT-blue.svg)

Sistema de telemetría y diagnóstico de bajo costo basado en el **ESP32-S3** para la puesta a punto y carburación de motores de alto rendimiento. Este dispositivo permite monitorear y correlacionar en tiempo real la apertura del acelerador (TPS) con el estado estequiométrico de la mezcla (Sonda Lambda Narrowband) y las temperaturas críticas de escape (EGT) y culata (CHT).

---

## 📊 Variables Monitoreadas y Sensores

| Parámetro | Sensor | Rango / Tipo | Propósito en la Carburación |
| :--- | :--- | :--- | :--- |
| **Mezcla (AFR)** | Sonda Lambda Narrowband | 0V - 1V (Analógico) | Identificar de forma cualitativa si el motor va **Rico** (>0.5V) o **Pobre** (<0.5V). |
| **Acelerador (TPS)** | Potenciómetro original o adaptado | 0% - 100% (Analógico) | Determinar exactamente qué circuito del carburador está actuando (bajas, medias o altas). |
| **Escape (EGT)** | Termopar Tipo K + MAX31855 | Hasta 1000 °C (SPI) | Detectar temperaturas excesivas por mezcla pobre o problemas de avance de encendido. |
| **Culata (CHT)** | Termopar Tipo K o Sensor NTC | Hasta 300 °C | Monitorear el estrés térmico general del cilindro y evitar agarrotamientos. |

---

## 🛠️ Características Principales

* **Filtraje Analógico:** Implementación de sobremuestreo (Oversampling) y filtros de media móvil en el ESP32-S3 para estabilizar las lecturas analógicas del TPS y la sonda Lambda.
* **Correlación TPS-Lambda:** Mapeo lógico para identificar si las fluctuaciones de la mezcla ocurren al abrir gas a fondo (circuito de alta/chiclé principal) o en ralentí/progresión.
* **Alertas Visuales:** Salidas digitales configurables para LEDs de advertencia en caso de picos peligrosos de EGT o CHT.
* **Arquitectura No Bloqueante:** Diseñado sobre PlatformIO estructurando el código de manera limpia para mantener un muestreo rápido sin interferir con la comunicación o pantallas.

---

## 📁 Estructura del Proyecto

```text
├── platformio.ini
├── include/
│   └── Config.h              # Definición de pines (GPIO) y parámetros de comunicación
├── lib/
│   └── Lambda_NB/
│       ├── Ads1115Bus.h/.cpp          # Driver ADS1115 compartido (un solo begin() para ambos canales)
│       ├── AdsLambdaSensor.h/.cpp     # Lectura I2C de la sonda vía ADS1115 AIN3 (oversampling + media móvil)
│       ├── AdsChtSensor.h/.cpp        # Lectura de CHT vía NTC en ADS1115 AIN1 (oversampling + media móvil)
│       ├── LambdaHeaterControl.h/.cpp # Calentamiento de la sonda narrowband (protocolo Bosch)
│       └── LambdaCanBus.h/.cpp        # Envío de las tramas por TWAI (CAN), en su propio núcleo
└── src/
    └── main.cpp             # Inicialización de periféricos, loop de lectura y arranque de la tarea CAN
```

> `Max31855_EGT/` y `TPS_Calibrate/` (EGT y TPS) siguen siendo trabajo futuro — no forman parte de esta versión, centrada en la sonda lambda narrowband, su calentador, la CHT y el envío por CAN bus.

---

## 🔌 Pinout (ESP32-S3, v1.0)

| Función | Pin(es) | Notas |
| :--- | :--- | :--- |
| I2C SDA (ADS1115) | GPIO 6 | AIN3 = sonda lambda narrowband (filtro 1.2kΩ serie + 1µF a GND, sin pull-down — uno de 71k cargaba la sonda; pendiente ≥1MΩ; AIN0 dañado en el modulo actual); AIN1 = divisor NTC de culata (CHT) |
| I2C SCL (ADS1115) | GPIO 5 | |
| TWAI CAN TX | GPIO 21 | Transceptor WCMCU230, 500 kbit/s |
| TWAI CAN RX | GPIO 14 | |
| Control calentador (PWM → Gate MOSFET) | GPIO 7 | Resistencia de gate 100Ω, MOSFET conmuta el calentador de la sonda a GND |

Esta placa envía **dos** tramas CAN por ciclo:

**1) Sonda lambda + calentador** (ID `0x210`, propia de esta placa — no colisiona con `0x100`/`0x200` de `Telemetria`):

```
Byte 0-1 : Voltaje sonda × 1000   (uint16, big-endian, mV)
Byte 2   : Estado de mezcla       (uint8, 0=Rico 1=Estequiométrica 2=Pobre)
Byte 3   : Duty calentador        (uint8, 0-100 %)
Byte 4   : Estado calentador      (uint8, 0=OFF 1=Anticondensación 2=Rampa 3=Estable)
Byte 5   : Sensor OK              (uint8, 0/1)
```

**2) CHT** (ID `0x200`, **mismo formato que `arduino/datalogger`** en el repo `Telemetria` — así el ESP32 principal la recibe con `AimCanBus` sin ningún cambio):

```
Byte 0-1 : RPM     (0, este nodo no lo mide)
Byte 2   : Marcha  (0, este nodo no lo mide)
Byte 3   : TPS     (0, este nodo no lo mide)
Byte 4-5 : CHT × 10 (int16, little-endian)
```

### Arquitectura de tareas

- **`loop()` (núcleo 1, por defecto de Arduino):** lee el ADS1115 (sonda lambda + NTC de culata) y avanza la máquina de estados del calentador.
- **Tarea `LambdaCanTask` (núcleo 0):** toma el último dato (protegido por mutex) y transmite ambas tramas por TWAI cada `CAN_SEND_PERIOD_MS`, sin bloquear el muestreo de los sensores.

### Calentamiento de la sonda (Bosch LSF 4.2)

Sigue el criterio general de Bosch para calentadores de sondas lambda: una fase de protección anti-condensación a baja potencia, seguida de una rampa progresiva hasta la potencia de régimen, para evitar el choque térmico del elemento cerámico. Al no contar este hardware con sensado de corriente/resistencia del calentador, el control es en lazo abierto (por tiempo); una regulación en lazo cerrado por temperatura real requeriría instrumentar esa rama con un sensor de corriente. Ver comentarios en `lib/Lambda_NB/LambdaHeaterControl.h`.

### Medición de CHT vía ADS1115

El repo `Telemetria` **no** usa ADS1115 para CHT: el ESP32 principal la lee de un módulo NTC remoto por Modbus RS-485, y el ESP32 `datalogger` secundario usa un termopar MAX6675. Esta placa la mide con un NTC en un divisor resistivo conectado a `AIN1` del mismo ADS1115 y la publica en el formato CAN `0x200` ya existente para que sea una fuente compatible/alternativa al MAX6675. Ver `lib/Lambda_NB/AdsChtSensor.h`.

**Circuito del divisor** (constantes `NTC_*` en `include/Config.h`):

```
NTC_VCC (3.3V) ── NTC_PULLUP_OHM (10kΩ) ──┬── AIN1
                                           │
                                          NTC ── GND
```

Si el NTC y la resistencia de pull-up quedan invertidos (NTC hacia VCC, pull-up hacia GND), la lectura se invierte: la temperatura calculada **baja** al calentar el sensor en vez de subir. Si ves ese síntoma, revisa la polaridad del divisor antes de tocar las constantes de calibración.

**Calibración:** `NTC_PULLUP_OHM` y `NTC_VCC` son valores de hardware conocidos (resistencia real instalada y alimentación del divisor). `NTC_R25_OHM` y `NTC_BETA` describen el termistor y **sí** hay que calibrarlos con el sensor real:

* `NTC_R25_OHM` — resistencia del NTC a 25 °C. Se mide con un multímetro (NTC desconectado del circuito) a temperatura ambiente conocida. Valor actual (`41 000 Ω`) calibrado así — el genérico de fábrica (10 kΩ) no correspondía a este sensor y producía lecturas erróneas (ej. -4.6 °C con el motor a temperatura ambiente).
* `NTC_BETA` — sigue en el valor genérico (`3950`), sin calibrar. Define la pendiente de la curva (cómo cambia la temperatura calculada al alejarse de 25 °C). Para calibrarlo con precisión hace falta un segundo punto de temperatura conocida (ej. NTC en agua hirviendo con un termómetro de referencia) y resolver la ecuación Beta con ambos puntos. Con solo el R25 corregido, la lectura es confiable cerca de temperatura ambiente pero puede desviarse a temperaturas altas (culata caliente).

---

## 🧪 Bring-up y diagnóstico

Herramientas agregadas durante la puesta a punto del hardware (bring-up de I2C/CAN en banco y luego con el ESP32 principal como receptor real):

* **Escaneo I2C al arrancar** (`scanI2CBus()` en `main.cpp`): recorre el bus completo (0x01–0x7F) y reporta por Serial las direcciones que responden, para confirmar el cableado SDA/SCL y la dirección del ADS1115 (`0x48`) antes de intentar leer sensores.
* **Telemetría por Serial** (`printSensorInfo()`): imprime a 2 Hz voltaje/estado de la sonda lambda, temperatura y estado de la CHT, y estado/duty del calentador — útil para verificar lecturas sin depender del bus CAN.
* **Diagnóstico de bus CAN** (`LambdaCanBus::logStatus()`): cada 1 s imprime `twai_get_status_info()` (estado RUNNING/BUS_OFF/RECOVERING y contadores `tx_err`/`rx_err`/`bus_err`/`arb_lost`/`tx_failed`), para distinguir un problema de capa física (contadores subiendo) de uno de configuración/driver (estado `STOPPED`).
* **Flags de banco en `include/Config.h`**:
  * `CAN_BUS_ENABLED` — permite desactivar por completo la tarea CAN (se usó para aislar el bring-up del ADS1115 sin interferencia del bus).
  * `CAN_NO_ACK_MODE` — con `true`, el driver TWAI usa `TWAI_MODE_NO_ACK`, que transmite sin exigir ACK de un receptor y sirve para probar esta placa sola, en banco. Con `false` (modo actual) usa `TWAI_MODE_NORMAL`, que sí requiere un receptor real en el bus — necesario para que la prueba detecte de verdad un bus mal cableado en vez de "transmitir en el vacío".
* **Tareas de VSCode** (`.vscode/tasks.json`): *PlatformIO: Build*, *Upload*, *Build and Upload*, *Monitor* y *Clean*, invocando el `pio` del entorno virtual de PlatformIO directamente (no dependen de la extensión de VSCode instalada).

**Estado:** con `CAN_NO_ACK_MODE = false` (`TWAI_MODE_NORMAL`) se verificó comunicación real entre esta placa y el ESP32 principal (`Telemetria`) actuando como receptor — confirmado por `logStatus()` sin errores de ACK crecientes.
