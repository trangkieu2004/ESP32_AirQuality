#include <WiFi.h>
#include <WiFiManager.h>
#include <FirebaseESP32.h>
#include <DHT.h>
#include <Preferences.h>
#include <time.h>
#include <HTTPClient.h>      
#include <ArduinoJson.h>     
bool webBuzzerOn = true;
#include "Display.h"
#include <PMS.h>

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

#define RL 10.0       
#define RO_CLEAN_AIR_FACTOR 0.64  
float R0 = 10.0;     

const char* ntpServer = "pool.ntp.org";
const long  gmtOffset_sec = 7 * 3600; 

// ================= OBJECT =================
WiFiManager wifiManager;

FirebaseData fbdo; 
FirebaseAuth auth;
FirebaseConfig config;
Preferences prefs;

// === KHẮC PHỤC LỖI TRÀN RAM: DÙNG DUY NHẤT 1 BIẾN JSON TÁI SỬ DỤNG ===
FirebaseJson fbJson; 

DHT dht(DHTPIN, DHTTYPE);

HardwareSerial SerialPMS(1);
PMS pms(SerialPMS);
PMS::DATA pmsData;

// ================= DATA =================
float temp = 0, humi = 0, pm25 = 0, gas = 0;
String locationName = "Unknown";

// ================= THRESHOLD =================
float th_temp = 30, th_humi = 70, th_pm25 = 35, th_gas = 1000;
bool buzzerGlobalMute = false; // TRUE = Tắt còi hoàn toàn, FALSE = Bật còi bình thường

// ================= TIMER & STATE =================
unsigned long tSensor = 0, tDisplay = 0, tBuzzer = 0;

// Gửi Firebase theo chu kỳ như bản gốc của bạn (Có so le 30s để chống tắc nghẽn)
unsigned long tCurrent = 0;           
unsigned long tHistory = 30000;       
unsigned long tThreshold = 5000;      
unsigned long lastLocalChange = 0;
bool isOffline = false; // Biến cờ hiệu quản lý trạng thái Offline/Online

// === THÊM BIẾN CHO MÀN HÌNH INFO ===
float max_temp = -99.0;
float max_pm25 = -1.0;
int currentDay = -1;

enum Screen { MAIN, INFO, SETTING };
Screen screen = MAIN;
Screen lastScreen = MAIN;

bool buzzerState = false;
bool forceRedraw = true;  
bool editMode = false;
bool thresholdChanged = false;
uint8_t cursor = 0;

// --- BIẾN CHO TÍNH NĂNG MỞ RỘNG ---
bool isScreenSleeping = false;
unsigned long lastActivityTime = 0;
const unsigned long SLEEP_TIMEOUT = 5 * 60 * 1000UL; 

unsigned long snoozeUntil = 0;
const unsigned long SNOOZE_DURATION = 10 * 60 * 1000UL; 

bool isUpPressed = false;
unsigned long upPressStartTime = 0;
bool showSyncingText = false;
unsigned long hideSyncingTextTime = 0;

float getResistance();
void connectWiFi();

// ================= HÀM VẼ UI KHỞI ĐỘNG =================
void drawBootUI_Init() {
  tft.fillScreen(ST77XX_BLACK);
  tft.drawRoundRect(0, 0, 128, 128, 5, ST77XX_CYAN); 
  tft.fillRoundRect(2, 2, 124, 24, 4, 0x001F); 
  tft.fillRect(2, 15, 124, 11, 0x001F); 
  tft.setTextColor(ST77XX_WHITE); 
  tft.setTextSize(1);
  String title = "IOT AIR MONITOR";
  int16_t x1, y1; uint16_t w, h;
  tft.getTextBounds(title, 0, 0, &x1, &y1, &w, &h);
  tft.setCursor(64 - (w / 2), 10);
  tft.print(title);
}

void updateProgress(String taskName, int percent, String statusText) {
  static String lastTask = "";
  if (taskName != lastTask) {
    tft.fillRect(4, 35, 120, 15, ST77XX_BLACK); 
    tft.setTextColor(0x07FF);
    tft.setTextSize(1);
    int16_t x1, y1; uint16_t w, h;
    tft.getTextBounds(taskName, 0, 0, &x1, &y1, &w, &h);
    tft.setCursor(64 - (w / 2), 38);
    tft.print(taskName);
    lastTask = taskName;
  }
  tft.drawRoundRect(14, 58, 100, 14, 4, ST77XX_WHITE);
  tft.fillRect(16, 60, 96, 10, ST77XX_BLACK); 
  if (percent > 0) {
    int fillW = percent * 96 / 100;
    uint16_t barColor = (percent < 80) ? 0xFD20 : 0x07E0; 
    tft.fillRoundRect(16, 60, fillW, 10, 2, barColor);
  }
  tft.fillRect(4, 82, 120, 15, ST77XX_BLACK);
  tft.setTextColor(0xFFE0); 
  int16_t x1, y1; uint16_t w, h;
  tft.getTextBounds(statusText, 0, 0, &x1, &y1, &w, &h);
  tft.setCursor(64 - (w / 2), 85);
  tft.print(statusText);
}

// ================= SETUP =================
void setup() {
  Serial.begin(115200);

  pinMode(BUZZER, OUTPUT);
  pinMode(BTN_MODE, INPUT_PULLUP);
  pinMode(BTN_UP, INPUT_PULLUP);
  pinMode(BTN_DOWN, INPUT_PULLUP);
  pinMode(BTN_ENTER, INPUT_PULLUP);

  TFT_setup();
  drawBootUI_Init();
  loadThreshold();
  dht.begin();
  SerialPMS.begin(9600, SERIAL_8N1, PMS_RX, PMS_TX);

  unsigned long startWarmup = millis();
  int totalTime = 30; 
  int lastSec = -1;
  while (millis() - startWarmup < totalTime * 1000) {
    int secLeft = totalTime - ((millis() - startWarmup) / 1000);
    if (secLeft != lastSec) {
      lastSec = secLeft;
      int percent = (totalTime - secLeft) * 100 / totalTime;
      updateProgress("Warming up PMS7003", percent, String(secLeft) + " sec left");
    }
    delay(10);
  }

  float rs_sum = 0;
  for (int i = 1; i <= 50; i++) {
    float r = getResistance();
    rs_sum += r;
    int percent = i * 2; 
    updateProgress("Calibrating MQ2", percent, String(percent) + " %");
    delay(500);
  }
  R0 = (rs_sum / 50.0) / RO_CLEAN_AIR_FACTOR;

  updateProgress("Connecting WiFi...", 10, "Waiting...");
  connectWiFi(); 
  
  // === KHỞI TẠO MẠNG & FIREBASE THEO TRẠNG THÁI ONLINE/OFFLINE ===
  if (WiFi.status() == WL_CONNECTED) {
    isOffline = false; // Báo hiệu ĐANG ONLINE
    configTime(gmtOffset_sec, 0, ntpServer);
    
    config.host = FIREBASE_HOST;
    config.signer.tokens.legacy_token = FIREBASE_AUTH;
    
    fbdo.setBSSLBufferSize(2048, 1024);
    fbdo.setResponseSize(1024);

    Firebase.begin(&config, &auth);
    Firebase.reconnectWiFi(true);
  } else {
    isOffline = true; // Báo hiệu ĐANG OFFLINE
    WiFi.disconnect(true);
  }
  // ==============================================================

  tft.fillScreen(ST77XX_BLACK);
  forceRedraw = true;
  lastActivityTime = millis();
}

// ================= LOOP =================
void loop() {
  unsigned long now = millis();
  readPMS(); 

  static unsigned long tSensorLoop = 0;
  if (now - tSensorLoop > 2000) {
    tSensorLoop = now;
    readSensor();

    // === LOGIC LƯU KỶ LỤC (Đã sửa lại chuẩn cú pháp và check Offline) ===
    struct tm timeinfo;
    if (!isOffline && getLocalTime(&timeinfo, 0)) {
      if (currentDay != timeinfo.tm_mday) {
        currentDay = timeinfo.tm_mday; // Lưu lại số ngày
        max_temp = temp; // Sang ngày mới thì reset lại kỷ lục
        max_pm25 = pm25;
      } else {
        if (temp > max_temp) max_temp = temp;
        if (pm25 > max_pm25) max_pm25 = pm25;
      }
    }
    // ====================================================================
  }

  if (showSyncingText && now > hideSyncingTextTime) {
    showSyncingText = false;
    forceRedraw = true; 
  }

  bool hasAlert = (gas > th_gas || pm25 > th_pm25);
  if (hasAlert) {
    if (isScreenSleeping) {
      isScreenSleeping = false;
      forceRedraw = true;
      lastActivityTime = millis();
    }
  } else {
    if (!isScreenSleeping && (now - lastActivityTime > SLEEP_TIMEOUT)) {
      isScreenSleeping = true;
      tft.fillScreen(ST77XX_BLACK);
    }
  }

  if (now - tDisplay > 1000) {
    tDisplay = now;
    updateDisplay();
  }

  // --- FIREBASE GỬI ĐỊNH KỲ NHƯ BẢN GỐC ---
  if (now - tCurrent > 60000) {
    tCurrent = now;
    sendCurrentFirebase();
  }

  if (now - tHistory > 60000) {
    tHistory = now;
    sendHistoryFirebase();
  }

  if (now - tThreshold > 10000) {
    tThreshold = now;
    getThresholdFromFirebase();
  }

  handleBuzzer();
  handleButtons();

  if (thresholdChanged && Firebase.ready()) {
    sendThresholdFirebase();
    thresholdChanged = false;
  }
}

// ================= SENSOR =================
float getResistance() {
  int adc = analogRead(GAS_PIN);
  float voltage = adc * (3.3 / 4095.0);
  if (voltage <= 0.01) return 0; 
  return (5.0 - voltage) / voltage * RL; 
}

float readGas() {
  float rs = getResistance();
  if (rs <= 0) return 400.0;
  float ratio = rs / R0;
  float ppm = 110.47 * pow(ratio, -2.862);
  if (ppm < 400.0) ppm = 400.0;
  return ppm;
}

void readSensor() {
  float t = dht.readTemperature();
  float h = dht.readHumidity();
  if (!isnan(t)) temp = t;
  if (!isnan(h)) humi = h;
  gas = readGas();
}

void readPMS() {
  // Chỉ cho phép thư viện xử lý khi UART đã nhận đủ ít nhất 1 gói tin (32 bytes)
  if (SerialPMS.available() >= 32) {
    // Vì dữ liệu đã có sẵn trong RAM, hàm read() sẽ "chộp" lấy ngay lập tức mà không hề bị đứng chờ
    if (pms.read(pmsData)) { 
      pm25 = pmsData.PM_AE_UG_2_5; 
    }
  }
}

// ================= DISPLAY =================
void updateDisplay() {
  if (isScreenSleeping) return; 

  static float last_pm25 = -1, last_temp = -1, last_humi = -1, last_gas = -1;
  static uint8_t last_cursor = 255;
  static bool last_editMode = false;
  static float last_th[4] = {-1, -1, -1, -1};
  static bool last_snoozeState = false;

  bool currentSnoozeState = (millis() < snoozeUntil);

  if (screen != lastScreen) {
    tft.fillScreen(ST77XX_BLACK);
    forceRedraw = true;   
    lastScreen = screen;
  }

  if (screen == MAIN) {
    bool valueChanged = (fabs(pm25 - last_pm25) >= 1.0 || 
                         fabs(temp - last_temp) >= 0.5 || 
                         fabs(humi - last_humi) >= 1.0 || 
                         fabs(gas - last_gas) >= 2.0);

    bool showMuteIcon = currentSnoozeState || buzzerGlobalMute;

    if (forceRedraw || valueChanged || currentSnoozeState != last_snoozeState || showSyncingText) {
      drawMainScreen(pm25, temp, humi, gas); 

      if (showSyncingText) {
        tft.fillRect(1, 1, 80, 12, ST77XX_BLACK); 
        tft.setTextColor(0xFFE0); 
        tft.setTextSize(1);
        tft.setCursor(2, 2);
        tft.print("Syncing..");
      }

      // ============ VẼ ICON LOA MUTE BỊ GẠCH CHÉO ============
      int mx = 4, my = 18; // Tọa độ góc trái, ngay dưới dòng kẻ AQI
      if (showMuteIcon) {
        tft.fillRect(mx, my, 16, 16, ST77XX_BLACK); // Dọn nền
        // 1. Vẽ thân loa (Màu xám)
        tft.fillRect(mx + 2, my + 5, 3, 4, 0x7BEF); 
        tft.fillTriangle(mx + 5, my + 5, mx + 9, my + 1, mx + 9, my + 13, 0x7BEF);
        // 2. Vẽ 2 đường gạch chéo nét dày (Màu Đỏ)
        tft.drawLine(mx, my + 2, mx + 12, my + 14, 0xF800); 
        tft.drawLine(mx + 1, my + 2, mx + 13, my + 14, 0xF800);
        tft.drawLine(mx, my + 14, mx + 12, my + 2, 0xF800); 
        tft.drawLine(mx + 1, my + 14, mx + 13, my + 2, 0xF800);
      } else if (last_snoozeState && !forceRedraw) {
        // Xóa icon loa khi thời gian Mute kết thúc
        tft.fillRect(mx, my, 16, 16, ST77XX_BLACK);
      }
      // ========================================================

      last_pm25 = pm25; last_temp = temp; last_humi = humi; last_gas = gas;
      last_snoozeState = currentSnoozeState;
      forceRedraw = false;
    }
    // === CHÈN THÊM LUỒNG CHO MÀN HÌNH INFO VÀO ĐÂY ===
  } else if (screen == INFO) {
    drawInfoScreen();
    if (forceRedraw) forceRedraw = false;
  // =================================================

  } else if (screen == SETTING) {
    static bool last_webBuzzerOn = true; // Thêm biến tĩnh để theo dõi còi cũ
    if (forceRedraw || cursor != last_cursor || editMode != last_editMode ||
        th_pm25 != last_th[0] || th_temp != last_th[1] || th_humi != last_th[2] || th_gas != last_th[3]) {
      drawThresholdScreen(); 
      last_webBuzzerOn = webBuzzerOn; // Cập nhật lại trạng thái còi cũ
      last_cursor = cursor; last_editMode = editMode;
      last_th[0] = th_pm25; last_th[1] = th_temp; last_th[2] = th_humi; last_th[3] = th_gas;
      forceRedraw = false;
    }
  }
}

// ================= WIFI & LOCATION =================
void connectWiFi() {
  bool isConnected = false;

  while (!isConnected) {
    wifiManager.setConfigPortalTimeout(60); // Chờ tối đa 60 giây
    
    // Nếu kết nối thành công, thoát vòng lặp để đi tiếp
    if (wifiManager.autoConnect("IOT-AIR")) {
      isConnected = true;
      break; 
    }

    // ========================================================
    // NẾU HẾT 60 GIÂY MÀ KHÔNG KẾT NỐI ĐƯỢC -> VẼ MÀN HÌNH HỎI
    // ========================================================
    tft.fillScreen(ST77XX_BLACK);
    
    // 1. Vẽ thanh Header (Nền đỏ, chữ trắng to)
    tft.fillRect(0, 0, 128, 28, 0xF800); 
    tft.setTextColor(ST77XX_WHITE);
    tft.setTextSize(2); 
    // Chữ TIMEOUT (7 ký tự x 12px = 84px) -> Căn giữa: (128-84)/2 = 22
    tft.setCursor(22, 7); 
    tft.print("TIMEOUT");

    // 2. Dòng thông báo phụ
    tft.setTextColor(0xFD20); // Màu vàng cam (Orange)
    tft.setTextSize(1);
    String sub = "No WiFi signal!";
    int16_t x1, y1; uint16_t w, h;
    tft.getTextBounds(sub, 0, 0, &x1, &y1, &w, &h);
    tft.setCursor(64 - (w / 2), 35);
    tft.print(sub);

    // 3. Khối Nút bấm UP (Màu xanh lá - Báo hiệu tích cực/Thử lại)
    tft.fillRoundRect(14, 55, 100, 26, 4, 0x07E0); // Nền xanh lá
    tft.setTextColor(ST77XX_BLACK); // Chữ đen trên nền xanh cho dễ đọc
    tft.setCursor(26, 64);
    tft.print("[UP] THU LAI");

    // 4. Khối Nút bấm DOWN (Màu xám tối - Báo hiệu bỏ qua/Offline)
    tft.fillRoundRect(14, 88, 100, 26, 4, 0x39E7); // Nền xám
    tft.setTextColor(ST77XX_WHITE); // Chữ trắng
    tft.setCursor(20, 97);
    tft.print("[DWN] OFFLINE");

    // ========================================================
    // Vòng lặp vô tận chờ người dùng bấm phím (GIỮ NGUYÊN)
    // ========================================================
    bool choiceMade = false;
    bool retry = false;
    while (!choiceMade) {
      if (digitalRead(BTN_UP) == LOW) {
        retry = true;
        choiceMade = true;
        while(digitalRead(BTN_UP) == LOW) delay(10); // Chống dội phím
      }
      if (digitalRead(BTN_DOWN) == LOW) {
        retry = false;
        choiceMade = true;
        while(digitalRead(BTN_DOWN) == LOW) delay(10); // Chống dội phím
      }
      delay(50);
    }

    // Xử lý lựa chọn của người dùng
    if (!retry) {
      // Người dùng chọn phím DOWN (Bỏ qua)
      Serial.println("❌ Nguoi dung chon bo qua WiFi. Chuyen sang OFFLINE.");
      locationName = "Offline Mode";
      
      // Vẽ lại giao diện Boot để mạch chạy tiếp đồng bộ
      tft.fillScreen(ST77XX_BLACK);
      drawBootUI_Init(); 
      updateProgress("WiFi Timeout", 100, "Running Offline...");
      delay(1500);
      return; // Thoát hẳn hàm để chạy tiếp setup()
      
    } else {
      // Người dùng chọn phím UP (Thử lại)
      Serial.println("🔄 Nguoi dung chon thu ket noi lai WiFi...");
      tft.fillScreen(ST77XX_BLACK);
      drawBootUI_Init(); // Vẽ lại giao diện khởi động
      updateProgress("Connecting WiFi...", 10, "Retrying...");
      // Vòng lặp while(!isConnected) sẽ quay lại từ đầu!
    }
  }

  // ========================================================
  // NẾU KẾT NỐI WIFI THÀNH CÔNG THÌ CHẠY ĐOẠN DƯỚI ĐÂY
  // ========================================================
  WiFi.setSleep(false); // CHỐNG RỚT MẠNG KHI CHIP NGỦ

  updateProgress("Connecting WiFi...", 50, "Connected!");
  delay(800);
  updateProgress("Device Location", 75, "Fetching API...");
  
  if (WiFi.status() == WL_CONNECTED) {
    HTTPClient http;
    http.begin("http://ip-api.com/json/?fields=status,city,district"); 
    int httpCode = http.GET();
    if (httpCode > 0) {
      String payload = http.getString();
      DynamicJsonDocument doc(1024);
      DeserializationError error = deserializeJson(doc, payload);
      if (!error) {
        String city = doc["city"].as<String>();
        String district = doc["district"].as<String>();
        if (district != "null" && district.length() > 0) locationName = district + ", " + city;
        else locationName = city;
      }
    }
    http.end();
  }
  
  updateProgress("Device Location", 100, "Success!");
  delay(800); 

  tft.fillRect(4, 30, 120, 94, ST77XX_BLACK); 
  tft.setTextColor(0x07E0); 
  tft.setTextSize(1);
  String txt1 = "YOUR LOCATION";
  int16_t x1, y1; uint16_t w, h;
  tft.getTextBounds(txt1, 0, 0, &x1, &y1, &w, &h);
  tft.setCursor(64 - (w / 2), 40);
  tft.print(txt1);

  tft.drawLine(20, 52, 108, 52, ST77XX_WHITE); 

  if (locationName.length() <= 10) {
    tft.setTextSize(2); 
    tft.setTextColor(0x07FF); 
  } else {
    tft.setTextSize(1); 
    tft.setTextColor(0xFFE0); 
  }
  
  tft.getTextBounds(locationName, 0, 0, &x1, &y1, &w, &h);
  int cx = 64 - (w / 2);
  if (cx < 0) cx = 0; 
  tft.setCursor(cx, 75);
  tft.print(locationName);
  delay(3500); 
}


// ================= FIREBASE =================
String getTimeString() {
  if (isOffline) return "Offline"; // Chặn ngay nếu offline
  
  struct tm timeinfo;
  if (!getLocalTime(&timeinfo, 0)) return "N/A"; 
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
    fbJson.clear(); // Xóa rác ô nhớ
    fbJson.set("alert", alert);
    fbJson.set("time", timeNow);
    fbJson.set("pm25", pm25);
    fbJson.set("temp", temp);
    fbJson.set("humi", humi);
    fbJson.set("gas", gas);
    fbJson.set("location", locationName);
    
    if (Firebase.pushJSON(fbdo, "/alert_history", fbJson)) {
      Serial.println("🚨 [FB] Alert Saved");
    }
  }
  wasAlert = isAlert;
}

static int firebaseErrorCount = 0; 

void sendCurrentFirebase() {
  // Chặn đứng ngay từ cửa nếu đang ở chế độ Offline hoặc mất sóng
  if (isOffline || WiFi.status() != WL_CONNECTED || !Firebase.ready()) return;
  
  fbJson.clear(); 
  fbJson.set("temp", temp);
  fbJson.set("humi", humi);
  fbJson.set("pm25", pm25);
  fbJson.set("gas", gas);
  fbJson.set("alert", getAlert());
  fbJson.set("wifi", WiFi.RSSI());
  fbJson.set("time", getTimeString());
  fbJson.set("location", locationName); 
  
  if (Firebase.setJSON(fbdo, "/current", fbJson)) {
    Serial.println("⚡ [FB] Current: OK");
    firebaseErrorCount = 0; // Nếu gửi thành công, reset bộ đếm lỗi về 0
  } else {
    Serial.println(fbdo.errorReason());
    firebaseErrorCount++; // Nếu gửi thất bại, tăng bộ đếm lỗi
    
    // === TỰ ĐỘNG KHỞI ĐỘNG LẠI SAU 3 LẦN LỖI ===
    if (firebaseErrorCount >= 3) {
      Serial.println("Quá nhiều lỗi, tiến hành tự động khởi động lại mạch...");
      delay(1000);
      ESP.restart(); // Lệnh này tương đương với việc rút điện ra cắm lại!
    }
  }
  fbdo.clear();
}

void sendHistoryFirebase() {
  // Chặn đứng ngay từ cửa nếu đang ở chế độ Offline
  if (isOffline || WiFi.status() != WL_CONNECTED || !Firebase.ready()) return;

  String timeNow = getTimeString();
  String alert = getAlert();
  
  fbJson.clear(); // Tái sử dụng ô nhớ
  fbJson.set("temp", temp);
  fbJson.set("humi", humi);
  fbJson.set("pm25", pm25);
  fbJson.set("gas", gas);
  fbJson.set("time", timeNow);
  fbJson.set("location", locationName);
  
  if (Firebase.pushJSON(fbdo, "/history", fbJson)) {
    Serial.println("📦 [FB] History: OK");
  } else {
    Serial.println(fbdo.errorReason());
  }
  
  if (alert != "OK") sendAlertHistory(alert, timeNow);
}

void sendThresholdFirebase() {
  // Chặn đứng ngay từ cửa nếu đang ở chế độ Offline
  if (isOffline || WiFi.status() != WL_CONNECTED || !Firebase.ready()) return;

  fbJson.clear();
  fbJson.set("temp", th_temp);
  fbJson.set("humi", th_humi);
  fbJson.set("pm25", th_pm25);
  fbJson.set("gas", th_gas);
  fbJson.set("buzzer_mute", buzzerGlobalMute); 
  Firebase.setJSON(fbdo, "/threshold", fbJson);
}

void getThresholdFromFirebase() {
  // Chặn đứng ngay từ cửa nếu đang ở chế độ Offline
  if (isOffline || WiFi.status() != WL_CONNECTED || !Firebase.ready()) return;
  if (millis() - lastLocalChange < 5000) return;
  
  if (Firebase.getJSON(fbdo, "/threshold")) {
    FirebaseJson &json = fbdo.jsonObject();
    FirebaseJsonData result;
    if (json.get(result, "temp")) th_temp = result.to<float>();
    if (json.get(result, "humi")) th_humi = result.to<float>();
    if (json.get(result, "pm25")) th_pm25 = result.to<float>();
    if (json.get(result, "gas")) th_gas = result.to<float>();
    if (json.get(result, "buzzer_mute")) {
      bool oldMute = buzzerGlobalMute;
      buzzerGlobalMute = result.to<bool>();
      if (oldMute != buzzerGlobalMute) {
        forceRedraw = true; 
      }
    }
  }
}

// ================= BUTTON & BUZZER =================
void handleBuzzer() {
  bool hasAlert = (gas > th_gas || pm25 > th_pm25);
  
  if (!hasAlert) {
    digitalWrite(BUZZER, LOW);
    snoozeUntil = 0; 
    return;
  }

  if (buzzerGlobalMute) {
    digitalWrite(BUZZER, LOW);
    return;
  }

  if (millis() < snoozeUntil) {
    digitalWrite(BUZZER, LOW);
    return;
  }

  if (millis() - tBuzzer > 300) {
    tBuzzer = millis();
    buzzerState = !buzzerState;
    digitalWrite(BUZZER, buzzerState);
  }
}

void handleButtons() {
  static bool lastMode = HIGH, lastEnter = HIGH, lastUp = HIGH, lastDown = HIGH;
  static unsigned long lastDebounce = 0;
  const int debounceDelay = 200;

  bool mode = digitalRead(BTN_MODE);
  bool enter = digitalRead(BTN_ENTER);
  bool up = digitalRead(BTN_UP);
  bool down = digitalRead(BTN_DOWN);

  bool isAnyNewPress = (mode == LOW && lastMode == HIGH) || 
                       (enter == LOW && lastEnter == HIGH) || 
                       (up == LOW && lastUp == HIGH) || 
                       (down == LOW && lastDown == HIGH);

  if (isAnyNewPress) {
    lastActivityTime = millis(); 
    if (isScreenSleeping) {
      isScreenSleeping = false;
      forceRedraw = true;
      lastMode = mode; lastEnter = enter; lastUp = up; lastDown = down;
      lastDebounce = millis();
      return; 
    }
  }

  if (screen == MAIN) {
    if (down == LOW && lastDown == HIGH && millis() - lastDebounce > debounceDelay) {
      isScreenSleeping = true;
      tft.fillScreen(ST77XX_BLACK);
      lastDebounce = millis();
      lastDown = down;

      // === CHỐNG DỘI PHÍM KHI NHẢ TAY ===
      while(digitalRead(BTN_DOWN) == LOW) { delay(10); } 
      lastDebounce = millis(); 
      // ==================================

      return;
    }

    if (enter == LOW && lastEnter == HIGH && millis() - lastDebounce > debounceDelay) {
      bool hasAlert = (gas > th_gas || pm25 > th_pm25);
      if (hasAlert && !buzzerGlobalMute) {
        snoozeUntil = millis() + SNOOZE_DURATION;
        lastDebounce = millis();
        lastEnter = enter;
        return; 
      }
    }

    if (up == LOW) {
      if (!isUpPressed) {
        isUpPressed = true;
        upPressStartTime = millis();
      } else if (millis() - upPressStartTime > 2000) {
        showSyncingText = true;
        hideSyncingTextTime = millis() + 3000;
        forceRedraw = true;
        sendCurrentFirebase(); 
        isUpPressed = false;
        upPressStartTime = millis() + 999999; 
      }
    } else {
      isUpPressed = false;
    }
  }

  if (lastMode == HIGH && mode == LOW && millis() - lastDebounce > debounceDelay) {
    screen = (Screen)((screen + 1) % 3);
    lastDebounce = millis();
  }

  if (screen == SETTING) {
    if (lastEnter == HIGH && enter == LOW && millis() - lastDebounce > debounceDelay) {
      editMode = !editMode;
      if (!editMode) {
        saveThreshold();             
        thresholdChanged = true;     
        lastLocalChange = millis();  
      }
      lastDebounce = millis();
    }

    if (!editMode) {
      if (lastUp == HIGH && up == LOW && millis() - lastDebounce > debounceDelay) {
        cursor = (cursor + 4) % 5;
        lastDebounce = millis();
      }
      if (lastDown == HIGH && down == LOW && millis() - lastDebounce > debounceDelay) {
        cursor = (cursor + 1) % 5;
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
  
  lastMode = mode; lastEnter = enter; lastUp = up; lastDown = down;
}

void adjust(int dir) {
  if (cursor == 0) th_pm25 += dir;
  if (cursor == 1) th_temp += dir * 0.5;
  if (cursor == 2) th_humi += dir;
  if (cursor == 3) th_gas += dir * 50;
  if (cursor == 4) buzzerGlobalMute = !buzzerGlobalMute;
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
  prefs.putBool("buzzer", buzzerGlobalMute); 
  prefs.end();
}

void loadThreshold() {
  prefs.begin("th", true); 
  th_temp = prefs.getFloat("temp", 30);
  th_humi = prefs.getFloat("humi", 70);
  th_pm25 = prefs.getFloat("pm25", 35);
  th_gas  = prefs.getFloat("gas", 1000);
  buzzerGlobalMute = prefs.getBool("buzzer", false); 
  prefs.end();
}