#include <Arduino.h>
#include <esp_now.h>
#include <WiFi.h>
#include <Adafruit_BMP280.h>
#include <AHTxx.h>
#include <Wire.h>
#include <Preferences.h>
#include <WiFiUdp.h>
#include <esp_wifi.h>  





/////////////////////////////////////////////////////////////
// IMPORTANT: Set your sensor ID here (1, 2, 3) = 2,3,4 on display
const uint8_t SENSOR_ID = 1;  // Change this for each sensor!
/////////////////////////////////////////////////////////////






const char* ssid = "SandPRanch";
const char* pass = "F1mbulW1nter";

AHTxx aht(AHTXX_ADDRESS_X38, AHT2x_SENSOR);
const uint8_t I2C_ADDR = 0x76;
Adafruit_BMP280 bmp;
// LED configuration
#define NUM_LEDS 1
#define PIN_DATA 48

float temp, hum, presread;
bool sensorsInitialized = false;

// Function to safely initialize/reinitialize sensors
bool initializeSensors() {
  Serial.println("Initializing sensors...");
  
  // Try to initialize AHT20
  if (!aht.begin()) {
    Serial.println("ERROR: AHT20 sensor not found!");
    return false;
  }
  delay(50);
  
  // Try to read AHT20
  float ahtTemp = aht.readTemperature();
  float ahtHum = aht.readHumidity(AHTXX_USE_READ_DATA);
  
  if (isnan(ahtTemp) || isnan(ahtHum)) {
    Serial.println("ERROR: AHT20 read returned NaN!");
    return false;
  }
  
  temp = ahtTemp;
  hum = ahtHum;
  
  // Try to initialize BMP280
  if (!bmp.begin()) {
    Serial.println("ERROR: BMP280 sensor not found!");
    return false;
  }
  
  bmp.setSampling(Adafruit_BMP280::MODE_FORCED,
                  Adafruit_BMP280::SAMPLING_X2,
                  Adafruit_BMP280::SAMPLING_X16,
                  Adafruit_BMP280::FILTER_X16,
                  Adafruit_BMP280::STANDBY_MS_500);
  
!bmp.takeForcedMeasurement();

  
  presread = bmp.readPressure() / 100.0F;
  

  
  Serial.printf("✓ Sensors OK - Temp: %.2f°C, Hum: %.2f%%, Pres: %.2fhPa\n", temp, hum, presread);
  sensorsInitialized = true;
  return true;
}


static uint8_t espnow_pmk[16] = {0x2B, 0x7E, 0x15, 0x16, 0x28, 0xAE, 0xD2, 0xA6,
                                  0xAB, 0xF7, 0x15, 0x88, 0x09, 0xCF, 0x4F, 0x3C};
static uint8_t espnow_lmk[16] = {0x33, 0x44, 0x55, 0x66, 0x77, 0x88, 0x99, 0xAA,
                                  0xBB, 0xCC, 0xDD, 0xEE, 0xFF, 0x00, 0x11, 0x22};
uint8_t receiverMAC[6] = {0x98, 0xA3, 0x16, 0xE4, 0x06, 0xD4}; // seantempLVGL MAC

bool credentialRequestPending = false;
bool receivedCredentials = false;

// GPIO pins
const int BUTTON_PIN = 1;

// Broadcast MAC for ESP-NOW
uint8_t broadcastMAC[] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};

// WiFi credential message structure
typedef struct {
  char ssid[32];
  char password[64];
  uint8_t magic[4];
} wifi_credentials_t;

// Credential request message structure
typedef struct {
  uint8_t magic[4];  // Magic bytes: 0xDE, 0xAD, 0xBE, 0xEF
} credential_request_t;

// UDP slider values from receiver
typedef struct {
  float sliderAvg;
  float sliderGust;
  uint8_t magic[4];  // Magic bytes: 0xAB, 0xCD, 0xEF, 0x12
} slider_values_t;

// Preferences for storing WiFi credentials
Preferences preferences;

// WiFi UDP for sending/receiving data
WiFiUDP udp;
const uint16_t UDP_PORT = 4210;

// State variables
bool hasWiFiCredentials = false;
bool wifiConnected = false;
bool listeningMode = false;
unsigned long ledBlinkTime = 0;
bool ledState = false;
unsigned long lastCredentialRequest = 0;
const unsigned long CREDENTIAL_REQUEST_INTERVAL = 5000;
unsigned long greenLedTime = 0;
bool showingGreenLed = false;
unsigned long dataSentTime = 0;
bool waitingForTransmit = false;

#define every(interval) \
    static uint32_t __every__##interval = millis(); \
    if (millis() - __every__##interval >= interval && (__every__##interval = millis()))

// Structure to send via UDP with sensor ID
typedef struct {
  uint8_t sensor_id;
  float temp;
  float hum;
  float pres;
  uint8_t magic[4];  // Magic bytes: 0x54, 0x45, 0x4D, 0x50 ("TEMP")
} temp_sensor_payload_t;

void OnDataSent(const esp_now_send_info_t *tx_info, esp_now_send_status_t status) {
  // Callback for transmission status
}

void onESPNowRecv(const esp_now_recv_info_t *info, const uint8_t *data, int len) {
  if (len == sizeof(wifi_credentials_t)) {
    wifi_credentials_t creds;
    memcpy(&creds, data, sizeof(creds));
    
    // Verify magic bytes
    if (creds.magic[0] == 0xCA && creds.magic[1] == 0xFE &&
        creds.magic[2] == 0xBA && creds.magic[3] == 0xBE) {
      
      Serial.println("Received WiFi credentials!");
      Serial.printf("SSID: %s\n", creds.ssid);
      
      // Save to preferences
      preferences.begin("wifi", false);
      preferences.putString("ssid", String(creds.ssid));
      preferences.putString("password", String(creds.password));
      preferences.putBool("hasCredentials", true);
      preferences.end();
      
      // Store receiver MAC
      memcpy(receiverMAC, info->src_addr, 6);
      
      receivedCredentials = true;
      hasWiFiCredentials = true;
      listeningMode = false;

      
      Serial.println("Credentials saved, restarting...");
      delay(1000);
      ESP.restart();
    }
  }
}

bool connectToWiFi() {

  WiFi.mode(WIFI_STA);
  WiFi.setTxPower(WIFI_POWER_8_5dBm);
  WiFi.begin(ssid, pass);

  

  while (WiFi.status() != WL_CONNECTED && millis() < 30000) {
    delay(500);
    Serial.print(".");

  }
  
  if (WiFi.status() == WL_CONNECTED) {
    Serial.println("\nWiFi connected!");
    Serial.printf("IP: %s\n", WiFi.localIP().toString().c_str());
    wifiConnected = true;
    
    // Start UDP listener
    udp.begin(UDP_PORT);
    Serial.printf("UDP listener started on port %d\n", UDP_PORT);
    
    return true;
  } else {
    Serial.println("\nWiFi connection failed!");
    return false;
  }
}

void sendCredentialRequest() {
  credential_request_t request;
  request.magic[0] = 0xDE;
  request.magic[1] = 0xAD;
  request.magic[2] = 0xBE;
  request.magic[3] = 0xEF;
  
  Serial.println("Sending credential request across all channels...");
  
  // Scan all channels to find the receiver
  for (int channel = 1; channel <= 11; channel++) {
    WiFi.setChannel(channel);
    delay(50);
    
    if (esp_now_is_peer_exist(receiverMAC)) {
      esp_now_del_peer(receiverMAC);
    }
    
    esp_now_peer_info_t peerInfo = {};
    memcpy(peerInfo.peer_addr, receiverMAC, 6);
    peerInfo.channel = channel;
    peerInfo.encrypt = false;
    peerInfo.ifidx = WIFI_IF_STA;
    
    if (esp_now_add_peer(&peerInfo) == ESP_OK) {
      for (int i = 0; i < 3; i++) {
        esp_now_send(receiverMAC, (uint8_t *)&request, sizeof(request));
        delay(50);
      }
    }
    delay(50);
  }
  
  Serial.println("Credential request sent");
}

void enterListeningMode() {
  listeningMode = true;
  Serial.println("Entering ESP-NOW listening mode...");
  
  WiFi.mode(WIFI_STA);
  WiFi.disconnect();
  
  if (esp_now_init() != ESP_OK) {
    Serial.println("Error initializing ESP-NOW");
    return;
  }
  
  esp_now_register_recv_cb(onESPNowRecv);
  
  Serial.println("Listening for WiFi credentials...");
  credentialRequestPending = true;
}

void gotosleep();
void gotosleep() {
  Serial.println("Going to sleep...");
      // Disconnect WiFi to save power
      WiFi.disconnect(true);
      WiFi.mode(WIFI_OFF);
      
      esp_sleep_enable_timer_wakeup(60 * 1000000ULL);  
      esp_deep_sleep_start();
}

void sendDataViaUDP() {
  if (!wifiConnected || WiFi.status() != WL_CONNECTED) {
    return;
  }
  
  temp_sensor_payload_t payload;
  payload.sensor_id = SENSOR_ID;
  payload.temp = temp;
  payload.hum = hum;
  payload.pres = presread;
  payload.magic[0] = 0x54;  // 'T'
  payload.magic[1] = 0x45;  // 'E'
  payload.magic[2] = 0x4D;  // 'M'
  payload.magic[3] = 0x50;  // 'P'
  
  IPAddress displayIP(192, 168, 4, 122);

  for (int i = 0; i < 10; i++) {
      udp.beginPacket(displayIP, UDP_PORT);
      udp.write((uint8_t *)&payload, sizeof(payload));
      udp.endPacket();
      delay(50);
  }

  Serial.printf("Sensor %d: Sent temp=%.2f, hum=%.2f, pres=%.2f via UDP\n", 
                SENSOR_ID, temp, hum, presread);
}

bool connected = false;

void setup() {
  Serial.begin(115200);
  //delay(100);  // Short delay for serial
  
  Serial.printf("\n=== Temperature Sensor ID: %d ===\n", SENSOR_ID);
  
  // Initialize I2C and sensors
  Wire.begin();
  
  // Initialize sensors with error checking
  if (!initializeSensors()) {
    Serial.println("FATAL: Sensor initialization failed in setup()!");
    // Stay in listening mode if sensors fail
    gotosleep();
    return;
  }
  

  
  
  // Try to connect to WiFi
  if (!connectToWiFi()) {
    Serial.println("No valid WiFi credentials, entering listening mode");
    gotosleep();
    // Don't sleep in pairing mode - stay awake
    return;
  }
  
  // If we got here, we have WiFi - send data and go to sleep
  Serial.println("WiFi connected, sending data...");
}

void loop() {
  
  // Normal operation mode: send data and sleep
  if (!connected && WiFi.status() == WL_CONNECTED) {
    connected = true;
        delay(100);

      // Send data immediately
      sendDataViaUDP();
      dataSentTime = millis();
      waitingForTransmit = true;
    } 
    
    if (waitingForTransmit && (millis() - dataSentTime >= 2000)) {
      // 2 seconds have passed, proceed with sleep
      Serial.println("Data sent, entering deep sleep for 60 seconds...");
            WiFi.disconnect(true);
      WiFi.mode(WIFI_OFF);
      
        esp_sleep_enable_timer_wakeup((60 * 1000000ULL) - (millis() * 1000ULL));  
        esp_deep_sleep_start();
    }
  
  
  // If WiFi connection failed, try again
  if (WiFi.status() != WL_CONNECTED) {
    gotosleep();
  }
}