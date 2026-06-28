#include <Arduino.h>
#include <WiFi.h>
#include <ESPAsyncWebServer.h>
#include <AsyncTCP.h>
#include <LittleFS.h>
#include <Wire.h>
#include <Adafruit_GFX.h>
#include <Adafruit_SSD1306.h>
#include <Preferences.h>
#include <qrcode.h>

#ifndef FIRMWARE_VERSION
#define FIRMWARE_VERSION "dev"
#endif

// AP mode credentials for initial setup
#define AP_SSID "XPrinter-Setup"
#define AP_PASS "12345678"

// Boot button (GPIO0 on ESP32-S3 DevKit C-1)
#define BOOT_BUTTON 0
#define RESET_HOLD_MS 20000

// NVRAM keys
#define PREF_NAMESPACE "wificfg"
#define PREF_KEY_SSID "ssid"
#define PREF_KEY_PASS "pass"

// Display Configuration
#define SCREEN_WIDTH 128
#define SCREEN_HEIGHT 32
#define OLED_RESET -1
#define SCREEN_ADDRESS 0x3D
#define TFT_SDA 9
#define TFT_SCL 8

Adafruit_SSD1306 display(SCREEN_WIDTH, SCREEN_HEIGHT, &Wire, OLED_RESET);

// Printer UART Configuration
#define PRINTER_RX 5
#define PRINTER_TX 4
#define PRINTER_RTS 6
#define PRINTER_CTS 7
#define PRINTER_BAUD 115200

HardwareSerial PrinterSerial(1);

// Web Server
AsyncWebServer server(80);

// Fast char-array command buffer
#define CMD_BUF_SIZE 256
char cmdBuf[CMD_BUF_SIZE];
int cmdLen = 0;

String wifiIP = "Disconnected";

// Timing
unsigned long previousMillis = 0;
const long lcdUpdateInterval = 1000;

// Baud tracking
int currentBaud = PRINTER_BAUD;

// BLE module emulation state
const char* bdaddr = "DC0D30026342";
String bdname = "XP-D463B";
String bdpin  = "0000";

bool resetting = false;
unsigned long resetRelease = 0;

bool dataMode = false;

// Device mode: AP for setup, STA for normal operation
enum DeviceMode { MODE_AP_SETUP, MODE_STA_CONNECTED };
DeviceMode deviceMode = MODE_AP_SETUP;

// Printer status tracking
enum PrinterStatus {
  STARTING,
  READY,
  CONNECTED,
  PRINTING,
  PROCESSING,
  ERROR_STATE
};
PrinterStatus printerStatus = STARTING;
unsigned long lastPrintTime = 0;
const unsigned long printingTimeout = 5000;
bool littleFSError = false;
bool wifiError = false;

const char* statusToString(PrinterStatus s) {
  switch (s) {
    case STARTING:   return "Starting";
    case READY:      return "Idle";
    case CONNECTED:  return "Ready";
    case PRINTING:   return "Printing";
    case PROCESSING: return "Processing";
    case ERROR_STATE:return "Error";
    default:         return "Unknown";
  }
}

// Web log
String webLogBuffer = "";
const int MAX_WEB_LOG = 2000;

// Function declarations
void initDisplay();
void showBootLogo();
void initLittleFS();
void initPrinter();
bool connectToWiFi(const char* ssid, const char* pass);
void showConnectingDisplay(const char* ssid);
void startAPMode();
void setupWebServer();
void updateDisplay();
String getStatusJSON();
void processCommand(const char* cmd);
void addWebLog(String message);
void sendPrinter(const char* msg);
void printToSerialPrinter(const uint8_t* data, size_t length);
void clearWiFiCredentials();
bool loadWiFiCredentials(String& ssid, String& pass);
void saveWiFiCredentials(const char* ssid, const char* pass);
void drawQRCode(const char* text, int qrX, int qrY, int qrVersion);

// HTML for AP config page
const char AP_CONFIG_HTML[] PROGMEM = R"rawliteral(
<!DOCTYPE html>
<html>
<head>
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>XPrinter WiFi Setup</title>
<style>
body{font-family:Arial;max-width:400px;margin:20px auto;padding:20px;background:#f5f5f5}
h2{color:#333;text-align:center}
label{font-weight:bold;display:block;margin-top:12px}
input{width:100%;padding:10px;margin:6px 0;box-sizing:border-box;border:1px solid #ccc;border-radius:6px;font-size:16px}
button{width:100%;padding:12px;background:#007aff;color:white;border:none;border-radius:8px;font-size:16px;margin-top:16px;cursor:pointer}
button:hover{background:#0056b3}
.note{color:#666;font-size:14px;margin-top:20px;text-align:center}
</style>
</head>
<body>
<h2>XPrinter WiFi Setup</h2>
<form action="/config" method="POST">
<label>WiFi SSID:</label>
<input type="text" name="ssid" placeholder="Your WiFi network name" required>
<label>WiFi Password:</label>
<input type="password" name="pass" placeholder="Your WiFi password" required>
<button type="submit">Save & Connect</button>
</form>
<p class="note">Device will restart and connect to your WiFi.</p>
</body>
</html>
)rawliteral";

const char AP_SUCCESS_HTML[] PROGMEM = R"rawliteral(
<!DOCTYPE html>
<html>
<head>
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>WiFi Saved</title>
<style>
body{font-family:Arial;max-width:400px;margin:20px auto;padding:20px;text-align:center;background:#f5f5f5}
h2{color:#4CAF50}
p{color:#666}
</style>
</head>
<body>
<h2>WiFi Configured!</h2>
<p>Device is restarting and will connect to your WiFi network.</p>
</body>
</html>
)rawliteral";

// Extract AT command from buffer
const char* extractATCommand(const char* buf, int len) {
  const char* last = NULL;
  for (int i = 0; i < len - 1; i++) {
    if (buf[i] == 'A' && buf[i + 1] == 'T') {
      last = &buf[i];
    }
  }
  return last;
}

void setup() {
  Serial.begin(115200);
  Serial.println("\n--- ESP32 BLE MODULE EMULATOR ---");

  pinMode(BOOT_BUTTON, INPUT_PULLUP);

  initDisplay();
  showBootLogo();
  initLittleFS();
  initPrinter();

  String savedSSID, savedPass;
  bool hasCredentials = loadWiFiCredentials(savedSSID, savedPass);

  if (hasCredentials) {
    Serial.println("Saved WiFi credentials found, connecting...");
    showConnectingDisplay(savedSSID.c_str());
    if (connectToWiFi(savedSSID.c_str(), savedPass.c_str())) {
      deviceMode = MODE_STA_CONNECTED;
      wifiIP = WiFi.localIP().toString();
      Serial.println("WiFi connected: " + wifiIP);
      setupWebServer();
      server.begin();
      Serial.println("Web server started: http://" + wifiIP + "/");
    } else {
      Serial.println("WiFi connection failed, starting AP mode");
      wifiError = true;
      startAPMode();
    }
  } else {
    Serial.println("No saved WiFi credentials, starting AP mode");
    startAPMode();
  }

  addWebLog("BLE Module Emulator Started");
  printerStatus = READY;
}

void loop() {
  unsigned long currentMillis = millis();

  // Boot button hold detection for credential reset
  static unsigned long buttonPressStart = 0;
  static bool buttonHeld = false;

  if (digitalRead(BOOT_BUTTON) == LOW) {
    if (!buttonHeld) {
      buttonPressStart = currentMillis;
      buttonHeld = true;
    }
    if (currentMillis - buttonPressStart >= RESET_HOLD_MS) {
      Serial.println("Boot button held 20s - clearing WiFi credentials");
      clearWiFiCredentials();
      display.clearDisplay();
      display.setTextSize(1);
      display.setTextColor(SSD1306_WHITE);
      display.setCursor(0, 0);
      display.println("WiFi Reset");
      display.setCursor(0, 12);
      display.println("Rebooting...");
      display.display();
      delay(2000);
      ESP.restart();
    }
  } else {
    buttonHeld = false;
  }

  if (resetting) {
    if (millis() < resetRelease) return;
    resetting = false;
  }

  while (PrinterSerial.available()) {
    char c = PrinterSerial.read();

    if (dataMode) {
      PrinterSerial.write((uint8_t)c);
      continue;
    }

    if (c == '\r' || c == '\n') {
      if (cmdLen > 0) {
        Serial.print("RAW BUF [");
        Serial.print(cmdLen);
        Serial.print("]: ");
        for (int i = 0; i < cmdLen; i++) {
          Serial.printf("%02X ", (unsigned char)cmdBuf[i]);
        }
        Serial.println();

        const char* atCmd = extractATCommand(cmdBuf, cmdLen);
        if (atCmd) {
          cmdBuf[cmdLen] = '\0';
          processCommand(atCmd);
        } else {
          Serial.println(">>> NO AT FOUND IN BUFFER");
          addWebLog(">>> NO AT FOUND IN BUFFER");
        }

        cmdLen = 0;
      }
    } else {
      if (cmdLen < CMD_BUF_SIZE - 2) {
        cmdBuf[cmdLen++] = c;
      }
    }
  }

  if (currentMillis - previousMillis >= lcdUpdateInterval) {
    previousMillis = currentMillis;
    updateDisplay();
  }
}

void processCommand(const char* cmd) {
  Serial.printf(">>> PRINTER CMD: %s\n", cmd);
  addWebLog(">>> PRINTER CMD: " + String(cmd));

  if (strcmp(cmd, "AT") == 0) {
    sendPrinter("OK");
    return;
  }

  if (strcmp(cmd, "AT+BDADDR") == 0) {
    char resp[40];
    snprintf(resp, sizeof(resp), "+BDADDR=%s", bdaddr);
    sendPrinter(resp);
    return;
  }

  if (strcmp(cmd, "AT+BDVER") == 0) {
    sendPrinter("+BDVER=9.2.2,FSC-BT826F");
    return;
  }

  if (strncmp(cmd, "AT+BDNAME=", 10) == 0) {
    bdname = cmd + 10;
    sendPrinter("OK");
    return;
  }

  if (strncmp(cmd, "AT+BDPIN=", 9) == 0) {
    bdpin = cmd + 9;
    sendPrinter("OK");
    dataMode = true;
    printerStatus = CONNECTED;
    Serial.println("BLE transparent data mode enabled");
    addWebLog("BLE transparent data mode enabled");
    return;
  }

  if (strcmp(cmd, "AT+MINFO") == 0) {
    return;
  }

  if (strncmp(cmd, "AT+SETUART=", 11) == 0) {
    int newBaud = atoi(cmd + 11);
    PrinterSerial.updateBaudRate(newBaud);
    PrinterSerial.flush();
    currentBaud = newBaud;
    Serial.printf("UART switched to %d\n", newBaud);
    addWebLog("UART switched to " + String(newBaud));
    return;
  }

  if (strcmp(cmd, "AT+RESET") == 0) {
    PrinterSerial.flush();
    Serial.println("Simulated module reboot");
    addWebLog("Simulated module reboot");
    return;
  }

  Serial.printf(">>> UNKNOWN CMD: %s\n", cmd);
  addWebLog(">>> UNKNOWN CMD: " + String(cmd));
}

void sendPrinter(const char* msg) {
  PrinterSerial.write((const uint8_t*)"\r\n\r\n", 4);
  PrinterSerial.write((const uint8_t*)msg, strlen(msg));
  PrinterSerial.write((const uint8_t*)"\r\n", 2);
  PrinterSerial.flush();

  Serial.printf("<<< EMU RESP: %s\n", msg);
  addWebLog("<<< EMU RESP: " + String(msg));
}

void addWebLog(String message) {
  String entry = "[" + String(millis()) + "] " + message + "\n";
  webLogBuffer += entry;
  if (webLogBuffer.length() > MAX_WEB_LOG) {
    webLogBuffer = webLogBuffer.substring(webLogBuffer.length() - MAX_WEB_LOG);
  }
}

void initPrinter() {
  PrinterSerial.begin(PRINTER_BAUD, SERIAL_8N1, PRINTER_RX, PRINTER_TX);

  delay(100);
  const uint8_t bootGarbage[] = {
    0x55, 0x75, 0x44, 0x60, 0x22, 0x41, 0x39, 0x61,
    0x21, 0x23, 0x52, 0x55, 0x55, 0x55, 0x55, 0x55,
    0x55, 0x55, 0x55, 0x55, 0x55, 0x4B, 0x55, 0x75,
    0x55, 0x4B, 0x55, 0x55, 0x4B, 0x55, 0x55, 0x45
  };
  PrinterSerial.write(bootGarbage, sizeof(bootGarbage));
  PrinterSerial.flush();

  Serial.println("Printer UART initialized (BLE module emulation)");
}

void initDisplay() {
  Wire.setPins(TFT_SDA, TFT_SCL);
  Wire.begin();
  display.begin();
  display.setRotation(2);
  display.clearDisplay();
  display.setTextSize(1);
  display.setTextColor(SSD1306_WHITE);
  display.setCursor(0, 0);
  display.println("BLE Emulator");
  display.display();
}

void showBootLogo() {
  display.clearDisplay();
  display.setTextSize(1);
  display.setTextColor(SSD1306_WHITE);

  display.setCursor(0, 0);
  display.println("XPrinter ESP32-S3");

  display.setCursor(0, 10);
  display.println("BLE Module Emulator");

  display.setCursor(0, 24);
  display.print("v");
  display.print(FIRMWARE_VERSION);
  display.print("  booting...");

  display.display();
  delay(1500);
}

void initLittleFS() {
  if (!LittleFS.begin()) {
    Serial.println("LittleFS mount failed");
    littleFSError = true;
    return;
  }
  Serial.println("LittleFS initialized");
}

void clearWiFiCredentials() {
  Preferences prefs;
  prefs.begin(PREF_NAMESPACE, false);
  prefs.clear();
  prefs.end();
  Serial.println("WiFi credentials cleared from NVRAM");
}

bool loadWiFiCredentials(String& ssid, String& pass) {
  Preferences prefs;
  prefs.begin(PREF_NAMESPACE, true);
  ssid = prefs.getString(PREF_KEY_SSID, "");
  pass = prefs.getString(PREF_KEY_PASS, "");
  prefs.end();
  return ssid.length() > 0;
}

void saveWiFiCredentials(const char* ssid, const char* pass) {
  Preferences prefs;
  prefs.begin(PREF_NAMESPACE, false);
  prefs.putString(PREF_KEY_SSID, ssid);
  prefs.putString(PREF_KEY_PASS, pass);
  prefs.end();
  Serial.println("WiFi credentials saved to NVRAM");
}

bool connectToWiFi(const char* ssid, const char* pass) {
  WiFi.mode(WIFI_STA);
  WiFi.begin(ssid, pass);

  int attempts = 0;
  while (WiFi.status() != WL_CONNECTED && attempts < 30) {
    delay(500);
    attempts++;
    Serial.print(".");
  }
  Serial.println();

  return WiFi.status() == WL_CONNECTED;
}

void showConnectingDisplay(const char* ssid) {
  display.clearDisplay();
  display.setTextSize(1);
  display.setTextColor(SSD1306_WHITE);
  display.setCursor(0, 0);
  display.println("Connecting WiFi");
  display.setCursor(0, 12);
  display.print("SSID: ");
  display.println(ssid);
  display.display();
}

void startAPMode() {
  deviceMode = MODE_AP_SETUP;

  WiFi.mode(WIFI_AP);
  WiFi.softAP(AP_SSID, AP_PASS);
  wifiIP = WiFi.softAPIP().toString();

  Serial.println("AP mode started");
  Serial.println("SSID: " + String(AP_SSID));
  Serial.println("IP: " + wifiIP);

  setupWebServer();
  server.begin();
  addWebLog("AP Mode: " + wifiIP);
}

void drawQRCode(const char* text, int qrX, int qrY, int qrVersion) {
  QRCode qrcode;
  uint8_t qrcodeData[qrcode_getBufferSize(qrVersion)];
  qrcode_initText(&qrcode, qrcodeData, qrVersion, ECC_LOW, text);

  for (uint8_t y = 0; y < qrcode.size; y++) {
    for (uint8_t x = 0; x < qrcode.size; x++) {
      if (qrcode_getModule(&qrcode, x, y)) {
        display.drawPixel(qrX + x, qrY + y, SSD1306_WHITE);
      }
    }
  }
}

void updateDisplay() {
  if (littleFSError || wifiError) {
    printerStatus = ERROR_STATE;
  } else if (printerStatus == PRINTING && (millis() - lastPrintTime > printingTimeout)) {
    printerStatus = dataMode ? CONNECTED : READY;
  }

  display.clearDisplay();
  display.setTextSize(1);
  display.setTextColor(SSD1306_WHITE);

  if (deviceMode == MODE_AP_SETUP) {
    String qrText = "WIFI:S:" + String(AP_SSID) + ";T:WPA;P:" + String(AP_PASS) + ";;";
    drawQRCode(qrText.c_str(), 0, 3, 2);

    display.setCursor(28, 0);
    display.println("AP Setup Mode");
    display.setCursor(28, 12);
    display.println(AP_SSID);
    display.setCursor(28, 23);
    display.println(wifiIP);
  } else {
    String qrText = "http://" + wifiIP + "/";
    drawQRCode(qrText.c_str(), 0, 3, 2);

    display.setCursor(28, 0);
    if (WiFi.status() == WL_CONNECTED) {
      display.print(wifiIP);
    } else {
      display.print("WiFi Offline");
    }

    display.setCursor(28, 12);
    display.print("Status: ");
    display.print(statusToString(printerStatus));

    display.setCursor(28, 23);
    display.print("v");
    display.print(FIRMWARE_VERSION);
  }

  display.display();
}

void setupWebServer() {
  server.on("/", HTTP_GET, [](AsyncWebServerRequest *request){
    if (deviceMode == MODE_AP_SETUP) {
      request->send(200, "text/html", AP_CONFIG_HTML);
      return;
    }
    if (LittleFS.exists("/index.html")) {
      request->send(LittleFS, "/index.html", "text/html");
    } else {
      request->send(200, "text/plain", "XPrinter BLE Module Emulator");
    }
  });

  server.on("/config", HTTP_POST, [](AsyncWebServerRequest *request){
    if (deviceMode != MODE_AP_SETUP) {
      request->send(403, "text/plain", "Not in setup mode");
      return;
    }
    if (request->hasParam("ssid", true) && request->hasParam("pass", true)) {
      String ssid = request->getParam("ssid", true)->value();
      String pass = request->getParam("pass", true)->value();
      saveWiFiCredentials(ssid.c_str(), pass.c_str());
      request->send(200, "text/html", AP_SUCCESS_HTML);
      delay(1000);
      ESP.restart();
    } else {
      request->send(400, "text/plain", "Missing ssid or pass");
    }
  });

  server.on("/status", HTTP_GET, [](AsyncWebServerRequest *request){
    request->send(200, "application/json", getStatusJSON());
  });

  server.on("/logs", HTTP_GET, [](AsyncWebServerRequest *request){
    request->send(200, "text/plain", webLogBuffer);
  });

  server.on("/log", HTTP_POST, [](AsyncWebServerRequest *request){
    if (request->hasParam("msg", true)) {
      String msg = request->getParam("msg", true)->value();
      addWebLog("WEB: " + msg);
      request->send(200, "text/plain", "OK");
    } else {
      request->send(400, "text/plain", "Missing msg parameter");
    }
  });

  server.on("/print", HTTP_POST, [](AsyncWebServerRequest *request){
    request->send(200, "text/plain", "Print successful");
  }, NULL, [](AsyncWebServerRequest *request, uint8_t *data, size_t len, size_t index, size_t total) {
    printToSerialPrinter(data, len);
  });

  server.serveStatic("/", LittleFS, "/");
}

String getStatusJSON() {
  String json = "{";
  json += "\"wifi\":\"";
  json += (WiFi.status() == WL_CONNECTED) ? "connected" : "disconnected";
  json += "\",";
  json += "\"ip\":\"" + wifiIP + "\",";
  json += "\"mode\":\"" + String(deviceMode == MODE_AP_SETUP ? "setup" : "station") + "\",";
  json += "\"baud\":";
  json += String(currentBaud);
  json += ",";
  json += "\"status\":\"";
  json += statusToString(printerStatus);
  json += "\",";
  json += "\"printer\":\"";
  json += (printerStatus == CONNECTED || printerStatus == PRINTING) ? "connected" : "disconnected";
  json += "\",";
  json += "\"printerName\":\"";
  json += bdname;
  json += "\"";
  json += "}";
  return json;
}

void printToSerialPrinter(const uint8_t* data, size_t length) {
  printerStatus = PRINTING;
  lastPrintTime = millis();
  PrinterSerial.write(data, length);
  Serial.printf("Printed %d bytes to serial printer\n", length);
  addWebLog("Printed " + String(length) + " bytes to serial printer");
}
