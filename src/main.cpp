
#include <Arduino.h>
#include <math.h>
#include <stdlib.h>

// Hardware configuration
constexpr int MODEM_RX = 20;
constexpr int MODEM_TX = 21;
constexpr int MODEM_BAUD = 115200;
constexpr int GPS_INTERVAL = 1000;

HardwareSerial modem(1);

// GPS data structure
struct GPSData {
    bool valid = false;
    double latitude = 0;
    double longitude = 0;
    double altitude = 0;
    double speed = 0;
    double pdop = 0;
    String utc;
};

bool tracking = false;

// Send an AT command and receive its response
String sendATCommand(const String& command,
                     unsigned long timeout = 3000) {
    String response;

    modem.print(command);
    modem.print("\r\n");

    unsigned long start = millis();

    while (millis() - start < timeout) {
        while (modem.available()) {
            response += (char)modem.read();

            if (response.endsWith("\r\nOK\r\n") ||
                response.endsWith("\r\nERROR\r\n")) {
                return response;
            }
        }

        delay(1);
    }

    return response;
}

// Enable internal GNSS
bool enableGNSS() {
    String response = sendATCommand("AT+CGNSPWR=1");
    return response.endsWith("\r\nOK\r\n");
}

// Disable internal GNSS
bool disableGNSS() {
    String response = sendATCommand("AT+CGNSPWR=0");
    return response.endsWith("\r\nOK\r\n");
}

// Validate and convert a numeric field
bool parseNumber(const String& field, double& value) {
    if (field.length() == 0) {
        return false;
    }

    char* end;
    value = strtod(field.c_str(), &end);

    return end != field.c_str() &&
           *end == '\0' &&
           isfinite(value);
}

// Parse the GNSS response
bool parseGNSSResponse(const String& response,
                       GPSData& data) {
    data = GPSData{};

    int start = response.indexOf("+CGNSINF:");

    if (start == -1) {
        return false;
    }

    start += 9;

    int end = response.indexOf('\r', start);

    if (end == -1) {
        end = response.length();
    }

    String payload = response.substring(start, end);
    payload.trim();

    String fields[24];
    int fieldIndex = 0;

    // Split response while preserving empty fields
    for (unsigned int i = 0; i < payload.length(); i++) {
        if (payload[i] == ',') {
            fieldIndex++;

            if (fieldIndex >= 24) {
                break;
            }
        } else {
            fields[fieldIndex] += payload[i];
        }
    }

    if (fieldIndex < 11) {
        return false;
    }

    // Check GNSS run status and satellite fix
    if (fields[0] != "1" || fields[1] != "1") {
        return false;
    }

    if (!parseNumber(fields[3], data.latitude) ||
        !parseNumber(fields[4], data.longitude) ||
        !parseNumber(fields[5], data.altitude) ||
        !parseNumber(fields[6], data.speed) ||
        !parseNumber(fields[11], data.pdop)) {
        return false;
    }

    if (abs(data.latitude) > 90 ||
        abs(data.longitude) > 180 ||
        data.pdop <= 0 ||
        fields[2].length() == 0) {
        return false;
    }

    data.utc = fields[2];
    data.valid = true;

    return true;
}

// Request GPS information
bool getGPSData(GPSData& data) {
    String response = sendATCommand("AT+CGNSINF");

    if (!response.endsWith("\r\nOK\r\n")) {
        return false;
    }

    return parseGNSSResponse(response, data);
}

// Display GPS information
void printGPSData(const GPSData& data) {
    Serial.println("------------------------");

    Serial.print("UTC: ");
    Serial.println(data.utc);

    Serial.print("Latitude: ");
    Serial.println(data.latitude, 6);

    Serial.print("Longitude: ");
    Serial.println(data.longitude, 6);

    Serial.print("Altitude: ");
    Serial.println(data.altitude);

    Serial.print("Speed: ");
    Serial.println(data.speed);

    Serial.print("PDOP: ");
    Serial.println(data.pdop);

    Serial.println("------------------------");
}

// Start GPS tracking
void startTracking() {
    tracking = enableGNSS();

    if (tracking) {
        Serial.println("GPS tracking started.");
    } else {
        Serial.println("Failed to enable GNSS.");
    }
}

// Stop GPS tracking
void stopTracking() {
    tracking = false;

    if (disableGNSS()) {
        Serial.println("GPS tracking stopped.");
    } else {
        Serial.println("GNSS power-off failed.");
    }
}

void setup() {
    Serial.begin(115200);

    modem.begin(
        MODEM_BAUD,
        SERIAL_8N1,
        MODEM_RX,
        MODEM_TX
    );

    delay(1000);

    Serial.println("Internal GPS initializing...");

    String response = sendATCommand("AT");

    if (!response.endsWith("\r\nOK\r\n")) {
        Serial.println("Modem communication failed.");
        return;
    }

    Serial.println("Modem connected.");

    startTracking();
}

void loop() {
    if (Serial.available()) {
        char command = Serial.read();

        if (command == 's') {
            startTracking();
        } else if (command == 'x') {
            stopTracking();
        }
    }

    static unsigned long lastUpdate = 0;

    if (tracking &&
        millis() - lastUpdate >= GPS_INTERVAL) {

        lastUpdate = millis();

        GPSData data;

        if (getGPSData(data)) {
            printGPSData(data);
        } else {
            Serial.println("No valid GPS data.");
        }
    }

    delay(10);
}
