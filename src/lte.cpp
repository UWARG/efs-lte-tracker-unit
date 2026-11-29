#include <Arduino.h>
#include "lte.h"


#define TINY_GSM_MODEM_SIM7080
#include <TinyGsmClient.h>


static TinyGsm modem(Serial1);
static TinyGsmClient client(modem);


constexpr unsigned long networkTimeoutMs = 60000;
constexpr uint8_t modemPowerKeyPin = 0;
constexpr unsigned long powerKeyPulseMs = 1200; //the power on min is 1.5s
constexpr unsigned long modemBootWaitMs = 3000; //2.5s uart wait

static bool initModem() {
  //init for the modem to run 
  if (!modem.testAT(10000)) {
    digitalWrite(modemPowerKeyPin, HIGH);
    delay(powerKeyPulseMs);
    digitalWrite(modemPowerKeyPin, LOW);
    delay(modemBootWaitMs);
  }


  // tinygsm sends at and retries for us while the modem finishes booting
  if (!modem.testAT(10000)) {
    Serial.println("lte modem did not answer on uart1");
    return false;
  }

  // init handles echo and error reporting and sim checks without connecting lte data
  if (!modem.init()) {
    Serial.println("lte modem initialization failed");
    return false;
  }

  // init can accept a locked sim so check readiness separately
  const SimStatus sim = modem.getSimStatus();
  if (sim != SIM_READY) {
    Serial.println(sim == SIM_LOCKED ? "lte sim locked" : "lte sim not ready");
    return false;
  }

  return true;
}

bool lteSetup(const char *apn) {
  static bool uartStarted = false;
  static bool modemReady = false;

  if (!uartStarted) {
    digitalWrite(modemPowerKeyPin, LOW);
    pinMode(modemPowerKeyPin, OUTPUT);
    Serial1.begin(115200, SERIAL_8N1, 20, 21); // esp rx, tx
    uartStarted = true;
  }

  if (!modemReady || !modem.testAT(1000)) {
    modemReady = initModem();
    if (!modemReady) {
      return false;
    }
  }

  // registration checks the carrier connection without opening a data session
  Serial.printf("lte registering, signal=%d\n", modem.getSignalQuality());
  if (!modem.waitForNetwork(networkTimeoutMs)) {
    Serial.println("lte registration timed out");
    return false;
  }

  // registration alone is not enough to send data
  if (!modem.isGprsConnected() && (!modem.gprsConnect(apn) || !modem.isGprsConnected())) {
    Serial.println("lte data session failed");
    return false;
  }

  Serial.println("lte data ready");
  return true;
}

bool lteIsConnected() {
  return modem.isNetworkConnected() && modem.isGprsConnected();
}

void lteLoop() {
  // let tinygsm read the uart so mqtt replies do not get sent to the usb monitor
  modem.maintain();
}

Client &lteClient() {
  return client;
}
