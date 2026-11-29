"use strict";

/**
 * Look up a control in the tracker panel.
 * @param {string} id - Element ID in the page.
 * @returns {HTMLElement} The matching control.
 */
function byId(id) {
    return document.getElementById(id);
}

const SETTINGS = byId("settings");
const RESULT = byId("result");
const STATUS_LINE = byId("status");
const LATEST = byId("latest");
const DOWNLOAD = byId("download");
const TELEMETRY_TOPIC = "tracker/telemetry";
const ACK_TOPIC = "tracker/telemetry/ack";
const CSV_HEADER = "record_id,timestamp_utc,latitude_deg,longitude_deg,pdop";
const UTC_ROW = /^[a-zA-Z0-9_-]+,(\d{4}-\d{2}-\d{2}T\d{2}:\d{2}:\d{2}Z),-?\d+\.\d+,-?\d+\.\d+,\d+\.\d+$/;
let client = null;
let library = null;
let attempt = 0;
let rows = {};
let storageKey = "";
let commandReady = false;

function rowTime(row) {
    const match = UTC_ROW.exec(row);
    return match ? Date.parse(match[1]) : NaN;
}

function latestRows() {
    return Object.values(rows).sort((a, b) => rowTime(a) - rowTime(b));
}

function updateTelemetry() {
    const saved = latestRows();
    DOWNLOAD.disabled = saved.length === 0;
    LATEST.textContent = saved.length
        ? `${saved.length} saved · ${saved[saved.length - 1]}`
        : "Waiting for a GPS fix.";
}

function saveTelemetry(sender, payload, viewOnly) {
    const row = payload.toString();
    const time = rowTime(row);
    if (!Number.isFinite(time)) {
        return;
    }
    const id = row.split(",", 1)[0];
    // save the row before acknowledging it so the tracker can retry on failure
    try {
        const newest = Math.max(time, ...Object.values(rows).map(rowTime));
        const updated = Object.fromEntries(
            Object.entries({ ...rows, [id]: row }).filter(
                ([, value]) => rowTime(value) > newest - 300000
            )
        );
        localStorage.setItem(storageKey, JSON.stringify(updated));
        rows = updated;
    } catch (error) {
        LATEST.textContent = `Could not save GPS data. ${error.message}`;
        return;
    }
    updateTelemetry();
    if (viewOnly) {
        return;
    }
    sender.publish(ACK_TOPIC, id, { qos: 1, retain: false }, (error) => {
        if (sender === client && error) {
            LATEST.textContent = `Could not acknowledge GPS data. ${error.message}`;
        }
    });
}

DOWNLOAD.addEventListener("click", () => {
    const csv = [CSV_HEADER, ...latestRows(), ""].join("\r\n");
    const url = URL.createObjectURL(new Blob([csv], { type: "text/csv" }));
    const link = document.createElement("a");
    link.href = url;
    link.download = "gps.csv";
    link.click();
    setTimeout(() => URL.revokeObjectURL(url), 1000);
});

/**
 * Load the MQTT client on demand and share the pending download.
 * @returns {Promise<object>} The MQTT.js browser API.
 */
function loadMqtt() {
    if (!library) {
        library = new Promise((resolve, reject) => {
            const SCRIPT = document.createElement("script");
            SCRIPT.src =
                "https://cdn.jsdelivr.net/npm/mqtt@5.16.0/dist/mqtt.min.js";
            SCRIPT.onload = () => resolve(window.mqtt);
            SCRIPT.onerror = () => {
                SCRIPT.remove();
                library = null;
                reject(new Error(
                    "Could not load the MQTT client. " +
                    "Check your internet connection."
                ));
            };
            document.head.append(SCRIPT);
        });
    }
    return library;
}

/**
 * Close the current session and restore offline preview.
 * @param {string} message - Connection status to display.
 * @returns {void}
 */
function disconnect(message) {
    attempt++;
    const PREVIOUS_CLIENT = client;
    client = null;
    commandReady = false;
    PREVIOUS_CLIENT?.end(true);
    SETTINGS.disabled = false;
    byId("toggle").textContent = "Connect";
    STATUS_LINE.textContent = message;
    RESULT.textContent =
        "Offline preview. Connect to the broker to send commands.";
}

const LOOPBACK_HOSTS = ["localhost", "127.0.0.1", "[::1]"];
const LOCAL_BROKER = "ws://127.0.0.1:8002/mqtt";

if (LOOPBACK_HOSTS.includes(location.hostname)) {
    const brokerField = byId("broker");
    const usernameField = byId("username");
    const passwordField = byId("password");
    let configuredBroker = LOCAL_BROKER;
    brokerField.value = LOCAL_BROKER;

    // Only prefill the local profile before the operator edits the form.
    fetch("broker.local.json", { cache: "no-store" })
        .then((response) => response.ok ? response.json() : null)
        .then((login) => {
            if (login && brokerField.value === LOCAL_BROKER &&
                !usernameField.value && !passwordField.value) {
                configuredBroker = login.broker || LOCAL_BROKER;
                brokerField.value = configuredBroker;
                usernameField.value = login.username;
                passwordField.value = login.password;
            }
        }).catch(() => {});

    brokerField.addEventListener("input", () => {
        if (brokerField.value !== configuredBroker) {
            passwordField.value = "";
        }
    });
}

byId("connection").addEventListener("submit", async (event) => {
    event.preventDefault();
    if (SETTINGS.disabled) {
        disconnect("Disconnected");
        return;
    }

    const TOPIC = byId("topic");
    if (!TOPIC.value.trim() || /[+#\0]/.test(TOPIC.value)) {
        TOPIC.setCustomValidity(
            "Enter a command topic without MQTT wildcards."
        );
        TOPIC.reportValidity();
        return;
    }

    const endpoint = new URL(byId("broker").value);
    const localBench = endpoint.protocol === "ws:" &&
        LOOPBACK_HOSTS.includes(location.hostname) && LOOPBACK_HOSTS.includes(endpoint.hostname);
    if (endpoint.protocol !== "wss:" && !localBench) {
        RESULT.textContent = "Use a wss:// broker URL or a loopback ws:// URL for the local bench.";
        return;
    }

    const CURRENT_ATTEMPT = ++attempt;
    SETTINGS.disabled = true;
    byId("toggle").textContent = "Cancel";
    STATUS_LINE.textContent = "Connecting…";
    try {
        const MQTT = await loadMqtt();
        if (CURRENT_ATTEMPT !== attempt) {
            return;
        }
        const broker = endpoint.href;
        const username = byId("username").value;
        const viewOnly = byId("view-only").checked;
        const replyTopic = TOPIC.value.trim() + "/reply";
        storageKey = JSON.stringify(["tracker gps", broker, username]);
        rows = JSON.parse(localStorage.getItem(storageKey) || "{}");
        updateTelemetry();
        const session = MQTT.connect(broker, {
            username: username || undefined,
            password: byId("password").value || undefined,
            reconnectPeriod: 0,
            connectTimeout: 10000,
        });
        client = session;
        session.on("message", (topic, payload) => {
            if (session !== client) {
                return;
            }
            if (topic === replyTopic) {
                RESULT.textContent = `Tracker replied: ${payload.toString()}`;
            } else if (topic === TELEMETRY_TOPIC) {
                saveTelemetry(session, payload, viewOnly);
            }
        });
        session.on("connect", () => {
            if (CURRENT_ATTEMPT !== attempt) {
                return;
            }
            byId("toggle").textContent = "Disconnect";
            STATUS_LINE.textContent = "Connected to " + endpoint.hostname;
            RESULT.textContent = "Subscribing to the tracker…";
            const topics = viewOnly ? [TELEMETRY_TOPIC] : [replyTopic, TELEMETRY_TOPIC];
            session.subscribe(topics, { qos: 1 }, (error, grants) => {
                if (session !== client) {
                    return;
                }
                if (error || grants?.some(({ qos }) => qos >= 128)) {
                    disconnect("Subscription failed. Check the broker permissions.");
                    return;
                }
                commandReady = !viewOnly;
                RESULT.textContent = viewOnly
                    ? "View-only session. Connect as an operator to send commands."
                    : `Ready to publish to ${TOPIC.value.trim()}.`;
            });
        });
        client.on("error", (error) => {
            if (CURRENT_ATTEMPT === attempt) {
                disconnect(`Connection error: ${error.message}`);
            }
        });
        client.on("close", () => {
            if (CURRENT_ATTEMPT === attempt) {
                disconnect(
                    "Connection closed. Check the broker URL and credentials."
                );
            }
        });
    } catch (error) {
        if (CURRENT_ATTEMPT === attempt) {
            disconnect(error.message);
        }
    }
});

byId("topic").addEventListener("input", (event) => {
    event.target.setCustomValidity("");
});

byId("command-buttons").addEventListener("click", (event) => {
    const COMMAND = event.target.dataset.command;
    if (!COMMAND) {
        return;
    }
    if (!client?.connected) {
        RESULT.textContent = `Offline preview · ${COMMAND}`;
        return;
    }
    if (!commandReady) {
        return;
    }
    const SENDER = client;
    const TOPIC = byId("topic").value.trim();
    const sending = `Publishing ${COMMAND}…`;
    RESULT.textContent = sending;
    SENDER.publish(TOPIC, COMMAND, { qos: 1, retain: false }, (error) => {
        if (SENDER !== client) {
            return;
        }
        if (error) {
            RESULT.textContent = `Publish failed: ${error.message}`;
        } else if (RESULT.textContent === sending) {
            RESULT.textContent = `Waiting for the tracker to reply to “${COMMAND}”…`;
        }
    });
});
