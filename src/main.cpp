#include <Arduino.h>
#include "gps_external.hpp"
#include "lte.h"
#include "mqtt.h"
#include "telemetry.h"

constexpr char lteApn[] = "chatrweb.apn";
constexpr unsigned long lteCheckIntervalMs = 10000;
constexpr unsigned long lteRetryStartMs = 5000;
constexpr unsigned long lteRetryMaxMs = 60000;

static gpsExternalDataQueues_t gpsQueues;
static bool lteReady = false;
static bool mqttReady = false;
static unsigned long lastLteCheckMs = 0;
static unsigned long lteRetryMs = 0;

static void readSerialCommands() {
  static char command[24];
  static size_t length = 0;
  static bool overflow = false;
  while (Serial.available()) {
    const int c = Serial.read();
    if (c == '\r' || c == '\n') {
      if (overflow) {
        Serial.println("unknown command");
      } else if (length) {
        command[length] = '\0';
        char reply[160];
        telemetryCommand(command, reply, sizeof(reply));
        Serial.println(reply);
      }
      length = 0;
      overflow = false;
    } else if (length < sizeof(command) - 1) {
      command[length++] = c;
    } else {
      overflow = true;
    }
  }
}

static void logGpsFixes(void *) {
  uint32_t lastDropped = 0;
  unsigned long lastDropReport = 0;
  gps_data_t fix;
  for (;;) {
    readSerialCommands();
    if (xQueueReceive(gpsQueues.gpsToLTEQueue, &fix, pdMS_TO_TICKS(100)) == pdPASS) {
      telemetryAppend(fix);
      if (Serial && !fix.isInvalid) {
        Serial.printf("gps %04d-%02d-%02dT%02d:%02d:%02dZ lat=%.7f lon=%.7f pdop=%.2f\n",
                      fix.year, fix.month, fix.day, fix.hour, fix.min, fix.second,
                      fix.lat, fix.lon, fix.pdop);
      }
    }
    const uint32_t dropped = telemetryDropped();
    const unsigned long now = millis();
    if (dropped != lastDropped && (lastDropReport == 0 || now - lastDropReport >= 30000)) {
      Serial.printf("gps fixes expired before upload %lu\n", static_cast<unsigned long>(dropped));
      lastDropped = dropped;
      lastDropReport = now;
    }
  }
}

static void startGpsLogging() {
  // keep both queues expected by the gps task
  gpsQueues.gpsToLTEQueue = xQueueCreate(5, sizeof(gps_data_t));
  gpsQueues.gpsToSDCardQueue = xQueueCreate(5, sizeof(gps_data_t));

  TaskHandle_t gpsTask = nullptr;
  if (gpsQueues.gpsToLTEQueue && gpsQueues.gpsToSDCardQueue &&
      xTaskCreate(gpsExternalTask, "gps", 10000, &gpsQueues, 2, &gpsTask) == pdPASS &&
      xTaskCreate(logGpsFixes, "gps log", 6144, nullptr, 1, nullptr) == pdPASS) {
    xTaskNotify(gpsTask, RUN_TRACKING, eSetValueWithOverwrite);
    return;
  }

  if (gpsTask) {
    vTaskDelete(gpsTask);
  }
  if (gpsQueues.gpsToLTEQueue) {
    vQueueDelete(gpsQueues.gpsToLTEQueue);
  }
  if (gpsQueues.gpsToSDCardQueue) {
    vQueueDelete(gpsQueues.gpsToSDCardQueue);
  }
  Serial.println("could not start gps logging");
}

void setup() {
  // the usb monitor is separate from the gps and modem uarts
  Serial.begin(115200);

  if (!telemetryBegin()) {
    Serial.println("gps flash unavailable");
  }
  startGpsLogging();

  // give us time to open the monitor
  const unsigned long usbStart = millis();
  while (!Serial && millis() - usbStart < 10000) {
    delay(10);
  }

  mqttReady = mqttSetup(lteClient());
}

void loop() {
  if (lteReady) {
    lteLoop();
    if (mqttReady) {
      mqttLoop();
    }
    if (millis() - lastLteCheckMs >= lteCheckIntervalMs) {
      lteReady = lteIsConnected();
      if (!lteReady) {
        Serial.println("lte connection lost");
        mqttPause();
      }
      lastLteCheckMs = millis();
    }
  } else if (millis() - lastLteCheckMs >= lteRetryMs) {
    lteReady = lteSetup(lteApn);
    lastLteCheckMs = millis();
    if (lteReady || lteRetryMs == 0) {
      lteRetryMs = lteRetryStartMs;
    } else {
      lteRetryMs = min(lteRetryMs * 2, lteRetryMaxMs);
    }
  }
  delay(1);
}
