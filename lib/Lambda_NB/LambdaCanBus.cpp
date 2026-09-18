#include "LambdaCanBus.h"
#include "driver/twai.h"

namespace {
    // Umbral de error-passive segun el estandar CAN (ISO 11898-1): un
    // controlador entra en error-passive cuando su contador de errores de
    // transmision llega a 128 (bus-off es en 256). Por debajo de 128 el
    // contador puede subir y bajar sin que sea un problema real de bus.
    constexpr uint32_t TWAI_ERROR_PASSIVE_THRESHOLD = 128;
    // Si tx_err lleva atascado (sin bajar) este tiempo en error-passive, se
    // fuerza un reinicio del driver en vez de esperar la recuperacion natural.
    constexpr uint32_t STUCK_RECOVERY_TIMEOUT_MS = 5000;
}

LambdaCanBus::LambdaCanBus(int txPin, int rxPin, uint32_t lambdaCanId, uint32_t chtCanId, bool noAckMode)
    : _txPin(txPin), _rxPin(rxPin), _lambdaCanId(lambdaCanId), _chtCanId(chtCanId), _noAckMode(noAckMode)
{
    _mutex = xSemaphoreCreateMutex();
}

void LambdaCanBus::installAndStart()
{
    twai_mode_t mode = _noAckMode ? TWAI_MODE_NO_ACK : TWAI_MODE_NORMAL;
    twai_general_config_t g_config =
        TWAI_GENERAL_CONFIG_DEFAULT((gpio_num_t)_txPin, (gpio_num_t)_rxPin, mode);
    twai_timing_config_t t_config = TWAI_TIMING_CONFIG_500KBITS();
    twai_filter_config_t f_config = TWAI_FILTER_CONFIG_ACCEPT_ALL();

    if (twai_driver_install(&g_config, &t_config, &f_config) == ESP_OK)
    {
        Serial.println("[CAN] TWAI instalado");
    }
    if (twai_start() == ESP_OK)
    {
        Serial.println("[CAN] TWAI iniciado");
    }

    _stuckSinceMs           = 0;
    _lastTxErrForStuckCheck = 0;
}

void LambdaCanBus::reinitDriver()
{
    twai_stop();
    twai_driver_uninstall();
    installAndStart();
}

void LambdaCanBus::begin()
{
    installAndStart();
}

void LambdaCanBus::updateFrame(const LambdaCanFrame &frame)
{
    if (xSemaphoreTake(_mutex, pdMS_TO_TICKS(20)) == pdTRUE)
    {
        _sharedFrame = frame;
        xSemaphoreGive(_mutex);
    }
}

void LambdaCanBus::sendFrame(const LambdaCanFrame &frame)
{
    uint16_t mv = (uint16_t)(frame.voltage * 1000.0f);

    twai_message_t message = {};
    message.identifier = _lambdaCanId;
    message.flags = TWAI_MSG_FLAG_NONE;
    message.data_length_code = 6;
    message.data[0] = (uint8_t)(mv >> 8);
    message.data[1] = (uint8_t)(mv & 0xFF);
    message.data[2] = frame.mixtureState;
    message.data[3] = frame.heaterDuty;
    message.data[4] = frame.heaterState;
    message.data[5] = frame.sensorOk ? 1 : 0;

    if (twai_transmit(&message, pdMS_TO_TICKS(10)) != ESP_OK)
    {
        logTxErrorThrottled("[CAN] Error al enviar frame de lambda");
    }

    sendChtFrame(frame);
}

/**
 * sendFrame()/sendChtFrame() corren en la tarea CAN cada CAN_SEND_PERIOD_MS
 * (10 Hz). Sin throttle, un bus caido (BUS_OFF o sin receptor) imprimiria un
 * error en cada ciclo indefinidamente; logStatus() ya reporta el contador
 * tx_failed cada 1s, asi que basta con no repetir el texto mas seguido que eso.
 */
void LambdaCanBus::logTxErrorThrottled(const char *msg)
{
    uint32_t now = millis();
    if (now - _lastTxErrorLogMs >= 1000)
    {
        _lastTxErrorLogMs = now;
        Serial.println(msg);
    }
}

/**
 * Reproduce exactamente el formato de arduino/datalogger/src/main.cpp
 * (canSend()) en Telemetria, para que AimCanBus en el ESP32 principal la
 * reciba sin ningun cambio: RPM/Marcha/TPS en 0 (este nodo no los mide) y
 * CHT×10 en bytes 4-5.
 */
void LambdaCanBus::sendChtFrame(const LambdaCanFrame &frame)
{
    if (!frame.chtOk) return;

    int16_t chtRaw = (int16_t)(frame.cht * 10.0f);

    twai_message_t message = {};
    message.identifier = _chtCanId;
    message.flags = TWAI_MSG_FLAG_NONE;
    message.data_length_code = 6;
    message.data[0] = 0; // RPM bajo
    message.data[1] = 0; // RPM alto
    message.data[2] = 0; // Marcha
    message.data[3] = 0; // TPS
    message.data[4] = (uint8_t)(chtRaw & 0xFF);
    message.data[5] = (uint8_t)(chtRaw >> 8);

    if (twai_transmit(&message, pdMS_TO_TICKS(10)) != ESP_OK)
    {
        logTxErrorThrottled("[CAN] Error al enviar frame de CHT");
    }
}

void LambdaCanBus::logStatus()
{
    twai_status_info_t status;
    if (twai_get_status_info(&status) != ESP_OK) return;

    const char* stateStr =
        status.state == TWAI_STATE_STOPPED    ? "STOPPED" :
        status.state == TWAI_STATE_RUNNING    ? "RUNNING" :
        status.state == TWAI_STATE_BUS_OFF    ? "BUS_OFF" :
        status.state == TWAI_STATE_RECOVERING ? "RECOVERING" : "?";

    Serial.printf("[CAN] estado=%s tx_err=%lu rx_err=%lu bus_err=%lu arb_lost=%lu tx_failed=%lu\n",
                  stateStr, status.tx_error_counter, status.rx_error_counter,
                  status.bus_error_count, status.arb_lost_count, status.tx_failed_count);

    // ── Recuperacion automatica ──────────────────────────────────────────
    // El hardware TWAI no vuelve solo de BUS_OFF: hay que pedir la
    // recuperacion explicitamente (twai_initiate_recovery) y, cuando termina
    // (estado STOPPED), volver a arrancar (twai_start). Sin esto, si el nodo
    // llega a bus-off alguna vez (256 errores seguidos) se queda transmitiendo
    // en el vacio para siempre.
    if (status.state == TWAI_STATE_BUS_OFF)
    {
        Serial.println("[CAN] BUS_OFF -> iniciando recuperacion");
        twai_initiate_recovery();
        _stuckSinceMs = 0;
        return;
    }
    if (status.state == TWAI_STATE_STOPPED)
    {
        Serial.println("[CAN] Recuperacion de BUS_OFF completa -> reanudando");
        twai_start();
        _stuckSinceMs = 0;
        return;
    }

    // Fuera de bus-off: en error-passive (tx_err>=128) el contador se cura
    // solo con transmisiones exitosas, pero baja de a 1 por cada 8 que subio
    // (asimetria del contador CAN) — si el nodo principal tardo en arrancar,
    // la espera natural puede tomar mucho. Si no mejora en STUCK_RECOVERY_TIMEOUT_MS,
    // se fuerza un reinicio limpio del driver en vez de esperarlo.
    if (status.tx_error_counter >= TWAI_ERROR_PASSIVE_THRESHOLD)
    {
        uint32_t now = millis();
        if (status.tx_error_counter < _lastTxErrForStuckCheck || _stuckSinceMs == 0)
        {
            _stuckSinceMs = now;
        }
        else if (now - _stuckSinceMs >= STUCK_RECOVERY_TIMEOUT_MS)
        {
            Serial.println("[CAN] tx_err atascado en error-passive -> reinicio forzado del driver");
            reinitDriver();
            return;
        }
    }
    else
    {
        _stuckSinceMs = 0;
    }
    _lastTxErrForStuckCheck = status.tx_error_counter;
}

void LambdaCanBus::startTask(int core, uint32_t periodMs, UBaseType_t priority, uint32_t stackSize)
{
    _periodMs = periodMs;
    xTaskCreatePinnedToCore(taskEntry, "LambdaCanTask", stackSize, this, priority, nullptr, core);
}

void LambdaCanBus::taskEntry(void *param)
{
    static_cast<LambdaCanBus *>(param)->taskLoop();
}

void LambdaCanBus::taskLoop()
{
    constexpr uint32_t LOG_PERIOD_MS = 1000; // diagnostico de bus, no en cada envio
    uint32_t lastLogMs = 0;

    for (;;)
    {
        LambdaCanFrame frame;
        if (xSemaphoreTake(_mutex, pdMS_TO_TICKS(20)) == pdTRUE)
        {
            frame = _sharedFrame;
            xSemaphoreGive(_mutex);
        }
        sendFrame(frame);

        if (millis() - lastLogMs >= LOG_PERIOD_MS)
        {
            lastLogMs = millis();
            logStatus();
        }

        vTaskDelay(pdMS_TO_TICKS(_periodMs));
    }
}
