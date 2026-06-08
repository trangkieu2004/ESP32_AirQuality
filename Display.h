#pragma once
#include <Adafruit_GFX.h>
#include <Adafruit_ST7735.h>
#include <WiFi.h>
#include <math.h>

#define TFT_CS 5
#define TFT_RST 17
#define TFT_DC 16
extern Adafruit_ST7735 tft;

#define SCREEN_W 128
#define SCREEN_H 128

// --- BẢNG MÀU TỐI GIẢN ---
#define C_BLACK         0x0000
#define C_WHITE         0xFFFF   
#define C_GREEN         0x07E0
#define C_RED           0xF800
#define C_YELLOW        0xFFE0
#define C_CYAN          0x07FF
#define C_ORANGE_LIGHT  0xFD20   
#define C_ORANGE_DARK   0xFC00   // Cam đậm sẫm (Cho chữ WARN)
#define C_GRAY          0x7BEF
#define C_BLUE          0x001F
#define C_DARK_GRAY     0x39E7 
#define BG              0x0000

extern bool editMode;
extern uint8_t cursor;
extern float th_pm25, th_temp, th_humi, th_gas;
extern bool forceRedraw;

extern float max_temp;
extern float max_pm25;
extern String locationName;
extern bool buzzerGlobalMute;
extern bool webBuzzerOn;

inline void drawTextCenter(int x, int y, String text, uint16_t color, uint8_t size = 1) {
  tft.setTextSize(size);
  tft.setTextColor(color);
  int16_t x1, y1;
  uint16_t w, h;
  tft.getTextBounds(text, 0, 0, &x1, &y1, &w, &h);
  tft.setCursor(x - (w / 2), y);
  tft.print(text);
}

// ================== VẼ VÒNG CUNG ==================
inline void drawGauge(float pm25, float threshold) {
  static int lastFillAngle = -1;
  static uint16_t lastColor = 0;
  
  int cx = 64, cy = 80;
  int r_out = 59; 
  int r_in = 54;  
  
  int r_out_sq = r_out * r_out;
  int r_in_sq = r_in * r_in;
  
  float percent = pm25 / threshold;
  if (percent > 1.0) percent = 1.0; 
  if (percent < 0.0) percent = 0.0;
  
  int fillAngle = 180 + (int)(percent * 180);
  
  uint16_t activeColor = C_GREEN;
  if (percent >= 0.7) activeColor = C_ORANGE_DARK; 
  if (percent >= 1.0) activeColor = C_RED;         

  if (fillAngle != lastFillAngle || activeColor != lastColor || forceRedraw) {
    
    for (int y = cy - r_out; y <= cy; y++) {
      for (int x = cx - r_out; x <= cx + r_out; x++) {
        int dx = x - cx;
        int dy = y - cy;
        int distSq = dx*dx + dy*dy;
        
        if (distSq >= r_in_sq && distSq <= r_out_sq) {
          float angle = atan2(dy, dx) * 180.0 / 3.14159265;
          if (angle <= 0) angle += 360.0; 
          if (dy == 0 && dx > 0) angle = 360.0; 
          
          if (angle >= 180.0 && angle <= 360.0) {
            uint16_t pColor = (angle <= fillAngle) ? activeColor : C_DARK_GRAY;
            tft.drawPixel(x, y, pColor); 
          }
        }
      }
    }
    lastFillAngle = fillAngle;
    lastColor = activeColor;
  }
}

// ================== VẼ KHUNG NỀN ==================
inline void drawLayout() {
  tft.fillScreen(C_BLACK);
  
  tft.setTextSize(1);
  tft.setTextColor(C_WHITE);
  tft.setCursor(4, 4);
  tft.print("AQI MONITOR");
  tft.drawFastHLine(0, 14, 128, C_WHITE); 

  drawTextCenter(64, 32, "PM2.5", C_CYAN, 1);  
  drawTextCenter(64, 76, "ug/m3", C_GRAY, 1);  

  tft.drawFastHLine(0, 88, 128, C_WHITE); 
  tft.drawFastVLine(42, 88, 40, C_WHITE); 
  tft.drawFastVLine(85, 88, 40, C_WHITE); 

  // --- 1. Icon Nhiệt Kế ---
  tft.fillRoundRect(20, 93, 5, 12, 2, C_WHITE); 
  tft.fillCircle(22, 105, 4, C_WHITE);          
  tft.fillCircle(22, 105, 2, C_RED);            
  tft.fillRect(21, 98, 3, 5, C_RED);            
  tft.drawFastHLine(26, 96, 2, C_WHITE);        
  tft.drawFastHLine(26, 100, 2, C_WHITE);       

  // --- 2. Icon Giọt Nước ---
  tft.fillCircle(64, 103, 4, C_CYAN);                 
  tft.fillTriangle(64, 94, 60, 102, 68, 102, C_CYAN); 
  tft.drawFastVLine(62, 101, 3, C_WHITE);             

  // --- 3. Icon Khí CO2 / Gas ---
  int cx = 107;
  int cy = 103;
  tft.drawCircle(cx, cy - 4, 6, C_YELLOW);       
  tft.drawCircle(cx - 7, cy + 1, 5, C_YELLOW);   
  tft.drawCircle(cx + 7, cy + 1, 5, C_YELLOW);   
  tft.drawFastHLine(cx - 7, cy + 6, 14, C_YELLOW); 
  tft.fillCircle(cx, cy - 4, 5, BG);     
  tft.fillCircle(cx - 7, cy + 1, 4, BG); 
  tft.fillCircle(cx + 7, cy + 1, 4, BG); 
  tft.fillRect(cx - 6, cy - 1, 12, 6, BG); 
  tft.setTextColor(C_WHITE);
  tft.setTextSize(1);
  tft.setCursor(cx - 7, cy - 2); tft.print("C");
  tft.setCursor(cx - 1, cy - 2); tft.print("O");
  tft.setCursor(cx + 4, cy);     tft.print("2");
}

// ================== CẬP NHẬT WIFI & WARN/DANGER ==================
inline void drawStatus(float pm25, float temp, float humi, float gas) {
  static int lastWiFi = -1;
  static int lastAlertState = -1; // 0 = BÌNH THƯỜNG, 1 = WARN, 2 = DANGER
  int currentWiFi = (WiFi.status() == WL_CONNECTED) ? 1 : 0;
  
  int alertState = 0;
  
  // 🔥 NOTE: Phân tầng logic cảnh báo. DANGER được ưu tiên cao nhất!
  if (pm25 >= th_pm25 || gas > th_gas) {
    alertState = 2; // Mức DANGER (Vượt ngưỡng rủi ro cao)
  } else if (pm25 >= th_pm25 * 0.7 || temp > th_temp || humi > th_humi) {
    alertState = 1; // Mức WARN (Cận ngưỡng hoặc rủi ro thấp)
  }

  if (currentWiFi != lastWiFi || alertState != lastAlertState || forceRedraw) {
    // Mở rộng vùng xóa để đủ chỗ cho chữ "DANGER" (rộng 36px)
    tft.fillRect(86, 2, 42, 10, C_BLACK); 
    tft.fillRect(86, 18, 42, 10, C_BLACK); 
    tft.setTextSize(1);

    // Xử lý vẽ WiFi
    if (currentWiFi) {
      tft.setTextColor(C_GREEN); tft.setCursor(95, 4); tft.print("WIFI");
    } else {
      tft.setTextColor(C_RED); tft.setCursor(95, 4); tft.print("LOST");
    }

    // Xử lý vẽ trạng thái Cảnh báo
    if (alertState == 2) {
      tft.setTextColor(C_RED); 
      tft.setCursor(89, 18); // Nhích sang trái một chút để vừa chữ DANGER
      tft.print("DANGER");
    } else if (alertState == 1) {
      tft.setTextColor(C_ORANGE_DARK); 
      tft.setCursor(95, 18); // Canh giữa chữ WARN
      tft.print("WARN");
    }

    lastWiFi = currentWiFi;
    lastAlertState = alertState;
  }
}

// ================== HÀM VẼ SỐ PM2.5 ==================
inline void drawCustomPMValue(float val, uint16_t color) {
  
  // 🔥 NOTE: Tọa độ hoàn hảo đã được chốt (17, 50, 95, 24)
  tft.fillRect(17, 50, 95, 24, C_BLACK); 

  int intPart = (int)val;
  int decPart = (int)(val * 10) % 10;
  if(decPart < 0) decPart = -decPart; 

  String intStr = String(intPart);
  String decStr = String(decPart);

  int intW = intStr.length() * 18;
  int dotW = 6; 
  int decW = 18;
  int totalW = intW + dotW + decW;
  
  int startX = 65 - (totalW / 2);
  int y = 52; 

  tft.setTextSize(3);
  tft.setTextColor(color);
  
  tft.setCursor(startX, y);
  tft.print(intStr);

  int dotX = startX + intW - 2; 
  tft.fillRect(dotX, y + 16, 4, 4, color); 

  tft.setCursor(dotX + 6, y);
  tft.print(decStr);
}

// ================== HIỂN THỊ CHỈ SỐ ==================
inline void displayData(float pm25, float temp, float humi, float gas) {
  drawGauge(pm25, th_pm25);
  
  bool gasDanger = gas > th_gas;
  bool tempWarn = temp > th_temp;
  bool humiWarn = humi > th_humi;

  // Xử lý tone màu cho PM2.5
  uint16_t pmColor = C_WHITE;
  if (pm25 >= th_pm25 * 0.7) pmColor = C_ORANGE_DARK; // Cảnh báo sớm (Cam đậm)
  if (pm25 >= th_pm25)       pmColor = C_RED;         // Nguy hiểm (Đỏ)
  
  drawCustomPMValue(pm25, pmColor);
  
  // Xử lý tone màu Nhiệt độ (Bình thường: Trắng, Cảnh báo: Cam sẫm)
  tft.fillRect(1, 114, 40, 14, C_BLACK); 
  String tempStr = String(temp, 1) + String((char)247) + "C";
  drawTextCenter(21, 116, tempStr, tempWarn ? C_ORANGE_DARK : C_WHITE, 1);

  // Xử lý tone màu Độ ẩm (Bình thường: Xanh Cyan, Cảnh báo: Cam sẫm)
  tft.fillRect(44, 114, 40, 14, C_BLACK); 
  drawTextCenter(64, 116, String((int)humi) + "%", humiWarn ? C_ORANGE_DARK : C_CYAN, 1);

  // Xử lý tone màu Khí Gas (Bình thường: Vàng, Cảnh báo DANGER: Đỏ)
  tft.fillRect(87, 114, 40, 14, C_BLACK); 
  drawTextCenter(107, 116, String((int)gas), gasDanger ? C_RED : C_YELLOW, 1);
}

// ================== HÀM MÀN HÌNH CHÍNH ==================
inline void drawMainScreen(float pm25, float temp, float humi, float gas) {
  if (forceRedraw) {
    drawLayout(); 
  }
  displayData(pm25, temp, humi, gas);
  drawStatus(pm25, temp, humi, gas); 
  
  if (forceRedraw) forceRedraw = false;
}

inline void TFT_setup() {
  tft.initR(INITR_144GREENTAB);
  tft.setRotation(1);
  tft.fillScreen(C_BLACK);
}

// ================== THRESHOLD SCREEN ==================
inline void drawThresholdScreen() {
  tft.fillScreen(C_BLACK);
  tft.fillRect(0, 0, 128, 16, C_BLUE); 
  tft.setTextColor(C_WHITE, C_BLUE);
  tft.setCursor(20, 4);
  tft.print("SET THRESHOLD");

  const char* name[5] = {"PM2.5", "TEMP ", "HUMI ", "GAS  ", "BUZZ "};
  float value[4] = {th_pm25, th_temp, th_humi, th_gas};

  for (int i = 0; i < 4; i++) {
    tft.setCursor(12, 22 + i * 16); 
    if (i == cursor) {
      tft.setTextColor(C_BLACK, C_YELLOW);
    } else {
      tft.setTextColor(C_WHITE, C_BLACK);
    }
    tft.printf("%s: %6.1f ", name[i], value[i]);
  }

  tft.setCursor(12, 22 + 4 * 16); 
  if (cursor == 4) {
    tft.setTextColor(C_BLACK, C_YELLOW);
  } else {
    tft.setTextColor(C_WHITE, C_BLACK);
  }
  tft.printf("%s: %s ", name[4], buzzerGlobalMute ? "OFF " : "ON");

  tft.drawLine(0, 106, 128, 106, C_WHITE);
  tft.setCursor(25, 112); 
  if (editMode) {
    tft.setTextColor(C_RED, C_BLACK); 
    tft.print("> ADJUSTING <  "); 
  } else {
    tft.setTextColor(C_CYAN, C_BLACK); 
    tft.print(" SELECT MODE   "); 
  }
}

// ================== INFO SCREEN ==================
inline void drawInfoScreen() {
  if (forceRedraw) {
    tft.fillScreen(C_BLACK);
    tft.fillRect(0, 0, 128, 16, C_BLUE); 
    tft.setTextColor(C_WHITE, C_BLUE);
    tft.setCursor(30, 4);
    tft.print("SYS INFO");

    tft.setTextColor(C_CYAN, C_BLACK);
    tft.setCursor(2, 22);  tft.print("SSID:");
    tft.setCursor(2, 36);  tft.print("IP :");
    tft.setCursor(2, 50);  tft.print("LOC :");
    tft.setCursor(2, 64);  tft.print("UP  :");
    
    tft.drawLine(10, 78, 118, 78, C_DARK_GRAY); // Đường kẻ phân cách

    tft.setTextColor(C_ORANGE_DARK, C_BLACK);
    tft.setCursor(2, 84);  tft.print("MAX TEMP :");
    tft.setCursor(2, 98);  tft.print("MAX PM2.5:");
  }
  
  tft.setTextColor(C_WHITE, C_BLACK);
  
  // 1. Tên WiFi
  tft.fillRect(35, 22, 90, 8, C_BLACK);
  tft.setCursor(35, 22); 
  tft.print(WiFi.SSID().length() > 0 ? WiFi.SSID() : "N/A");

  // 2. Địa chỉ IP
  tft.fillRect(35, 36, 90, 8, C_BLACK);
  tft.setCursor(35, 36); 
  tft.print(WiFi.status() == WL_CONNECTED ? WiFi.localIP().toString() : "0.0.0.0");
  
  // 3. Vị trí
  tft.fillRect(35, 50, 90, 8, C_BLACK);
  String loc = locationName;
  if(loc.length() > 15) loc = loc.substring(0, 15); // Cắt đuôi nếu tên quá dài
  tft.setCursor(35, 50); 
  tft.print(loc);

  // 4. Uptime (Thời gian chạy liên tục)
  unsigned long upSeconds = millis() / 1000;
  int upH = upSeconds / 3600;
  int upM = (upSeconds % 3600) / 60;
  char upStr[15];
  sprintf(upStr, "%02dh %02dm", upH, upM);
  tft.fillRect(35, 64, 90, 8, C_BLACK);
  tft.setCursor(35, 64); 
  tft.print(upStr);

  // 5. Kỷ lục Max
  tft.fillRect(65, 84, 60, 8, C_BLACK);
  tft.setCursor(65, 84); 
  tft.print(max_temp == -99.0 ? 0 : max_temp, 1); tft.print(" C");

  tft.fillRect(65, 98, 60, 8, C_BLACK);
  tft.setCursor(65, 98); 
  tft.print(max_pm25 == -1.0 ? 0 : max_pm25, 1);

  // 6. Đồng hồ Thời gian thực (Dưới cùng, Căn giữa)
  struct tm timeinfo;
  if (getLocalTime(&timeinfo, 0)) {
     char timeStr[20];
     strftime(timeStr, sizeof(timeStr), "%H:%M:%S  %d/%m", &timeinfo);
     tft.fillRect(0, 114, 128, 14, C_BLACK);
     drawTextCenter(64, 116, String(timeStr), C_YELLOW, 1);
  }
}