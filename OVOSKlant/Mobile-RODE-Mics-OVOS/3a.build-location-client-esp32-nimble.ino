// Find3 ESP32-WROOM-32 Location Client - WiFi only
//
// Gebruikt alleen WiFi-netwerk RSSI voor locatiebepaling.
// BLE is weggelaten: advertising intervals van consumer devices zijn onbetrouwbaar
// (MAC-randomisatie iOS/Android, 5-15s intervals) → geen stabiele vingerafdruk.
//
// Gedrag:
// - Bij opstart: automatisch tracking elke TRACKING_INTERVAL ms
// - Typ een kamernaam in de Serial Monitor → ESP32 start leermode voor die kamer
//   Voorbeeld: "kantoor" + Enter → 10 samples opslaan
//   Als tracking net bezig is, wacht het netjes af
//
// Arduino IDE: Selecteer "ESP32 Dev Module" als board (NIET ESP32S3)

#include <WiFi.h>
#include <HTTPClient.h>
#include <ArduinoJson.h>

// ============================================================================
// Configuration — pas deze waarden aan
// ============================================================================

const char* SERVER_URL    = "http://192.168.5.26:8080";  // Go server (niet dashboard op 8000)
const char* DEVICE_NAME   = "esp32_wroom_32";
const char* FAMILY_NAME   = "esp32";
const char* WIFI_SSID     = "Sandbox";
const char* WIFI_PASSWORD = "k8@trialfouten77";

const int   LEARNING_SAMPLES  = 10;
const unsigned long TRACKING_INTERVAL = 30000;
const unsigned long SEND_DELAY        = 1000;

// ============================================================================
// Globals
// ============================================================================

unsigned long lastTrackingRun = 0;
bool          isTracking      = false;  // voorkomt dat leermode start midden in een tracking-scan
String        pendingRoom     = "";    // ingetypte kamernaam wacht hier als tracking bezig is

// ============================================================================
// Setup
// ============================================================================

void setup() {
  Serial.begin(115200);
  delay(1000);
  WiFi.persistent(false);  // voorkom flash-writes bij elke connect/disconnect

  Serial.println("[Find3] ESP32 Location Client (NimBLE)");

  // WiFi verbinden bij opstart zodat leermode direct klaar is
  connectToWiFi();

  Serial.println("[Klaar] Typ een kamernaam in Serial Monitor + Enter om te leren");
  Serial.println("[Klaar] Voorbeeld: kantoor  of  woonkamer  of  keuken");
  Serial.println("[Klaar] Auto-tracking elke 30s — leermode wacht als tracking bezig is");
}

// ============================================================================
// Loop
// ============================================================================

void loop() {
  unsigned long now = millis();

  // Lees kamernaam uit Serial Monitor (typ naam + Enter)
  if (Serial.available()) {
    String input = Serial.readStringUntil('\n');
    input.trim();
    if (input.length() > 0) {
      if (isTracking) {
        // Tracking is bezig — sla op, voer uit zodra tracking klaar is
        pendingRoom = input;
        Serial.printf("[Leren] '%s' ontvangen — wacht tot tracking klaar is...\n", input.c_str());
      } else {
        Serial.printf("\n[Leren] Start voor kamer '%s'\n", input.c_str());
        runLearningMode(input);
        lastTrackingRun = millis();  // reset tracking timer na leren
        Serial.println("");
      }
    }
  }

  // Voer uitgestelde leermode uit zodra tracking klaar is
  if (!isTracking && pendingRoom.length() > 0) {
    String room = pendingRoom;
    pendingRoom = "";
    Serial.printf("\n[Leren] Tracking klaar — nu leren voor '%s'\n", room.c_str());
    runLearningMode(room);
    lastTrackingRun = millis();
    Serial.println("");
  }

  // Auto-tracking op interval (alleen als niet aan het leren)
  if (!isTracking && pendingRoom.length() == 0 && (now - lastTrackingRun >= TRACKING_INTERVAL)) {
    lastTrackingRun = now;
    Serial.println("\n[Tracking] Auto-scan");
    runTrackingMode();
    Serial.println("");
  }

  delay(10);
}

// ============================================================================
// Learning Mode
// ============================================================================

void runLearningMode(String room) {
  Serial.printf("[Leren] %d samples voor kamer '%s'\n", LEARNING_SAMPLES, room.c_str());
  int ok = 0;
  for (int i = 1; i <= LEARNING_SAMPLES; i++) {
    Serial.printf("[Leren] Sample %d/%d\n", i, LEARNING_SAMPLES);
    JsonDocument data = collectSensorData();
    data["location"] = room.c_str();  // Go server: location veld (alleen bij leren)
    if (sendToServer(data)) ok++;
    if (i < LEARNING_SAMPLES) delay(SEND_DELAY);
  }
  Serial.printf("[Leren] Klaar %d/%d voor '%s'\n", ok, LEARNING_SAMPLES, room.c_str());
}

// ============================================================================
// Tracking Mode
// ============================================================================

void runTrackingMode() {
  isTracking = true;
  if (WiFi.status() != WL_CONNECTED) connectToWiFi();
  if (WiFi.status() != WL_CONNECTED) {
    Serial.println("[Tracking] Geen WiFi");
    isTracking = false;
    return;
  }
  JsonDocument sensorData = collectSensorData();
  // POST /data (zonder location): slaat tracking sample op in DB → zichtbaar in dashboard
  sendToServer(sensorData);
  // POST /predict: classificeert op basis van geleerd model
  if (!getPrediction(sensorData)) {
    Serial.println("[Tracking] Classificatie mislukt (nog niet genoeg leerdata?)");
  }
  isTracking = false;
}

// ============================================================================
// Sensor Data
// ============================================================================

JsonDocument collectSensorData() {
  JsonDocument doc;
  doc["device"]    = DEVICE_NAME;   // Go server: volledige veldnamen
  doc["family"]    = FAMILY_NAME;
  doc["timestamp"] = millis();
  // Go server verwacht flat signals map: {"wifi-mac": rssi}
  JsonObject signals = doc["signals"].to<JsonObject>();
  scanWiFiNetworks(signals);
  return doc;
}

// ============================================================================
// WiFi Scan
// ============================================================================

void scanWiFiNetworks(JsonObject& signals) {
  // ESP32 hardware coexistence: WiFi + BLE tegelijk is ondersteund (stable)
  int n = WiFi.scanNetworks(false, true);
  Serial.printf("[WiFi] %d netwerken gevonden\n", n);
  for (int i = 0; i < n && i < 50; i++) {
    String mac = WiFi.BSSIDstr(i);
    mac.toLowerCase();
    // Go server formaat: flat map met "wifi-" prefix
    signals["wifi-" + mac] = WiFi.RSSI(i);
  }
  WiFi.scanDelete();
}

// ============================================================================
// WiFi Connect
// ============================================================================

void connectToWiFi() {
  if (WiFi.status() == WL_CONNECTED) return;

  WiFi.mode(WIFI_STA);
  WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
  Serial.print("[WiFi] Verbinden");

  while (WiFi.status() != WL_CONNECTED) {
    delay(500);
    Serial.print(".");
  }

  Serial.println();
  Serial.print("[WiFi] IP: ");
  Serial.println(WiFi.localIP());
}

// ============================================================================
// Send to Server
// ============================================================================

boolean sendToServer(JsonDocument& data) {
  if (WiFi.status() != WL_CONNECTED) connectToWiFi();
  if (WiFi.status() != WL_CONNECTED) return false;

  String payload;
  serializeJson(data, payload);
  HTTPClient http;
  http.setTimeout(5000);
  http.begin(String(SERVER_URL) + "/data");  // Find3: POST /data
  http.addHeader("Content-Type", "application/json");
  int code = http.POST(payload);
  http.end();
  if (code == 200) { Serial.println("[HTTP] OK"); return true; }
  Serial.printf("[HTTP] Fout: %d\n", code);
  return false;
}

// ============================================================================
// Get Prediction
// ============================================================================

boolean getPrediction(JsonDocument& sensorData) {
  if (WiFi.status() != WL_CONNECTED) return false;

  String payload;
  serializeJson(sensorData, payload);
  HTTPClient http;
  http.setTimeout(5000);
  http.begin(String(SERVER_URL) + "/predict");  // Go server: POST /predict
  http.addHeader("Content-Type", "application/json");
  int code = http.POST(payload);

  if (code == 200) {
    String body = http.getString();
    http.end();
    JsonDocument pred;
    deserializeJson(pred, body);
    if (pred["success"] == true) {
      // Go server response: {"success":true,"predictions":[{"room":"kantoor","probability":0.85}]}
      JsonArray predictions = pred["predictions"].as<JsonArray>();
      if (predictions.size() == 0) {
        Serial.println("[Predict] Geen voorspellingen (eerst leren!)");
        return false;
      }
      for (int i = 0; i < (int)predictions.size() && i < 3; i++) {
        Serial.printf("[Predict] %d. %s %.4f\n",
          i + 1,
          predictions[i]["room"].as<const char*>(),
          predictions[i]["probability"].as<float>());
      }
      return true;
    }
    Serial.println("[Predict] success=false");
    return false;
  }
  http.end();
  Serial.printf("[Predict] Fout: %d\n", code);
  return false;
}
