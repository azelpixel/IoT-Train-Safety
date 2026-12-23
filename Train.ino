#include <WiFi.h>
#include <HTTPClient.h>
#include <ArduinoJson.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"

// =========== PIN SENSOR IR ===========
#define IR_L1 34
#define IR_L2 35
#define IR_R1 18
#define IR_R2 19

// =========== PIN INDIKATOR & BUZZER ===========
#define LED_HIJAU_1     17  // Hijau sisi kiri
#define LED_HIJAU_2     25  // Hijau sisi kanan
#define LED_MERAH_KIRI  16  // Menyala statis saat IR kanan (18 & 19) aktif
#define LED_MERAH_KANAN 33  // Menyala statis saat IR kiri (34 & 35) aktif
#define BUZZER          27

const bool IR_ACTIVE_LOW = true;
const bool ACTIVE_LOW_OUTPUT = false;

// =========== WIFI & API ===========
const char *ssid = "EZVIZ";
const char *password = "EZVIZKAI";
const char *endpoint = "http://10.31.79.5/raiload/api_data.php";

const uint8_t ALL_PINS[4] = {IR_L1, IR_L2, IR_R1, IR_R2};

const uint32_t PIN_HOLD_MS     = 80;
const uint32_t MIN_TOGETHER_MS = 60;
const uint32_t PAIR_HOLD_MS    = 350;
const uint32_t BLINK_MS        = 150;

struct PinDebounce {
  uint8_t pin;
  uint32_t holdUntilMs;
};

struct SidePairConfig {
  PinDebounce pinA;
  PinDebounce pinB;
  uint32_t pairStartMs;
  uint32_t pairHoldUntilMs;
};

SidePairConfig leftSide  = {{IR_L1, 0}, {IR_L2, 0}, 0, 0};
SidePairConfig rightSide = {{IR_R1, 0}, {IR_R2, 0}, 0, 0};

SemaphoreHandle_t stateMutex;
int jumlah_kereta = 0;
String arah_kereta = "TIDAK_ADA";
String status_jalur = "Jalur Aman";
bool potensi_tabrakan = false;

bool ledMerahKiriStatis  = false;
bool ledMerahKananStatis = false;
bool ledHijauKiriNyala    = true;
bool ledHijauKananNyala   = true;
bool modeDinamisSemua    = false;

bool ir_state[4] = {false, false, false, false};
String last_sensor_events = "";

inline void writeOutput(uint8_t pin, bool on) {
  if (ACTIVE_LOW_OUTPUT) {
    digitalWrite(pin, on ? LOW : HIGH);
  } else {
    digitalWrite(pin, on ? HIGH : LOW);
  }
}

inline void setGreenLeds(bool kiriOn, bool kananOn) {
  writeOutput(LED_HIJAU_1, kiriOn);
  writeOutput(LED_HIJAU_2, kananOn);
}

inline bool readDebouncedIR(PinDebounce &p, uint32_t now) {
  int val = digitalRead(p.pin);
  bool rawActive = IR_ACTIVE_LOW ? (val == LOW) : (val == HIGH);
  if (rawActive) {
    p.holdUntilMs = now + PIN_HOLD_MS;
    return true;
  }
  return (now < p.holdUntilMs);
}

bool evaluateSidePair(SidePairConfig &side, bool &actA, bool &actB, uint32_t now) {
  actA = readDebouncedIR(side.pinA, now);
  actB = readDebouncedIR(side.pinB, now);

  if (actA && actB) {
    if (side.pairStartMs == 0) {
      side.pairStartMs = now;
    }
    if (now - side.pairStartMs >= MIN_TOGETHER_MS) {
      side.pairHoldUntilMs = now + PAIR_HOLD_MS;
      return true;
    }
  } else {
    side.pairStartMs = 0;
  }

  return (now < side.pairHoldUntilMs);
}

void SensorTask(void *pvParameters) {
  uint32_t lastLogMs = 0;
  int prevPairL      = -1;
  int prevPairR      = -1;

  for (;;) {
    uint32_t nowMs = millis();
    bool act34 = false, act35 = false;
    bool act18 = false, act19 = false;

    bool leftPairReady  = evaluateSidePair(leftSide, act34, act35, nowMs);
    bool rightPairReady = evaluateSidePair(rightSide, act18, act19, nowMs);
    bool allFourReady   = (leftPairReady && rightPairReady);

    int count = 0;
    String arah = "TIDAK_ADA";
    String status = "Jalur Aman";
    bool tabrakan = false;

    bool merahKiri  = false;
    bool merahKanan = false;
    bool hijauKiri  = true;
    bool hijauKanan = true;
    bool dinamis    = false;

    if (allFourReady) {
      count = 2;
      arah = "KIRI_DAN_KANAN";
      tabrakan = true;
      status = "BAHAYA! 4 IR AKTIF (EVENT 2)";
      hijauKiri = false;
      hijauKanan = false;
      merahKiri = false;
      merahKanan = false;
      dinamis = true;
    } else if (leftPairReady) {
      count = 1;
      arah = "KIRI";
      tabrakan = false;
      status = "Event 1 - IR 34 & 35 Aktif Bersamaan";
      hijauKiri = true;
      hijauKanan = false;
      merahKiri = false;
      merahKanan = true;
      dinamis = false;
    } else if (rightPairReady) {
      count = 1;
      arah = "KANAN";
      tabrakan = false;
      status = "Event 1 - IR 18 & 19 Aktif Bersamaan";
      hijauKiri = false;
      hijauKanan = true;
      merahKiri = true;
      merahKanan = false;
      dinamis = false;
    } else {
      count = 0;
      arah = "TIDAK_ADA";
      status = "Jalur Aman";
      tabrakan = false;
      hijauKiri = true;
      hijauKanan = true;
      merahKiri = false;
      merahKanan = false;
      dinamis = false;
    }

    bool currPins[4] = {act34, act35, act18, act19};

    if (xSemaphoreTake(stateMutex, pdMS_TO_TICKS(10)) == pdTRUE) {
      for (int i = 0; i < 4; i++) {
        if (currPins[i] && !ir_state[i]) {
          last_sensor_events += "GPIO" + String(ALL_PINS[i]) + "@" + String(nowMs) + "ms;";
        }
        ir_state[i] = currPins[i];
      }

      jumlah_kereta = count;
      arah_kereta = arah;
      status_jalur = status;
      potensi_tabrakan = tabrakan;

      ledHijauKiriNyala = hijauKiri;
      ledHijauKananNyala = hijauKanan;
      ledMerahKiriStatis = merahKiri;
      ledMerahKananStatis = merahKanan;
      modeDinamisSemua = dinamis;
      xSemaphoreGive(stateMutex);
    }

    int curPairL = leftPairReady ? 1 : 0;
    int curPairR = rightPairReady ? 1 : 0;

    if (curPairL != prevPairL || curPairR != prevPairR || (nowMs - lastLogMs >= 500)) {
      prevPairL = curPairL;
      prevPairR = curPairR;
      lastLogMs = nowMs;
      Serial.printf("[IR] act(34,35,18,19)=(%d,%d,%d,%d) | PairL:%d PairR:%d All4:%d | GK:%d GR:%d RK:%d RR:%d\n",
                    act34, act35, act18, act19,
                    curPairL, curPairR, allFourReady ? 1 : 0,
                    hijauKiri ? 1 : 0, hijauKanan ? 1 : 0,
                    merahKiri ? 1 : 0, merahKanan ? 1 : 0);
    }

    vTaskDelay(pdMS_TO_TICKS(5));
  }
}

void LogicTask(void *pvParameters) {
  bool blinkState = false;
  uint32_t lastBlinkMs = 0;

  for (;;) {
    bool hijauKiri = true;
    bool hijauKanan = true;
    bool merahKiri = false;
    bool merahKanan = false;
    bool dinamis = false;

    if (xSemaphoreTake(stateMutex, pdMS_TO_TICKS(10)) == pdTRUE) {
      hijauKiri = ledHijauKiriNyala;
      hijauKanan = ledHijauKananNyala;
      merahKiri = ledMerahKiriStatis;
      merahKanan = ledMerahKananStatis;
      dinamis = modeDinamisSemua;
      xSemaphoreGive(stateMutex);
    }

    uint32_t now = millis();

    if (dinamis) {
      setGreenLeds(false, false);
      if (now - lastBlinkMs >= BLINK_MS) {
        lastBlinkMs = now;
        blinkState = !blinkState;
        writeOutput(LED_MERAH_KIRI, blinkState);
        writeOutput(LED_MERAH_KANAN, blinkState);
        writeOutput(BUZZER, blinkState);
      }
    } else {
      blinkState = false;
      setGreenLeds(hijauKiri, hijauKanan);
      writeOutput(LED_MERAH_KIRI, merahKiri);
      writeOutput(LED_MERAH_KANAN, merahKanan);
      writeOutput(BUZZER, false);
    }

    vTaskDelay(pdMS_TO_TICKS(10));
  }
}

void PostTask(void *pvParameters) {
  for (;;) {
    vTaskDelay(pdMS_TO_TICKS(2000));
    if (WiFi.status() != WL_CONNECTED) continue;

    int countCopy = 0;
    bool tabrakanCopy = false;
    String arahCopy, statusCopy, eventsCopy;
    bool pinsCopy[4];

    if (xSemaphoreTake(stateMutex, pdMS_TO_TICKS(20)) == pdTRUE) {
      countCopy = jumlah_kereta;
      tabrakanCopy = potensi_tabrakan;
      arahCopy = arah_kereta;
      statusCopy = status_jalur;
      for (int i = 0; i < 4; i++) pinsCopy[i] = ir_state[i];
      eventsCopy = last_sensor_events;
      last_sensor_events = "";
      xSemaphoreGive(stateMutex);
    }

    WiFiClient client;
    HTTPClient http;
    http.begin(client, endpoint);
    http.setTimeout(2000);
    http.addHeader("Content-Type", "application/json");

    JsonDocument doc;
    doc["jumlah_kereta"] = countCopy;
    doc["arah_kereta"] = arahCopy;
    doc["potensi_tabrakan"] = tabrakanCopy;
    doc["status_jalur"] = statusCopy;

    JsonObject sensorsObj = doc["sensors"].to<JsonObject>();
    sensorsObj["gpio_34"] = pinsCopy[0];
    sensorsObj["gpio_35"] = pinsCopy[1];
    sensorsObj["gpio_18"] = pinsCopy[2];
    sensorsObj["gpio_19"] = pinsCopy[3];

    doc["sensor_events"] = eventsCopy;
    doc["log_event"] = (eventsCopy.length() > 0);

    String body;
    serializeJson(doc, body);

    int code = http.POST(body);
    Serial.printf("[POST] %d -> %s\n", code, body.c_str());
    http.end();
  }
}

void setup() {
  pinMode(IR_L1, INPUT);
  pinMode(IR_L2, INPUT);
  pinMode(IR_R1, INPUT);
  pinMode(IR_R2, INPUT);

  pinMode(LED_HIJAU_1, OUTPUT);
  pinMode(LED_HIJAU_2, OUTPUT);
  pinMode(LED_MERAH_KIRI, OUTPUT);
  pinMode(LED_MERAH_KANAN, OUTPUT);
  pinMode(BUZZER, OUTPUT);

  setGreenLeds(true, true);
  writeOutput(LED_MERAH_KIRI, false);
  writeOutput(LED_MERAH_KANAN, false);
  writeOutput(BUZZER, false);

  Serial.begin(115200);
  stateMutex = xSemaphoreCreateMutex();

  xTaskCreatePinnedToCore(SensorTask, "SensorTask", 3072, NULL, 3, NULL, 1);
  xTaskCreatePinnedToCore(LogicTask, "LogicTask", 2048, NULL, 2, NULL, 1);
  xTaskCreatePinnedToCore(PostTask, "PostTask", 4096, NULL, 1, NULL, 0);

  WiFi.begin(ssid, password);
}

void loop() {
  vTaskDelay(portMAX_DELAY);
}