#include "gps_external.hpp"
#include "driver/uart.h"
#include <cstring>

// use uart0 for gps so lte can keep uart1
HardwareSerial &gpsExternalSerial = Serial0;

ubxFrame_t * getUbxConfigFrame(ubx_config_data_key key, uint8_t * data, uint16_t size) {
    // configure the receiver's uart protocol using ubx
    ubxFrame_t * configFrame = new ubxFrame_t{};
    configFrame->prea1 = UBX_PREA_1;
    configFrame->prea2 = UBX_PREA_2;    
    configFrame->msgIdentifiers[0] = UBX_CFG_VALSET_MSG_CLASS;
    configFrame->msgIdentifiers[1] = UBX_CFG_VALSET_MSG_ID;
    configFrame->length = 8 + size; // 4 + 4 <key size> + <value size>
    configFrame->payload = new uint8_t[configFrame->length];

    // Setup config data
    configFrame->payload[0] = 0x00; // Version
    configFrame->payload[1] = 0b001; // Update configuration in the RAM layer
    configFrame->payload[2] = 0; // Reserved byte, must be set to 0
    configFrame->payload[3] = 0; // Reserved byte, must be set to 0
    memcpy(configFrame->payload + 4, &key, 4);
    memcpy(configFrame->payload + 8, data, size);

    // Calculate and set checksum
    uint8_t * checksums = calcChecksums(configFrame);
    configFrame->ckA = checksums[0];
    configFrame->ckB = checksums[1];

    delete[] checksums;

    return configFrame;
}

void sendMsgToGPS(ubxFrame_t * frame) {
    // Copy frame to buffer to send
    size_t buffSize = 8 + frame->length;
    uint8_t * buff = new uint8_t[buffSize];
    memcpy(buff, &frame->prea1, 1);
    memcpy(buff + 1, &frame->prea2, 1);
    memcpy(buff + 2, frame->msgIdentifiers, 2);
    memcpy(buff + 4, &frame->length, 2);
    memcpy(buff + 6, frame->payload, frame->length);
    memcpy(buff + 6 + frame->length, &frame->ckA, 1);
    memcpy(buff + 6 + frame->length + 1, &frame->ckB, 1);

    // Ensure all bytes of data are sent to GPS
    size_t bytesSent = 0;
    do {
        bytesSent += gpsExternalSerial.write(buff + bytesSent, buffSize - bytesSent);
    } while(bytesSent < 8 + frame->length); 

    // Cleanup 
    delete[] buff;
}

bool configGpsExternal() {
    // Set up frames to send
    uint8_t frameData[3] = {CFG_UART1OUTPROT_UBX_ENA, CFG_MSGOUT_UBX_NAV_PVT_UART1_ENA, CFG_UART1OUTPROT_NMEA_DISABLE};
    ubxFrame_t * enableUbxFrame = getUbxConfigFrame(CFG_UART1OUTPROT_UBX_KEY, &frameData[0], 1);
    ubxFrame_t * enableNavPvtFrame = getUbxConfigFrame(CFG_MSGOUT_UBX_NAV_PVT_UART1_KEY, &frameData[1], 1);
    ubxFrame_t * disableNmeaFrame = getUbxConfigFrame(CFG_UART1OUTPROT_NMEA_KEY, &frameData[2], 1);
    ubxFrame_t * messages[] = {enableUbxFrame, enableNavPvtFrame, disableNmeaFrame};
    size_t msgCnt = 3;
    bool success = true;

    // retry each config packet before reporting a receiver error
    for (size_t i = 0; i < msgCnt; ++i) {
        ubx_ack_msg ackMsg = UBX_ACK_TIMEOUT;
        for (int attempt = 0; attempt < 3 && ackMsg != UBX_ACK_RECEIVED; ++attempt) {
            sendMsgToGPS(messages[i]);
            ackMsg = getUbxAck(UBX_CFG_VALSET_MSG_CLASS, UBX_CFG_VALSET_MSG_ID);
        }

        if (ackMsg != UBX_ACK_RECEIVED) {
            Serial.printf("gps config step %u failed: %s\n", static_cast<unsigned>(i + 1),
                          ackMsg == UBX_NAK_RECEIVED ? "receiver rejected it" : "no receiver reply");
            success = false;
            break;
        }
    }

    // Cleanup pointers
    for(int i = 0; i < msgCnt; i++) {
        delete messages[i];
    }

    if (success) Serial.println("gps receiver configured");
    return success;
}

void startGpsExternal() {
    if(!gpsExternalSerial) {
        gpsExternalSerial.begin(GPS_BAUD, SERIAL_8N1, RXD2, TXD2);
    }
}

void stopGpsExternal() {
    if(gpsExternalSerial) {
        gpsExternalSerial.end();
    }
}

void resetFrame(ubxFrame_t * frame) {
    std::memset(frame->msgIdentifiers, 0, 2);
    frame->length = 0;
    if(frame->payload != nullptr) {
        delete[] frame->payload;
        frame->payload = nullptr;
    }
    frame->ckA = 0;
    frame->ckB = 0;
}

bool isChecksumsValid(ubxFrame_t * frame) {
    bool validChecksums = true;
    uint8_t * checksums = calcChecksums(frame);
    if(!(frame->ckA == checksums[0] && frame->ckB == checksums[1])) {
        validChecksums = false;
    }
    delete[] checksums;
    return validChecksums;
}

uint8_t * calcChecksums(ubxFrame_t * frame) {
    int checksumBuffSize = 4 + frame->length; 
    uint8_t * checksumBuff = new uint8_t[checksumBuffSize]; // Calculate checksum using bits from message class to end of payload
    
    // Copy frame data into checksumBuff (NOTE: can optimize by calculating checksum while receiving bytes instead of allocating another buff to calc checksum here)
    std::memcpy(checksumBuff, &frame->msgIdentifiers, 2);
    std::memcpy(&checksumBuff[2], &frame->length, 2);
    std::memcpy(&checksumBuff[4], frame->payload, frame->length);

    uint8_t calcCkA = 0;
    uint8_t calcCkB = 0;
    for(int i = 0; i < checksumBuffSize; i++) { // Loop for calculating checksum from section 3.4 "UBX checksum" in datasheet
        calcCkA = calcCkA + checksumBuff[i];
        calcCkB = calcCkB + calcCkA;
    }

    uint8_t * checksums = new uint8_t[2];
    checksums[0] = calcCkA;
    checksums[1] = calcCkB;

    delete[] checksumBuff;

    return checksums;
}

ubxFrame_t * getFrameFromExternalGps(int maxTotalTime) {
    uartState currState = WAIT_PREAMBLE_1; // State of frame transmission
    int buffIndx = 0; // Current index in buff
    uint8_t incomingBuff; // Buffer read from UART line
    uint8_t * tempBuf = new uint8_t[2];  // Temp buff for receiving length

    ubxFrame_t * frame = new ubxFrame_t; // Frame received
    frame->isTimeout = false;
    frame->payload = nullptr;

    unsigned long startTime = millis();
    unsigned long lastReadTime = millis();
    while (currState != PROCESS_FRAME) { // Run until frame ready to be processed OR until processesing times out
        // a one-hertz receiver can be quiet between packets for longer than the byte timeout
        if(millis() - startTime >= maxTotalTime ||
           (currState != WAIT_PREAMBLE_1 && millis() - lastReadTime >= READ_TIMEOUT)) {
            frame->isTimeout = true;
            break;
        } else if(gpsExternalSerial.available() > 0) {
            incomingBuff = gpsExternalSerial.read();

            switch(currState) {
                case WAIT_PREAMBLE_1:
                    if(incomingBuff == UBX_PREA_1) {
                        buffIndx = 1;
                        currState = WAIT_PREAMBLE_2;
                    }
                    break;
                case WAIT_PREAMBLE_2:
                    if(incomingBuff == UBX_PREA_2) { // If second preamble received, start recording message identifiers
                        buffIndx = 2;
                        currState = GET_MESSAGE_IDENTIFIERS;
                    } else if(incomingBuff != UBX_PREA_1) { // If neither first or second preamble arrived, go back to waiting for first preamble
                        buffIndx = 0;
                        currState = WAIT_PREAMBLE_1;
                    }
                    break;
                case GET_MESSAGE_IDENTIFIERS:
                    if(buffIndx < 4) {
                        frame->msgIdentifiers[buffIndx-2] = incomingBuff;
                        buffIndx++;
                    } 
                    
                    if(buffIndx == 4) {
                        currState = GET_LENGTH;
                    }
                    break;
                case GET_LENGTH:
                    if(buffIndx < 6) {
                        tempBuf[buffIndx-4] = incomingBuff;
                        buffIndx++;   
                    } 

                    if(buffIndx == 6) {
                        std::memcpy(&frame->length, tempBuf, 2); // Copy length into frame struct
                        frame->payload = new uint8_t[frame->length]; // Allocate space for payload
                        currState = frame->length ? GET_DATA : GET_CHECKSUM_A;
                        // Cleanup tempBuf
                        std::memset(tempBuf, 0, 2);
                    }
                    break;
                case GET_DATA:
                    if(buffIndx < 6 + frame->length) { // If you haven't read all of the payload data yet
                        frame->payload[buffIndx - 6] = incomingBuff;
                        buffIndx++;
                    }

                    if(buffIndx == 6 + frame->length) {
                        currState = GET_CHECKSUM_A;
                    }
                    break;
                case GET_CHECKSUM_A:
                    frame->ckA = incomingBuff;
                    buffIndx++;
                    currState = GET_CHECKSUM_B;
                    break;
                case GET_CHECKSUM_B:
                    frame->ckB = incomingBuff;

                    if(isChecksumsValid(frame)) {
                        currState = PROCESS_FRAME;
                    } else {
                        buffIndx = 0;
                        resetFrame(frame);
                        currState = WAIT_PREAMBLE_1;
                    }
                    break;
                case PROCESS_FRAME:
                    break;
            }
            lastReadTime = millis();
        } else {
            vTaskDelay(1); // Poll every millisecond
        }
    }

    // Cleanup tempBuff
    delete[] tempBuf;
    return frame;
}

ubx_ack_msg getUbxAck(ubx_msg_class msgClass, ubx_msg_id msgId) {
    const unsigned long startTime = millis();
    do {
        ubxFrame_t * frame = getFrameFromExternalGps(ACK_MSG_TIMEOUT);
        ubx_ack_msg result = UBX_ACK_TIMEOUT;
        if (!frame->isTimeout && frame->length == 2 &&
            frame->msgIdentifiers[0] == UBX_ACK_ACK_MSG_CLASS &&
            frame->payload[0] == msgClass && frame->payload[1] == msgId) {
            if (frame->msgIdentifiers[1] == UBX_ACK_ACK_MSG_ID) {
                result = UBX_ACK_RECEIVED;
            } else if (frame->msgIdentifiers[1] == UBX_ACK_NAK_MSG_ID) {
                result = UBX_NAK_RECEIVED;
            }
        }
        delete frame;
        if (result != UBX_ACK_TIMEOUT) {
            return result;
        }
    } while (millis() - startTime < ACK_MSG_TIMEOUT);
    return UBX_ACK_TIMEOUT;
}

gps_data_t processNavPvtFrame(ubxFrame_t * frame) { 
    gps_data_t data{};
    data.isInvalid = false;
    data.isNatPvtMsg = true;

    // Check if frame is not a NAV-PVT-MSG frame
    if(frame->msgIdentifiers[0] != UBX_NAV_PVT_MSG_CLASS || frame->msgIdentifiers[1] != UBX_NAV_PVT_MSG_ID) {
        data.isNatPvtMsg = false;
        return data;
    }

    // Check if length is incorrect for a NAV-PVT-MSG frame
    if(frame->length != 92) {
        Serial.print("Invalid length: ");
        Serial.println(frame->length);
        data.isInvalid = true;
        return data;
    }
    
    // keep utc available for tls even when the receiver has no position fix
    const bool validDate = (frame->payload[11] & 0x01) != 0;
    const bool validTime = (frame->payload[11] & 0x02) != 0;
    data.isValidTime = validDate && validTime;
    data.gnssFixOK = (frame->payload[21] & 0x01) != 0;
    data.fixType = frame->payload[20];
    data.numSV = frame->payload[23];
    // a time-only fix can set gnssFixOK without providing a position
    data.positionValid = data.gnssFixOK && data.fixType >= 2 && data.fixType <= 4 &&
                         (frame->payload[78] & 0x01) == 0;
    data.isInvalid = !data.isValidTime || !data.positionValid;

    // show the receiver flags on startup and while waiting for a fix
    static int lastFlags = -1;
    static unsigned long lastReport = 0;
    const int flags = (frame->payload[11] & 0x03) | (data.gnssFixOK ? 4 : 0) |
                      (data.positionValid ? 8 : 0);
    if (flags != lastFlags || (data.isInvalid && millis() - lastReport >= 30000)) {
        Serial.printf("gps nav-pvt date=%d time=%d fix_ok=%d position=%d fix_type=%u satellites_used=%u\n",
                      validDate, validTime, data.gnssFixOK, data.positionValid, data.fixType, data.numSV);
        lastFlags = flags;
        lastReport = millis();
    }

    // Get date
    std::memcpy(&data.year, &frame->payload[4], 2);
    std::memcpy(&data.month, &frame->payload[6], 1);
    std::memcpy(&data.day, &frame->payload[7], 1);

    // Get time
    std::memcpy(&data.hour, &frame->payload[8], 1);
    std::memcpy(&data.min, &frame->payload[9], 1);
    std::memcpy(&data.second, &frame->payload[10], 1);
    int32_t tempNano;
    std::memcpy(&tempNano, &frame->payload[16], 4);
    if(tempNano >= 0) { // Ignore negative nano values. Guarantees precision of time to at least the hundredth of a second
        data.nano = tempNano;
    } else {
        data.nano = 0;
    }

    // Get position
    int32_t tempLon, tempLat;
    std::memcpy(&tempLon, &frame->payload[24], 4);
    std::memcpy(&tempLat, &frame->payload[28], 4);
    data.lon = tempLon * 1e-7;
    data.lat = tempLat * 1e-7;

    // Get pDOP
    uint16_t tempPdop;
    std::memcpy(&tempPdop, &frame->payload[76], 2);
    data.pdop = tempPdop * 1e-2;

    return data;
}

void gpsExternalTask(void *parameters) {
    uint32_t command = STOP_TRACKING;
    bool readTimedOut = false;
    QueueHandle_t gpsToLTEQueue = ((gpsExternalDataQueues_t *)parameters)->gpsToLTEQueue;
    QueueHandle_t gpsToSDCardQueue = ((gpsExternalDataQueues_t *)parameters)->gpsToSDCardQueue;
    
    while(1) {
        switch(command) {
            case STOP_TRACKING:
                // Wait for RUN_TRACKING command from main
                if(xTaskNotifyWait(0x00, ULONG_MAX, &command, portMAX_DELAY) && command == RUN_TRACKING) {
                    startGpsExternal();
                    readTimedOut = false;
                    if (!configGpsExternal()) {
                        command = STOP_TRACKING;
                    }
                }
                break;
            case RUN_TRACKING:
                // Get GPS frame from UART stream
                ubxFrame_t * frame = getFrameFromExternalGps(GPS_MSG_TIMEOUT);

                // Check if frame was successfully read
                if(frame->isTimeout) {
                    if (!readTimedOut) {
                        Serial.println("gps waiting for receiver packets");
                        readTimedOut = true;
                    }
                } else {
                    readTimedOut = false;
                    // If frame was successfully read, process it
                    gps_data_t * data = new gps_data_t;
                    *data = processNavPvtFrame(frame);

                    // If data is valid, send to LTE and SD card queues
                    if (data->isNatPvtMsg && frame->length == 92) {
                        // Add item to LTE queue if there is space
                        // If there isn't space, delete oldest value, add new value
                        if(xQueueSend(gpsToLTEQueue, data, 0) != pdPASS) {
                            gps_data_t tempData; 
                            xQueueReceive(gpsToLTEQueue, &tempData, 0);   
                            if(xQueueSend(gpsToLTEQueue, data, 0) == pdPASS) {
                                //Serial.println("Queue full! Removed oldest value and sent frame to LTE Queue!");
                            } else {
                                Serial.println("Queue full! Removed oldest value but couldn't send frame to LTE Queue.");
                            }
                        } else {
                            //Serial.println("Sent frame to LTE Queue!");
                        }

                        // only send complete fixes to the sd card queue
                        // If there isn't space, delete oldest value, add new value
                        if(!data->isInvalid && xQueueSend(gpsToSDCardQueue, data, 0) != pdPASS) {
                            gps_data_t tempData;
                            xQueueReceive(gpsToSDCardQueue, &tempData, 0);   
                            if(xQueueSend(gpsToSDCardQueue, data, 0) == pdPASS) {
                                //Serial.println("Queue full! Removed oldest value and sent frame to SD card Queue!");
                            } else {
                                Serial.println("Queue full! Removed oldest value but couldn't send frame to SD card Queue.");
                            }
                        } else {
                            //Serial.println("Sent frame to SD card Queue!");
                        }
                    }

                    // Cleanup data pointer
                    delete data;
                }

                // Check if main sent STOP_TRACKING command
                if(xTaskNotifyWait(0x00, ULONG_MAX, &command,0) && command == STOP_TRACKING) {
                    stopGpsExternal();
                    Serial.println("Stop tracking command received!");
                }

                // Cleanup frame pointer
                delete frame;
                
                break;
        }
    }
}
