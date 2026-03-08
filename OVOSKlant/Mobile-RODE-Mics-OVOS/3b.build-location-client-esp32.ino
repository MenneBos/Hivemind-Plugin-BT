/*
 * Find3 ESP32-S3 Location Client
 * 
 * Gedrag:
 * - Bij opstart: automatisch tracking mode (herhaalt elke TRACKING_INTERVAL ms)
 * - Boot button (GPIO 0): start learning mode
 *     → 10 WiFi scans + 10 BLE scans, gecombineerd per sample
 *     → Na voltooiing keert het terug naar tracking mode
 * 
 * Hardware:
 * - ESP32-S3 met WiFi en BLE
 * - Boot button: GPIO 0 → Learning mode
 * - Optioneel: LED op GPIO 2 voor statusweergave
 * 
 * Installatie:
 * 1. Installeer ESP32 board in Arduino IDE
 * 2. Selecteer "ESP32S3 Dev Module" als board
 * 3. Upload deze sketch
 */

#include <WiFi.h>
#include <HTTPClient.h>
#include <ArduinoJson.h>
#include <BLEDevice.h>
#include <BLEScan.h>
#include <BLEUtils.h>

// ============================================================================
// Configuration
// ============================================================================

// Server configuration0
const char* SERVER_URL = "http://192.168.5.23:8000";  // Change to your server IP
const char* DEVICE_NAME = "esp32s3_living_room";        // Change device name
const char* FAMILY_NAME = "esp";                       // Change family name
const char* ROOM_NAME = "living room";                  // Change room name for learning

// WiFi configuration (optional, for WiFi scanning)
const char* WIFI_SSID = "your_ssid";     // Change to your WiFi SSID (optional)
const char* WIFI_PASSWORD = "your_pass"; // Change to your WiFi password (optional)

// Pin configuration
const int BUTTON_LEARN = 0;   // Boot button - Learning mode
const int LED_PIN = 2;        // Status LED (optional)

// Learning configuration
const int LEARNING_SAMPLES = 10;       // Samples per leersessie (WiFi + BLE per sample)
const int SCAN_TIME = 2;               // WiFi scan tijd in seconden
const int BLE_SCAN_TIME = 2;           // BLE scan tijd in seconden
const int SEND_DELAY = 1000;           // Delay tussen samples (ms)
const unsigned long TRACKING_INTERVAL = 30000;  // Auto-tracking interval (ms)

// ============================================================================
// Global Variables
// ============================================================================

HTTPClient http;
BLEScan* pBLEScan;
unsigned long lastButtonPress = 0;
unsigned long lastTrackingRun = 0;
const unsigned long debounceDelay = 500;

struct SignalData {
  String mac;
  int rssi;
};

// ============================================================================
// Setup
// ============================================================================

void setup() {
  Serial.begin(115200);
  delay(1000);
  
  // Initialize pins
  pinMode(BUTTON_LEARN, INPUT_PULLUP);
  pinMode(LED_PIN, OUTPUT);
  
  // LED startup sequence
  digitalWrite(LED_PIN, LOW);
  delay(100);
  digitalWrite(LED_PIN, HIGH);
  delay(100);
  digitalWrite(LED_PIN, LOW);
  
  // Print banner
  Serial.println("");
  Serial.println("╔════════════════════════════════════════════════════════════╗");
  Serial.println("║       Find3 ESP32-S3 Location Client                       ║");
  Serial.println("╚════════════════════════════════════════════════════════════╝");
  Serial.println("");
  
  // Initialize WiFi
  Serial.println("[WiFi] Connecting to network...");
  connectToWiFi();
  
  // Initialize BLE
  Serial.println("[BLE] Initializing BLE...");
  BLEDevice::init("");
  pBLEScan = BLEDevice::getScan();
  pBLEScan->setActiveScan(true);
  Serial.println("[BLE] BLE initialized");
  
  // Print instructions
  Serial.println("");
  Serial.println("╔════════════════════════════════════════════════════════════╗");
  Serial.println("║                      Instructies                           ║");
  Serial.println("╠════════════════════════════════════════════════════════════╣");
  Serial.println("║ Boot button (GPIO 0): Learning Mode                        ║");
  Serial.println("║   → 10 WiFi + 10 BLE samples voor kamer: " + String(ROOM_NAME));
  Serial.println("║                                                            ║");
  Serial.println("║ Automatisch: Tracking Mode elke 30 seconden               ║");
  Serial.println("║   → Scan + voorspelling naar server sturen                ║");
  Serial.println("╚════════════════════════════════════════════════════════════╝");
  Serial.println("");
  Serial.println("[Start] Auto-tracking gestart...");
  
  delay(2000);
}

// ============================================================================
// Main Loop
// ============================================================================

void loop() {
  unsigned long currentTime = millis();

  // Boot button: start learning mode
  if (digitalRead(BUTTON_LEARN) == LOW && (currentTime - lastButtonPress) > debounceDelay) {
    lastButtonPress = currentTime;
    Serial.println("");
    Serial.println("╔════════════════════════════════════════════════════════════╗");
    Serial.println("║              Learning Mode Gestart                         ║");
    Serial.println("╚════════════════════════════════════════════════════════════╝");
    runLearningMode();
    lastTrackingRun = millis();  // reset tracking timer na leersessie
    Serial.println("");
  }

  // Auto-tracking: run op interval
  if (currentTime - lastTrackingRun >= TRACKING_INTERVAL) {
    lastTrackingRun = currentTime;
    Serial.println("");
    Serial.println("╔════════════════════════════════════════════════════════════╗");
    Serial.println("║              Auto Tracking                                  ║");
    Serial.println("╚════════════════════════════════════════════════════════════╝");
    runTrackingMode();
    Serial.println("");
  }

  delay(10);
}

// ============================================================================
// Learning Mode
// ============================================================================

void runLearningMode() {
  Serial.printf("[Leren] Kamer: %s — %d samples (WiFi + BLE per sample)\n", ROOM_NAME, LEARNING_SAMPLES);
  Serial.println("");

  int successes = 0;

  for (int i = 1; i <= LEARNING_SAMPLES; i++) {
    Serial.printf("[Leren] Sample %d/%d\n", i, LEARNING_SAMPLES);

    // Collect WiFi + BLE data
    JsonDocument data = collectSensorData();
    data["location"] = ROOM_NAME;

    if (sendToServer(data)) {
      Serial.println("[Leren] ✓ Sample verstuurd");
      successes++;
    } else {
      Serial.println("[Leren] ✗ Versturen mislukt");
    }

    if (i < LEARNING_SAMPLES) {
      delay(SEND_DELAY);
    }
  }

  Serial.println("");
  Serial.printf("[Leren] ✓ Klaar! %d/%d samples verstuurd voor '%s'\n", successes, LEARNING_SAMPLES, ROOM_NAME);
  Serial.println("");
  blinkLED(3);  // 3 blinks = klaar
}

// ============================================================================
// Tracking Mode
// ============================================================================

void runTrackingMode() {
  Serial.println("[Tracking] Signalen scannen...");

  JsonDocument sensorData = collectSensorData();

  if (sendToServer(sensorData)) {
    Serial.println("[Tracking] ✓ Data verstuurd");
    if (getPrediction(sensorData)) {
      Serial.println("[Tracking] ✓ Voorspelling ontvangen");
    } else {
      Serial.println("[Tracking] ✗ Geen voorspelling ontvangen");
    }
  } else {
    Serial.println("[Tracking] ✗ Versturen naar server mislukt");
  }

  Serial.println("");
  blinkLED(2);  // 2 blinks = tracking klaar
}

// ============================================================================
// Sensor Data Collection
// ============================================================================

JsonDocument collectSensorData() {
  JsonDocument doc;
  
  // Device info
  doc["device"] = DEVICE_NAME;
  doc["family"] = FAMILY_NAME;
  doc["timestamp"] = millis();
  
  // Scan WiFi networks
  JsonObject signals = doc["signals"].to<JsonObject>();
  scanWiFiNetworks(signals);
  
  // Scan BLE devices
  scanBLEDevices(signals);
  
  return doc;
}

// ============================================================================
// WiFi Scanning
// ============================================================================

void scanWiFiNetworks(JsonObject& signals) {
  Serial.println("[WiFi] Scanning networks...");
  
  // Set WiFi to station mode if not already
  if (WiFi.getMode() != WIFI_STA) {
    WiFi.mode(WIFI_STA);
    WiFi.disconnect();  // Turn off WiFi AP
  }
  
  // Perform scan
  int networks = WiFi.scanNetworks(false, true);  // Async, passive scan
  
  if (networks > 0) {
    Serial.printf("[WiFi] Found %d networks\n", networks);
    
    for (int i = 0; i < networks && i < 50; i++) {  // Limit to 50 networks
      String mac = WiFi.BSSIDstr(i);
      int rssi = WiFi.RSSI(i);
      
      // Create unique key
      String key = "wifi-" + mac;
      key.toLowerCase();
      
      // Add to signals
      signals[key] = rssi;
      
      Serial.printf("  [%2d] %s RSSI: %d dBm\n", i + 1, mac.c_str(), rssi);
    }
  } else {
    Serial.println("[WiFi] No networks found");
  }
  
  WiFi.scanDelete();
}

// ============================================================================
// BLE Scanning
// ============================================================================

void scanBLEDevices(JsonObject& signals) {
  Serial.println("[BLE] Scanning BLE devices...");
  
  // Perform BLE scan
  BLEScanResults* results = pBLEScan->start(BLE_SCAN_TIME, false);
  
  int count = results->getCount();
  
  if (count > 0) {
    Serial.printf("[BLE] Found %d devices\n", count);
    
    for (int i = 0; i < count && i < 50; i++) {  // Limit to 50 devices
      BLEAdvertisedDevice device = results->getDevice(i);
      String address = device.getAddress().toString().c_str();
      int rssi = device.getRSSI();
      
      // Create unique key
      String key = "ble-" + address;
      key.toLowerCase();
      
      // Add to signals
      signals[key] = rssi;
      
      Serial.printf("  [%2d] %s RSSI: %d dBm\n", i + 1, address.c_str(), rssi);
    }
  } else {
    Serial.println("[BLE] No devices found");
  }
  
  pBLEScan->clearResults();
}

// ============================================================================
// WiFi Connection
// ============================================================================

void connectToWiFi() {
  Serial.printf("[WiFi] SSID: %s\n", WIFI_SSID);
  
  WiFi.mode(WIFI_STA);
  WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
  
  int attempts = 0;
  const int maxAttempts = 20;
  
  while (WiFi.status() != WL_CONNECTED && attempts < maxAttempts) {
    delay(500);
    Serial.print(".");
    attempts++;
  }
  
  Serial.println("");
  
  if (WiFi.status() == WL_CONNECTED) {
    Serial.print("[WiFi] ✓ Connected! IP: ");
    Serial.println(WiFi.localIP());
  } else {
    Serial.println("[WiFi] ✗ Failed to connect (will retry later)");
  }
}

// ============================================================================
// Server Communication
// ============================================================================

boolean sendToServer(JsonDocument& data) {
  // Ensure WiFi is connected
  if (WiFi.status() != WL_CONNECTED) {
    Serial.println("[HTTP] WiFi not connected, reconnecting...");
    connectToWiFi();
    if (WiFi.status() != WL_CONNECTED) {
      Serial.println("[HTTP] ✗ Still no WiFi connection");
      return false;
    }
  }
  
  // Prepare JSON payload
  String payload;
  serializeJson(data, payload);
  
  Serial.println("[HTTP] Sending data to server...");
  Serial.printf("[HTTP] Server: %s/api/data\n", SERVER_URL);
  Serial.printf("[HTTP] Payload: %s\n", payload.c_str());
  
  // Send POST request
  http.begin(String(SERVER_URL) + "/api/data");
  http.addHeader("Content-Type", "application/json");
  
  int httpResponseCode = http.POST(payload);
  
  // Check response
  if (httpResponseCode == 200) {
    String response = http.getString();
    Serial.printf("[HTTP] ✓ Response (%d): %s\n", httpResponseCode, response.c_str());
    http.end();
    return true;
  } else {
    Serial.printf("[HTTP] ✗ Error code: %d\n", httpResponseCode);
    String response = http.getString();
    Serial.printf("[HTTP] Response: %s\n", response.c_str());
    http.end();
    return false;
  }
}

boolean getPrediction(JsonDocument& sensorData) {
  // Ensure WiFi is connected
  if (WiFi.status() != WL_CONNECTED) {
    Serial.println("[HTTP] WiFi not connected");
    return false;
  }
  
  // Prepare prediction request
  JsonDocument doc;
  doc["device"] = DEVICE_NAME;
  doc["family"] = FAMILY_NAME;
  doc["signals"] = sensorData["signals"];
  
  String payload;
  serializeJson(doc, payload);
  
  Serial.println("[HTTP] Sending prediction request...");
  Serial.printf("[HTTP] Server: %s/api/predict\n", SERVER_URL);
  
  // Send POST request
  http.begin(String(SERVER_URL) + "/api/predict");
  http.addHeader("Content-Type", "application/json");
  
  int httpResponseCode = http.POST(payload);
  
  // Check response
  if (httpResponseCode == 200) {
    String response = http.getString();
    Serial.printf("[HTTP] ✓ Prediction received (%d)\n", httpResponseCode);
    
    // Parse response
    JsonDocument predDoc;
    deserializeJson(predDoc, response);
    
    if (predDoc["success"] == true) {
      JsonArray predictions = predDoc["predictions"].as<JsonArray>();
      
      if (predictions.size() > 0) {
        Serial.println("");
        Serial.println("╔════════════════════════════════════════════════════════════╗");
        Serial.println("║              Room Predictions                              ║");
        Serial.println("╠════════════════════════════════════════════════════════════╣");
        
        for (int i = 0; i < predictions.size() && i < 5; i++) {
          String room = predictions[i]["room"].as<String>();
          float probability = predictions[i]["probability"].as<float>();
          
          Serial.printf("║ %d. %-45s %5.1f%% ║\n", 
                       i + 1, 
                       room.c_str(), 
                       probability * 100);
        }
        
        Serial.println("╚════════════════════════════════════════════════════════════╝");
      }
      
      http.end();
      return true;
    }
  } else {
    Serial.printf("[HTTP] ✗ Error code: %d\n", httpResponseCode);
  }
  
  http.end();
  return false;
}

// ============================================================================
// LED Feedback
// ============================================================================

void blinkLED(int times) {
  for (int i = 0; i < times; i++) {
    digitalWrite(LED_PIN, HIGH);
    delay(100);
    digitalWrite(LED_PIN, LOW);
    delay(100);
  }
}

/*
 * ============================================================================
 * SETUP INSTRUCTIONS
 * ============================================================================
 * 
 * 1. Arduino IDE Setup:
 *    - Install "ESP32" board package via Board Manager
 *    - Select "ESP32S3 Dev Module" as the board
 *    - Install required libraries:
 *      - ArduinoJson by Benoit Blanchon (5.13.5+)
 *    
 * 2. Configuration:
 *    - Change SERVER_URL to your server IP address
 *    - Change WIFI_SSID and WIFI_PASSWORD
 *    - Change DEVICE_NAME to something unique
 *    - Change FAMILY_NAME (e.g., "home")
 *    - Change ROOM_NAME for learning phase
 *    
 * 3. Hardware:
 *    - Boot button op GPIO 0 (ingebouwd op de meeste ESP32-S3 boards)
 *    - Optioneel: LED op GPIO 2
 *    
 * 4. Gebruik:
 *    - Bij opstart: automatisch tracking elke 30 seconden
 *    - Boot button indrukken: start leersessie (10 samples WiFi + BLE)
 *    - Monitor via Serial (115200 baud)
 *    
 * 5. Leerfase:
 *    - Zet ROOM_NAME op de kamer die je wilt leren
 *    - Plaats de ESP32 in die kamer
 *    - Druk de boot button in → 10 samples worden verstuurd
 *    - Herhaal voor elke kamer
 *    - Wacht tot de server het model heeft getraind
 *    
 * 6. Trackingfase:
 *    - Automatisch actief bij opstart
 *    - Scan + voorspelling elke TRACKING_INTERVAL milliseconden
 *    - Bekijk voorspellingen in de Serial monitor
 */