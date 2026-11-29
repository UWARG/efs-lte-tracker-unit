## pinout

| device | esp32-c3 connection | baud |
| --- | --- | --- |
| serial monitor | native usb serial/jtag | 115200 |
| gps receiver | uart0, gpio5 rx and gpio4 tx | 115200 |
| lte modem | uart1, gpio20 rx and gpio21 tx | 115200 |

use one usb monitor at a time. close it for an upload, then reopen it and send `status` to check the tracker.

## gps over lte

- gps uses uart0 with the pins from the external gps branch and the modem uses uart1
- littlefs keeps the last 5 min 10 s of valid fixes even with lte down
- set up a private hivemq broker and give the tracker and web app separate logins
- copy `include/mqtt_config.example.h` to `include/mqtt_config.h` and add the broker hostname, tracker login and root ca
- valid gps date and time are used to check the tls certificate before connecting
- capture starts at boot. stopping capture leaves the gps receiver running and lets queued fixes finish uploading

## bench test

open the usb serial monitor at 115200 baud and send these commands with a newline. the same commands work in the web app over hive mq.

| command | result |
| --- | --- |
| `ping` | checks that the tracker can reply |
| `status` | shows gps reception, fix and satellite flags, flash, and capture state |
| `location` | returns the current position once the receiver has a fix |
| `start` | starts continuous capture |
| `stop` | stops recording new fixes |
| `capture5` | records valid fixes for five minutes and then stops |

check for `gps=receiving` in `status`. indoors the gps can send packets before it has enough satellite signal for a fix. try a window or a clear view of the sky, and wait for `utc_valid=1` and `position=1` before starting the five-minute test.
once a fix is available, send `location` to print coordinates over usb. the web app receives fixes after mqtt is configured and connected.

## web app and hive mq

serve the panel from the repo with `python3 -m http.server 8765 --bind 127.0.0.1 --directory web-app` and open `http://127.0.0.1:8765`.
use the hive mq cluster hostname and tls port 8883 in the tracker config. use the cluster's websocket url in the web app, usually `wss://<cluster-host>:8884/mqtt`.
for a live test, look for `lte data ready`, `utc_valid=1` and `mqtt connected` on usb. send `ping` from the web app and check for a `pong` reply from the tracker.
connect the web app before running the capture, then click **download last 5 min csv** when capture stops.

### local docker bench

start hive mq community edition on loopback for panel tests with sample gps rows. on macos with the dedicated colima profile, use:

```sh
colima start --profile tracker --activate=false
docker --context colima-tracker run -d --name tracker-hivemq \
  -p 127.0.0.1:1883:1883 -p 127.0.0.1:8001:8001 \
  --mount "type=bind,src=$PWD/broker/config.xml,dst=/opt/hivemq/conf/config.xml,readonly" \
  hivemq/hivemq-ce:2026.5
```

use `ws://127.0.0.1:8001/mqtt` from the local web panel with empty credentials. the firmware over lte needs the remote tls broker configured above.

on localhost, the panel defaults to the native hive mq listener at `ws://127.0.0.1:8002/mqtt`. an optional gitignored `web-app/broker.local.json` can supply its `username` and `password`. serve this file only on loopback. deploy the tracked web app files for shared use.

## mqtt topics

the tracker publishes one csv row without a header to `tracker/telemetry`

```csv
record_id,timestamp_utc,latitude_deg,longitude_deg,pdop
example-01,2026-11-24T18:42:10Z,43.4722850,-80.5448580,1.24
```

the test panel saves rows by `record_id` in browser storage and acknowledges them as plain text on `tracker/telemetry/ack`. it exports the five-minute window ending at the newest received fix to `gps.csv`. keep the panel open during the test so it can acknowledge incoming rows.

| topic | tracker | web app |
| --- | --- | --- |
| `tracker/telemetry` | publish | subscribe |
| `tracker/telemetry/ack` | subscribe | publish |
| `efs-lte-tracker/commands` | subscribe | publish |
| `efs-lte-tracker/commands/reply` | publish | subscribe |

use qos 1 with retain off for commands, replies, telemetry, and acknowledgments.

give each operator their own credential with the web app permissions above. spectators can use the panel in **view only** mode with permission to subscribe to `tracker/telemetry`. keep an operator panel connected to acknowledge fixes.

for a bench check, run with lte down for over 5 min 10 s and reboot the esp before reconnecting. check that only recent fixes are sent, each row shows up once in the csv and the tracker reports expired unsent fixes

## references
- [esp32 uart](https://docs.espressif.com/projects/arduino-esp32/en/latest/api/serial.html)
- [tinygsm mqtt ex](https://github.com/vshymanskyy/TinyGSM/blob/v0.12.0/examples/MqttClient/MqttClient.ino)
- [sim7080g at commands](https://download.mikroe.com/documents/datasheets/SIM70x0_AT_Command.pdf)
- [mqtt basics](https://mqtt.org/)
