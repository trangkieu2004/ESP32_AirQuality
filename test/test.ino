#include <WiFi.h>
#include <WiFiManager.h>
#include <FirebaseESP32.h>
#include <DHT.h>
#include <Preferences.h>
#include <time.h>
#include <HTTPClient.h>      // Thêm thư viện gọi HTTP
#include <ArduinoJson.h>     // Thêm thư viện xử lý JSON
#include "Display.h"
#include "PMS.h"

Adafruit_ST7735 tft = Adafruit_ST7735(TFT_CS, TFT_DC, TFT_RST);

// ================= CONFIG =================
#define FIREBASE_HOST "aiquantrackhongkhi-default-rtdb.asia-southeast1.firebasedatabase.app"
#define FIREBASE_AUTH "1PCuOyMTTIPzH77LikKTcZlLCjgGLVtXaSWiZreo"

#define DHTPIN 15
#define DHTTYPE DHT22
#define GAS_PIN 35

#define PMS_RX 33
#define PMS_TX 32

#define BTN_MODE 26
#define BTN_UP 27
#define BTN_DOWN 14
#define BTN_ENTER 12
#define BUZZER 25

const char* ntpServer = "pool.ntp.org";
const long  gmtOffset_sec = 7 * 3600;

// ================= OBJECT =================
WiFiManager wifiManager;
FirebaseData fbdo;
FirebaseAuth auth;
FirebaseConfig config;
Preferences prefs;

DHT dht(DHTPIN, DHTTYPE);

// PMS7003
HardwareSerial SerialPMS(1);
PMS pms(SerialPMS);
PMS::DATA pmsData;

// ================= DATA =================
float temp = 0, humi = 0, pm25 = 0, gas = 0;
String locationName = "Unknown"; // Biến lưu vị trí

// ================= THRESHOLD =================
float th_temp = 30, th_humi = 70, th_pm25 = 35, th_gas = 1000;

// ================= TIMER =================
unsigned long tSensor, tDisplay, tWiFi, tBuzzer;
unsigned long tCurrent = 0;
unsigned long tHistory = 0;
unsigned long lastLocalChange = 0;

// Firebase upload intervals
static const unsigned long CURRENT_INTERVAL_MS = 10000;  // update /current every 10s for web responsiveness
static const unsigned long HISTORY_INTERVAL_MS  = 60000;  // keep /history at 60s to reduce writes

// ================= STATE =================
enum Screen { MAIN, SETTING };
Screen screen = MAIN;
Screen lastScreen = MAIN;

bool buzzerState = false;
bool firebaseStatus = false;
bool forceRedraw = true;  
bool editMode = false;
bool thresholdChanged = false;
uint8_t cursor = 0;

// ================= SETUP =================
void setup() {
  Serial.begin(115200);

  // 1. Khởi tạo chân I/O
  pinMode(BUZZER, OUTPUT);
  pinMode(BTN_MODE, INPUT_PULLUP);
  pinMode(BTN_UP, INPUT_PULLUP);
  pinMode(BTN_DOWN, INPUT_PULLUP);
  pinMode(BTN_ENTER, INPUT_PULLUP);

  // 2. Khởi tạo và Bật màn hình NGAY LẬP TỨC để báo trạng thái
  TFT_setup();
  tft.fillScreen(ST77XX_BLACK);
  tft.setTextColor(ST7735_WHITE);
  tft.setTextSize(1);
  tft.setCursor(10, 60);
  tft.print("Warming up PMS7003...");

  // 3. Đọc lại ngưỡng cài đặt đã lưu trong bộ nhớ
  loadThreshold();

  // 4. Khởi động Cảm biến
  dht.begin();
  
  SerialPMS.begin(9600, SERIAL_8N1, PMS_RX, PMS_TX);
  Serial.println("Warming up PMS7003...");
  delay(30000); // Đợi 30s
  Serial.println("PMS READY");

  // 5. Kết nối WiFi, Lấy Vị Trí & Hiển thị
  connectWiFi();

  // 6. Cấu hình thời gian và Firebase
  configTime(gmtOffset_sec, 0, ntpServer);

  config.host = FIREBASE_HOST;
  config.signer.tokens.legacy_token = FIREBASE_AUTH;
  Firebase.begin(&config, &auth);
  Firebase.reconnectWiFi(true);

  // Push once immediately so the web doesn't wait up to 60s
  sendCurrentFirebase();
}

// ================= LOOP =================
void loop() {
  unsigned long now = millis();

  // 1. Đọc cảm biến bụi PMS7003 LIÊN TỤC 24/7
  readPMS(); 

  // 2. Đọc cảm biến nhiệt độ DHT22 (2 giây 1 lần)
  static unsigned long tSensorLoop = 0;
  if (now - tSensorLoop > 2000) {
    tSensorLoop = now;
    readSensor();
  }

  // 3. Cập nhật màn hình TFT (1 giây 1 lần)
  if (now - tDisplay > 1000) {
    tDisplay = now;
    updateDisplay();
  }

  // 4. Gửi dữ liệu lên Firebase
  // ===== CURRENT (nhanh để web cập nhật) =====
  if (now - tCurrent > CURRENT_INTERVAL_MS) {
    tCurrent = now;
    sendCurrentFirebase();
  }

  // ===== HISTORY (60 giây) =====
  if (now - tHistory > HISTORY_INTERVAL_MS) {
    tHistory = now;
    sendHistoryFirebase();
  }

  // ===== Lấy threshold (10 giây) =====
  static unsigned long tThreshold = 0;
  if (now - tThreshold > 10000) {
    tThreshold = now;
    getThresholdFromFirebase();
  }

  handleBuzzer();
  handleButtons();

  // ===== GỬI NGƯỠNG LÊN FIREBASE KHI CÓ THAY ĐỔI =====
  if (thresholdChanged && Firebase.ready()) {
    sendThresholdFirebase();
    thresholdChanged = false;
  }
}

// ================= LOCATION =================
void getLocation() {
  if (WiFi.status() == WL_CONNECTED) {
    HTTPClient http;
    http.begin("http://ip-api.com/json/"); // API định vị qua IP
    int httpCode = http.GET();

    if (httpCode > 0) {
      String payload = http.getString();
      DynamicJsonDocument doc(1024);
      DeserializationError error = deserializeJson(doc, payload);

      if (!error) {
        String city = doc["city"].as<String>();
        locationName = city; // Cập nhật biến toàn cục
        Serial.print("Da lay duoc vi tri: ");
        Serial.println(locationName);
      } else {
        locationName = "Loi parse JSON";
      }
    } else {
      locationName = "Khong ket noi API";
    }
    http.end();
  }
}

// ================= DISPLAY =================
void updateDisplay() {
  if (screen != lastScreen) {
    tft.fillScreen(ST77XX_BLACK);
    forceRedraw = true;   
    lastScreen = screen;
  }

  if (screen == MAIN) {
    drawMainScreen(pm25, temp, humi, gas); 
  } else if (screen == SETTING) {
    drawThresholdScreen(); 
  }
}

// ================= PMS =================
void readPMS() {
  if (pms.read(pmsData)) {
    pm25 = pmsData.PM_AE_UG_2_5; 
    Serial.print("✅ Đọc PMS7003 -> PM2.5: ");
    Serial.print(pm25);
    Serial.println(" ug/m3");
  }
}

// ================= SENSOR =================
float readGas() {
  int adc = analogRead(GAS_PIN);
  float v = adc * (3.3 / 4095.0);
  return (v / 3.3) * 2000;
}

void readSensor() {
  float t = dht.readTemperature();
  float h = dht.readHumidity();

  if (!isnan(t)) temp = t;
  if (!isnan(h)) humi = h;

  gas = readGas();
}

// ================= BUZZER =================
void handleBuzzer() {
  if (gas <= th_gas) {
    digitalWrite(BUZZER, LOW);
    return;
  }

  if (millis() - tBuzzer > 300) {
    tBuzzer = millis();
    buzzerState = !buzzerState;
    digitalWrite(BUZZER, buzzerState);
  }
}

// ================= WIFI =================
void connectWiFi() {
  tft.fillScreen(ST77XX_BLACK);
  tft.setCursor(10, 60);
  tft.print("Connecting WiFi...");

  if (!wifiManager.autoConnect("IOT-AIR")) {
    ESP.restart();
  }

  // Lấy vị trí ngay sau khi có WiFi
  tft.fillScreen(ST77XX_BLACK);
  tft.setCursor(10, 50);
  tft.print("Getting location...");
  getLocation();

  // Hiển thị vị trí đo
  tft.fillScreen(ST77XX_BLACK);
  tft.setTextSize(1);
  tft.setCursor(10, 40);
  tft.print("Thiet bi do tai:");
  
  tft.setTextSize(2); // In to tên thành phố lên chút
  tft.setCursor(10, 60);
  tft.print(locationName);
  
  delay(3000); // Dừng 3 giây để người dùng đọc được chữ
  tft.setTextSize(1); // Trả lại kích thước text mặc định
}

// ================= FIREBASE =================
String getTimeString() {
  struct tm timeinfo;
  if (!getLocalTime(&timeinfo)) return "N/A";

  char buffer[25];
  strftime(buffer, sizeof(buffer), "%Y-%m-%d %H:%M:%S", &timeinfo);
  return String(buffer);
}

String getAlert() {
  String s = "";
  if (pm25 > th_pm25) s += "PM2.5 ";
  if (gas > th_gas)  s += "GAS ";
  if (temp > th_temp) s += "TEMP ";
  if (humi > th_humi) s += "HUMI ";
  return s == "" ? "OK" : s;
}

static bool wasAlert = false;

void sendAlertHistory(String alert, String timeNow) {
  bool isAlert = (alert != "OK");

  if (isAlert && !wasAlert) {
    FirebaseJson alertJson;
    alertJson.set("alert", alert);
    alertJson.set("time", timeNow);
    alertJson.set("pm25", pm25);
    alertJson.set("temp", temp);
    alertJson.set("humi", humi);
    alertJson.set("gas", gas);
    alertJson.set("location", locationName); // Đẩy vị trí vào lịch sử cảnh báo

    Firebase.pushJSON(fbdo, "/alert_history", alertJson);
    Serial.println("🚨 Alert NEW saved");
  }
  wasAlert = isAlert;
}

void sendCurrentFirebase() {
  if (WiFi.status() != WL_CONNECTED || !Firebase.ready()) return;

  FirebaseJson json;
  json.set("temp", temp);
  json.set("humi", humi);
  json.set("pm25", pm25);
  json.set("gas", gas);
  json.set("alert", getAlert());
  json.set("wifi", WiFi.RSSI());
  json.set("time", getTimeString());
  json.set("location", locationName); // Cập nhật vị trí hiện tại lên web

  if (Firebase.setJSON(fbdo, "/current", json)) {
    Serial.println("⚡ Current updated (1 min)");
  } else {
    Serial.println("❌ Current FAIL");
  }
}

void sendHistoryFirebase() {
  if (WiFi.status() != WL_CONNECTED || !Firebase.ready()) return;

  String timeNow = getTimeString();
  String alert = getAlert();

  FirebaseJson json;
  json.set("temp", temp);
  json.set("humi", humi);
  json.set("pm25", pm25);
  json.set("gas", gas);
  json.set("time", timeNow);
  json.set("location", locationName);

  if (Firebase.pushJSON(fbdo, "/history", json)) {
    Serial.println("📦 History saved (1 min)");
  } else {
    Serial.println("❌ History FAIL");
  }

  if (alert != "OK") {
    sendAlertHistory(alert, timeNow);
  }
}

void sendThresholdFirebase() {
  if (WiFi.status() != WL_CONNECTED || !Firebase.ready()) return;

  FirebaseJson thJson;
  thJson.set("temp", th_temp);
  thJson.set("humi", th_humi);
  thJson.set("pm25", th_pm25);
  thJson.set("gas", th_gas);

  if (Firebase.setJSON(fbdo, "/threshold", thJson)) {
    Serial.println("✅ Threshold updated to Firebase");
  } else {
    Serial.println("❌ Threshold update FAIL");
  }
}

void getThresholdFromFirebase() {
  if (WiFi.status() != WL_CONNECTED) return;
  if (millis() - lastLocalChange < 5000) return;

  if (Firebase.getJSON(fbdo, "/threshold")) {
    FirebaseJson &json = fbdo.jsonObject();
    FirebaseJsonData result;

    if (json.get(result, "temp")) th_temp = result.to<float>();
    if (json.get(result, "humi")) th_humi = result.to<float>();
    if (json.get(result, "pm25")) th_pm25 = result.to<float>();
    if (json.get(result, "gas")) th_gas = result.to<float>();

    Serial.println("⬇️ Threshold updated from WEB");
  }
}

// ================= BUTTON =================
void handleButtons() {
  static bool lastMode = HIGH;
  static bool lastEnter = HIGH;
  static bool lastUp = HIGH;
  static bool lastDown = HIGH;

  static unsigned long lastDebounce = 0;
  const int debounceDelay = 200;

  bool mode = digitalRead(BTN_MODE);
  bool enter = digitalRead(BTN_ENTER);
  bool up = digitalRead(BTN_UP);
  bool down = digitalRead(BTN_DOWN);

  if (lastMode == HIGH && mode == LOW && millis() - lastDebounce > debounceDelay) {
    screen = (Screen)((screen + 1) % 2);
    lastDebounce = millis();
  }

  if (lastEnter == HIGH && enter == LOW && millis() - lastDebounce > debounceDelay) {
    editMode = !editMode;

    if (!editMode) {
      saveThreshold();             
      thresholdChanged = true;     
      lastLocalChange = millis();  
      Serial.println("Saved to Flash! Waiting to sync...");
    }
    lastDebounce = millis();
  }

  if (screen == SETTING) {
    if (!editMode) {
      if (lastUp == HIGH && up == LOW && millis() - lastDebounce > debounceDelay) {
        cursor = (cursor + 3) % 4;
        lastDebounce = millis();
      }
      if (lastDown == HIGH && down == LOW && millis() - lastDebounce > debounceDelay) {
        cursor = (cursor + 1) % 4;
        lastDebounce = millis();
      }
    } else {
      if (lastUp == HIGH && up == LOW && millis() - lastDebounce > debounceDelay) {
        adjust(1);
        lastDebounce = millis();
      }
      if (lastDown == HIGH && down == LOW && millis() - lastDebounce > debounceDelay) {
        adjust(-1);
        lastDebounce = millis();
      }
    }
  }

  lastMode = mode;
  lastEnter = enter;
  lastUp = up;
  lastDown = down;
}

void adjust(int dir) {
  if (cursor == 0) th_pm25 += dir;
  if (cursor == 1) th_temp += dir * 0.5;
  if (cursor == 2) th_humi += dir;
  if (cursor == 3) th_gas += dir * 50;

  th_temp = constrain(th_temp, 0, 100);
  th_humi = constrain(th_humi, 0, 100);
  th_pm25 = constrain(th_pm25, 0, 500);
  th_gas  = constrain(th_gas, 0, 5000);
}

void saveThreshold() {
  prefs.begin("th", false);
  prefs.putFloat("temp", th_temp);
  prefs.putFloat("humi", th_humi);
  prefs.putFloat("pm25", th_pm25);
  prefs.putFloat("gas", th_gas);
  prefs.end();
}

void loadThreshold() {
  prefs.begin("th", true); 
  th_temp = prefs.getFloat("temp", 30);
  th_humi = prefs.getFloat("humi", 70);
  th_pm25 = prefs.getFloat("pm25", 35);
  th_gas  = prefs.getFloat("gas", 1000);
  prefs.end();
}




